#include "homebrew.h"
#include "after.h"
#include "dl.h"
#include "fs.h"
#include "http.h"
#include "library.h"
#include "log.h"
#include "pkg.h"
#include "platform.h"
#include "util.h"

#include <openssl/evp.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SITE     "https://prosperostore.net/api/v1/"
#define LIST_MAX (8LL * 1024 * 1024)
#define APP_MAX  (256LL * 1024)
#define ZIP_MAX  (4LL * 1024 * 1024 * 1024)
#define FRESH_S  (6 * 3600)
#define RETRY_S  60
#define SELF     "PPSA98135"

/* The catalog's two public keys (docs/api.md in darkxex/ps5-homebrew-catalog): the one in use, and its spare. */
static unsigned char g_keys[2][32] = {
    { 0x87, 0x39, 0x1b, 0xf1, 0x69, 0x8e, 0xce, 0xf1, 0x01, 0xbf, 0x5e, 0x29, 0xdc, 0x85, 0x85, 0xee,
      0x59, 0x47, 0xd5, 0x71, 0xe1, 0x94, 0x70, 0xde, 0x74, 0x11, 0xc5, 0xd3, 0xb1, 0x37, 0xb5, 0xcf },
    { 0x50, 0x9b, 0xcf, 0xab, 0x7e, 0xdf, 0xb4, 0xe5, 0xed, 0x23, 0x63, 0x94, 0x88, 0x51, 0x7c, 0x6e,
      0xf2, 0x65, 0x7c, 0x13, 0xb6, 0xb7, 0xf2, 0xbf, 0x69, 0x9c, 0x89, 0x89, 0xd9, 0xb0, 0xdd, 0x7b },
};

enum { J_NONE, J_STARTING, J_ADDED, J_FAILED };

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    char dir[FS_PATH_MAX], to[FS_PATH_MAX];
    int fetching, stop, started, job;
    pthread_t th;
    long long updated, tried;
    char error[160], id[64], job_error[256];
} g_hb;

static int stopping(void)
{
    pthread_mutex_lock(&g_lock);
    int s = g_hb.stop;
    pthread_mutex_unlock(&g_lock);
    return s;
}

static void path_of(char *out, size_t n, const char *name) { snprintf(out, n, "%s/%s", g_hb.dir, name); }

static char *read_file(const char *name, size_t *len)
{
    char path[FS_PATH_MAX + 32];
    struct stat st;
    path_of(path, sizeof(path), name);
    FILE *f = fopen(path, "rb");
    char *buf = f && fstat(fileno(f), &st) == 0 && st.st_size > 0 && st.st_size <= LIST_MAX ? malloc((size_t)st.st_size + 1) : NULL;
    if (buf) {
        *len = fread(buf, 1, (size_t)st.st_size, f);
        buf[*len] = 0;
    }
    if (f) fclose(f);
    return buf;
}

static int write_file(const char *name, const void *data, size_t len)
{
    char path[FS_PATH_MAX + 32], tmp[FS_PATH_MAX + 40];
    path_of(path, sizeof(path), name);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    int ok = f && fwrite(data, 1, len, f) == len;
    if (f && fclose(f) != 0) ok = 0;
    if (ok && rename(tmp, path) == 0) return 1;
    unlink(tmp);
    return 0;
}

/* A whole file of the site, to be freed, or NULL with err set. */
static char *fetch(const char *name, long long max, size_t *len, char *err, size_t errn)
{
    char url[256];
    http_info_t info;
    size_t cap = 64 * 1024, n = 0;
    int got = 1;
    memset(&info, 0, sizeof(info));
    snprintf(url, sizeof(url), "%s%s", SITE, name);
    http_conn_t *c = http_get(url, -1, -1, 0, NULL, NULL, &info, NULL, 0);
    char *buf = c ? malloc(cap) : NULL;
    while (buf && got > 0 && !stopping()) {
        if (n + 1 >= cap) {
            char *more = (long long)cap < max ? realloc(buf, cap * 2) : NULL;
            if (!more) break;
            buf = more;
            cap *= 2;
        }
        got = http_read(c, buf + n, cap - 1 - n);
        if (got > 0) n += (size_t)got;
    }
    if (c) http_close(c);
    if (!buf || got != 0 || info.status != 200 || n == 0 || (info.length >= 0 && (long long)n != info.length)) {
        log_line("homebrew: %s: HTTP %d, %zu bytes%s%s", name, info.status, n, info.error[0] ? ", " : "", info.error);
        snprintf(err, errn, "%s", info.status == 404 ? "This app is no longer in the catalog" : "The homebrew catalog did not answer");
        free(buf);
        return NULL;
    }
    buf[n] = 0;
    *len = n;
    return buf;
}

/* Whether either key signed exactly these bytes. */
static int signed_by_them(const char *text, size_t len, const char *sig, size_t sign)
{
    int ok = 0;
    for (int i = 0; i < 2 && !ok && sign == 64; i++) {
        EVP_PKEY *key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, g_keys[i], 32);
        EVP_MD_CTX *c = EVP_MD_CTX_new();
        ok = key && c && EVP_DigestVerifyInit(c, NULL, NULL, NULL, key) == 1 &&
             EVP_DigestVerify(c, (const unsigned char *)sig, sign, (const unsigned char *)text, len) == 1;
        EVP_MD_CTX_free(c);
        EVP_PKEY_free(key);
    }
    return ok;
}

/* Whether the signed manifest lists a file with exactly these bytes. */
static int listed(const char *manifest, const char *name, const char *text, size_t len)
{
    const char *files = json_get(manifest, "files");
    unsigned char sum[32];
    unsigned n = 0;
    char want[80] = "", have[65];
    if (!files || *files != '{' || !json_str(files, name, want, sizeof(want))) return 0;
    if (EVP_Digest(text, len, sum, &n, EVP_sha256(), NULL) != 1 || n != 32) return 0;
    for (int i = 0; i < 32; i++) snprintf(have + 2 * i, 3, "%02x", sum[i]);
    return !strcasecmp(want, have);
}

/* Takes the list over when its signature is right and it is not older than the one here. */
static int refresh(char *err, size_t errn)
{
    size_t mn = 0, sn = 0, ln = 0, on = 0;
    int ok = 0;
    char *manifest = NULL, *sig = NULL, *list = NULL, *old = read_file("manifest.json", &on);
    for (int turn = 0; turn < 2 && !ok && !stopping(); turn++) {
        /* A new list can appear between two requests, and then they do not belong together */
        if (turn) sleep_ms(1500);
        free(manifest);
        free(sig);
        free(list);
        sig = list = NULL;
        manifest = fetch("manifest.json", LIST_MAX, &mn, err, errn);
        sig = manifest ? fetch("manifest.sig", 4096, &sn, err, errn) : NULL;
        list = sig ? fetch("index.json", LIST_MAX, &ln, err, errn) : NULL;
        if (!list) break;
        if (!signed_by_them(manifest, mn, sig, sn) || !listed(manifest, "index.json", list, ln))
            snprintf(err, errn, "The homebrew catalog's signature is not right, so Relay did not use it");
        else if (old && json_num(manifest, "sequence", 0) < json_num(old, "sequence", 0))
            snprintf(err, errn, "The homebrew catalog sent an older list, so Relay kept the one it has");
        else ok = 1;
    }
    if (ok && !(write_file("index.json", list, ln) && write_file("manifest.json", manifest, mn))) {
        ok = 0;
        snprintf(err, errn, "The homebrew list could not be saved. Check the free space");
    }
    free(manifest);
    free(sig);
    free(list);
    free(old);
    pthread_mutex_lock(&g_lock);
    if (ok) g_hb.updated = (long long)time(NULL);
    snprintf(g_hb.error, sizeof(g_hb.error), "%s", ok ? "" : err);
    pthread_mutex_unlock(&g_lock);
    log_line("homebrew: %s", ok ? "list updated" : err);
    return ok;
}

static void *refresher(void *arg)
{
    char err[160] = "";
    (void)arg;
    refresh(err, sizeof(err));
    pthread_mutex_lock(&g_lock);
    g_hb.fetching = 0;
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

/* Under the lock: one thread at a time. */
static int begin(void *(*fn)(void *))
{
    if (g_hb.started) pthread_join(g_hb.th, NULL);
    g_hb.started = thread_start(&g_hb.th, fn, NULL, "homebrew");
    return g_hb.started;
}

int homebrew_init(const char *state_dir)
{
    char path[FS_PATH_MAX + 32];
    struct stat st;
    snprintf(g_hb.dir, sizeof(g_hb.dir), "%s/homebrew", state_dir);
    mkdir(g_hb.dir, 0755);
    path_of(path, sizeof(path), "index.json");
    if (stat(path, &st) == 0) g_hb.updated = (long long)st.st_mtime;
    return stat(g_hb.dir, &st) == 0 && S_ISDIR(st.st_mode);
}

void homebrew_refresh(int force)
{
    pthread_mutex_lock(&g_lock);
    long long now = (long long)time(NULL);
    if (!g_hb.fetching && g_hb.job != J_STARTING && !g_hb.stop && (force || (now - g_hb.updated > FRESH_S && now - g_hb.tried > RETRY_S))) {
        g_hb.tried = now;
        g_hb.fetching = 1;
        if (!begin(refresher)) g_hb.fetching = 0;
    }
    pthread_mutex_unlock(&g_lock);
}

char *homebrew_index(size_t *len) { return read_file("index.json", len); }

void homebrew_status(jb_t *b)
{
    static const char *const names[] = { "", "starting", "added", "failed" };
    pthread_mutex_lock(&g_lock);
    jb_printf(b, "{\"ok\":true,\"busy\":%s,\"updated\":%lld,\"error\":", g_hb.fetching ? "true" : "false", g_hb.updated);
    jb_str(b, g_hb.error);
    if (g_hb.job == J_NONE) {
        jb_printf(b, ",\"job\":null}");
    } else {
        jb_printf(b, ",\"job\":{\"id\":\"%s\",\"state\":\"%s\",\"error\":", g_hb.id, names[g_hb.job]);
        jb_str(b, g_hb.job_error);
        jb_printf(b, "}}");
    }
    pthread_mutex_unlock(&g_lock);
}

/* One app's own file, as the signed list knows it. */
static char *record(const char *id, char *err, size_t errn)
{
    char name[96];
    size_t n = 0, len = 0;
    snprintf(name, sizeof(name), "apps/%s.json", id);
    char *text = fetch(name, APP_MAX, &len, err, errn);
    for (int turn = 0; text && turn < 2; turn++) {
        char *manifest = read_file("manifest.json", &n);
        int ok = manifest && listed(manifest, name, text, len);
        free(manifest);
        if (ok) return text;
        /* It may be newer than the list here */
        if (!turn && !refresh(err, errn)) break;
        if (turn) snprintf(err, errn, "This app does not match the signed catalog, so Relay did not install it");
    }
    free(text);
    return NULL;
}

/* Where the app goes: over the copy that is here, or to dir. */
static int place_for(const char *title_id, const char *text, const char *dir, char *to, char *err, size_t errn)
{
    char *had = malloc(FS_PATH_MAX);
    const char *others = json_get(text, "conflicts_with"), *item;
    long long size;
    pkg_info_t info;
    int ok = 0;
    lib_kind_t kind = had ? library_look(title_id, had, FS_PATH_MAX, &size) : LIB_NONE;
    memset(&info, 0, sizeof(info));
    if (!had) {
        snprintf(err, errn, "Out of memory");
    } else if (kind == LIB_NONE) {
        if (!fs_resolve(dir, had, FS_PATH_MAX)) snprintf(err, errn, "The folder for games is not there");
        else ok = snprintf(to, FS_PATH_MAX, "%s/%s", had, title_id) < FS_PATH_MAX;
    } else if (others && *others == '[' && json_next(others, &item)) {
        /* A PS5 holds one app per ID, and nothing says which of them this one is */
        snprintf(err, errn, "Another app uses the same ID, and one of the two is on this PS5. Delete that one in Library first");
    } else if (kind != LIB_FOLDER) {
        snprintf(err, errn, "This app is already here, installed another way. Delete it in Library first");
    } else if (!fs_resolve(had, to, FS_PATH_MAX) || fs_is_root(to) || !pkg_read_dir(to, &info) || strcmp(info.title_id, title_id)) {
        snprintf(err, errn, "The copy on this PS5 is not where Relay can update it");
    } else ok = 1;
    free(had);
    return ok;
}

static int queue_it(const char *id, const char *dir, char *to, char *url, char *path, char *err, size_t errn)
{
    char title_id[16] = "", status[24] = "", format[16] = "", sum[80] = "", name[128] = "", clean[128], file[160], *slash;
    char *text = record(id, err, errn);
    if (!text) return 0;
    long long size = json_num(text, "size", 0);
    json_str(text, "titleid", title_id, sizeof(title_id));
    json_str(text, "status", status, sizeof(status));
    json_str(text, "format", format, sizeof(format));
    json_str(text, "sha256", sum, sizeof(sum));
    json_str(text, "name", name, sizeof(name));
    int ok = json_str(text, "artifact_url", url, HTTP_URL_MAX) && !strncmp(url, "https://", 8) && !strcmp(status, "available") && !strcmp(format, "zip") &&
             strlen(sum) == 64 && strspn(sum, "0123456789abcdefABCDEF") == 64 && size > 0 && size <= ZIP_MAX && !strncmp(title_id, "PPSA", 4) &&
             strlen(title_id) == 9 && strspn(title_id + 4, "0123456789") == 5 && strcmp(title_id, SELF);
    if (!ok) snprintf(err, errn, "Relay can't install this one");
    ok = ok && place_for(title_id, text, dir, to, err, errn);
    free(text);
    if (!ok) return 0;
    if (platform_title_running(title_id) > 0) {
        snprintf(err, errn, "Close this app first");
        return 0;
    }
    if (after_expected(to, path, FS_PATH_MAX)) {
        if (dl_busy_path(path) || (after_active() && access(path, F_OK) == 0)) {
            snprintf(err, errn, "It is already on its way. Look in Downloads");
            return 0;
        }
        unlink(path);   /* what an earlier try left */
    }
    fs_clean_name(name, clean, sizeof(clean));
    snprintf(file, sizeof(file), "%.100s %s.zip", clean, title_id);
    snprintf(path, FS_PATH_MAX, "%s", to);
    slash = strrchr(path, '/');
    *slash = 0;
    char *in = strdup(path);
    if (!in) return 0;
    fs_free_name(in, file, path, FS_PATH_MAX);
    /* Written down first, so that it can't arrive unchecked */
    int dl = 0;
    if (!after_expect(path, to, title_id, sum)) snprintf(err, errn, "Relay could not save this. Check the free space");
    else dl = dl_add_sized(url, in, strrchr(path, '/') + 1, size, DL_CONNS_AUTO, 0, NULL, err, errn);
    free(in);
    char state[24] = "", *real = dl ? malloc(FS_PATH_MAX) : NULL;
    if (real && dl_get_status(dl, state, sizeof(state), real, FS_PATH_MAX, NULL, 0) && strcmp(real, path)) after_expect(real, to, title_id, sum);
    free(real);
    if (dl) log_line("homebrew: %s queued as download %d", title_id, dl);
    return dl != 0;
}

static void *installer(void *arg)
{
    char err[256] = "", id[64], *dir = malloc(FS_PATH_MAX), *to = malloc(FS_PATH_MAX), *path = malloc(FS_PATH_MAX), *url = malloc(HTTP_URL_MAX);
    (void)arg;
    pthread_mutex_lock(&g_lock);
    snprintf(id, sizeof(id), "%s", g_hb.id);
    if (dir) snprintf(dir, FS_PATH_MAX, "%s", g_hb.to);
    pthread_mutex_unlock(&g_lock);
    int ok = dir && to && path && url && queue_it(id, dir, to, url, path, err, sizeof(err));
    free(dir);
    free(to);
    free(path);
    free(url);
    pthread_mutex_lock(&g_lock);
    g_hb.job = ok ? J_ADDED : J_FAILED;
    snprintf(g_hb.job_error, sizeof(g_hb.job_error), "%s", ok ? "" : err[0] ? err : "It could not be started");
    pthread_mutex_unlock(&g_lock);
    if (!ok) log_line("homebrew: %s not installed: %s", id, err);
    return NULL;
}

int homebrew_install(const char *id, const char *dir, char *err, size_t errn)
{
    size_t n = strlen(id);
    if (n < 9 || n >= sizeof(g_hb.id) || strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") != n || strlen(dir) >= FS_PATH_MAX) {
        snprintf(err, errn, "That is not an app of the catalog");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    int ok = 0;
    if (g_hb.fetching || g_hb.job == J_STARTING || g_hb.stop) {
        snprintf(err, errn, "Relay is still working on the last one. Try again in a moment");
    } else {
        g_hb.job = J_STARTING;
        g_hb.job_error[0] = 0;
        snprintf(g_hb.id, sizeof(g_hb.id), "%s", id);
        snprintf(g_hb.to, sizeof(g_hb.to), "%s", dir);
        ok = begin(installer);
        if (!ok) {
            g_hb.job = J_NONE;
            snprintf(err, errn, "It could not be started");
        }
    }
    pthread_mutex_unlock(&g_lock);
    return ok;
}

int homebrew_busy(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_hb.fetching || g_hb.job == J_STARTING;
    pthread_mutex_unlock(&g_lock);
    return on;
}

void homebrew_stop(void)
{
    pthread_mutex_lock(&g_lock);
    g_hb.stop = 1;
    int join = g_hb.started;
    g_hb.started = 0;
    pthread_t th = g_hb.th;
    pthread_mutex_unlock(&g_lock);
    if (join) pthread_join(th, NULL);
}
