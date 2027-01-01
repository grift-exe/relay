#include "alldebrid.h"
#include "dl.h"
#include "fs.h"
#include "http.h"
#include "log.h"
#include "settings.h"
#include "stream.h"
#include "ui_text.h"
#include "util.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/* AllDebrid integration (API v4 / v4.1):
 * PIN authorization flow (alldebrid.com/pin), private API key support,
 * instant hoster unlocking (1x direct streaming for PKG/FPKG), magnet & .torrent upload,
 * file tree selection (n/e/s/l), live hoster status cache, and account library.
 * Only api.alldebrid.com and the file links it returns are contacted. */

#define AD_API        "https://api.alldebrid.com/v4"
#define AD_API41      "https://api.alldebrid.com/v4.1"
#define AD_AGENT      "Relay PS5"
#define AD_SENTINEL   "https://api.alldebrid.com/v4/relay_unlock?link="
#define AD_CONNS      8
#define MAX_JOBS      16
#define LINK_MAX      4096
#define POLL_MS       4000
#define RETRY_MS      10000
#define MAX_TRIES     3
#define ANSWER_MAX    (512 * 1024)
#define SMALL_MAX     (64 * 1024)
#define MAX_HANDOFF   32

enum { J_ADDING, J_WAITING, J_CHOOSE, J_FAILED };
static const char *const k_state[] = { "adding", "waiting", "choose", "failed" };

typedef struct {
    int used, id, state, tries, conns;
    int stream_mode;             /* -1 = follow setting, 0 = disk download, 1 = direct stream */
    int managed;                 /* 1 when orchestrated by Easy Setup */
    int web;                     /* 1 = hoster link (unlock), 0 = magnet / .torrent */
    int need_password;           /* 1 when AllDebrid asked for a password */
    int notified_proc;
    long long magnet_id;
    char ad_state[32];
    char name[256], dir[FS_PATH_MAX], link[LINK_MAX], orig_link[LINK_MAX], password[256], error[192];
    double progress;             /* 0 to 1 */
    long long size, speed, next;
    int seeds;
    ad_file_t file[AD_MAX_FILES];
    int nfile;
} ad_job_t;

typedef struct {
    int id, dl_id, used_stream;
} ad_handoff_t;

enum { A_IDLE, A_WAITING, A_DONE, A_FAILED };
static const char *const k_auth_state[] = { "idle", "waiting", "done", "failed" };

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static ad_job_t g_job[MAX_JOBS];
static struct {
    int state;
    char pin[32], check[128], url[384], friendly[128], error[192];
    long long next, until, ended;
} g_auth;
static int g_next_id = 1;
static char g_file[FS_PATH_MAX + 24];
static char g_hidden_file[FS_PATH_MAX + 32];
#define MAX_HIDDEN 128
static char g_hidden[MAX_HIDDEN][512];
static int g_nhidden;
static volatile int g_running;
static pthread_t g_thread;
static int g_insecure;
static ad_handoff_t g_handoff[MAX_HANDOFF];
static int g_handoff_pos;

/* Hosters 30-min cache */
static char *g_hosters_json;
static long long g_hosters_at;

/* ---------- small helpers ---------- */

static void record_handoff(int job_id, int dl_id, int used_stream)
{
    if (job_id <= 0) return;
    pthread_mutex_lock(&g_lock);
    ad_handoff_t *h = &g_handoff[g_handoff_pos++ % MAX_HANDOFF];
    h->id = job_id;
    h->dl_id = dl_id;
    h->used_stream = used_stream;
    pthread_mutex_unlock(&g_lock);
}

static int is_magnet(const char *s)
{
    return s && !strncasecmp(s, "magnet:?", 8);
}

static int is_pkg_name(const char *name)
{
    if (!name) return 0;
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".pkg") || !strcasecmp(dot, ".fpkg"));
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_encode(const char *in, char *out, size_t n)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; in && *in && o + 4 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out[o++] = (char)c;
        } else {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    if (n) out[o] = 0;
}

static void url_decode(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (; in && *in && o + 1 < n; in++) {
        if (*in == '%' && hex_val(in[1]) >= 0 && hex_val(in[2]) >= 0) {
            out[o++] = (char)((hex_val(in[1]) << 4) | hex_val(in[2]));
            in += 2;
        } else if (*in == '+') {
            out[o++] = ' ';
        } else {
            out[o++] = *in;
        }
    }
    if (n) out[o] = 0;
}

static void make_sentinel(const char *orig_link, const char *password, char *out, size_t n)
{
    char *enc_l = malloc(LINK_MAX * 2);
    char enc_p[768];
    if (!enc_l) {
        if (n) out[0] = 0;
        return;
    }
    url_encode(orig_link, enc_l, LINK_MAX * 2);
    if (password && password[0]) {
        url_encode(password, enc_p, sizeof(enc_p));
        snprintf(out, n, "%s%s&pw=%s", AD_SENTINEL, enc_l, enc_p);
    } else {
        snprintf(out, n, "%s%s", AD_SENTINEL, enc_l);
    }
    free(enc_l);
}

static int parse_sentinel(const char *url, char *orig_out, size_t on, char *pw_out, size_t pn)
{
    size_t plen = strlen(AD_SENTINEL);
    if (!url || strncmp(url, AD_SENTINEL, plen) != 0) return 0;
    const char *q = url + plen;
    const char *amp = strstr(q, "&pw=");
    if (amp) {
        size_t l = (size_t)(amp - q);
        char *tmp = malloc(l + 1);
        if (!tmp) return 0;
        memcpy(tmp, q, l);
        tmp[l] = 0;
        url_decode(tmp, orig_out, on);
        free(tmp);
        if (pw_out && pn) url_decode(amp + 4, pw_out, pn);
    } else {
        url_decode(q, orig_out, on);
        if (pw_out && pn) pw_out[0] = 0;
    }
    return orig_out[0] != 0;
}

static void sanitize_name(const char *in, char *out, size_t n)
{
    const char *s = in ? in : "";
    const char *sl = strrchr(s, '/');
    const char *bs = strrchr(s, '\\');
    if (sl && sl[1]) s = sl + 1;
    if (bs && bs > s && bs[1]) s = bs + 1;
    size_t o = 0;
    for (; *s && o + 1 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            out[o++] = '_';
        else
            out[o++] = (char)c;
    }
    while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '.')) o--;
    out[o] = 0;
    if (!out[0]) snprintf(out, n, "download.bin");
}

static void host_of_url(const char *url, char *out, size_t n)
{
    out[0] = 0;
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    size_t i = 0;
    while (p[i] && p[i] != '/' && p[i] != '?' && p[i] != '#' && p[i] != ':' && i + 1 < n) {
        out[i] = (char)tolower((unsigned char)p[i]);
        i++;
    }
    out[i] = 0;
}

/* ---------- HTTP wrapper ---------- */

static int ad_http(const char *method, const char *url, const char *key,
                   const char *ctype, const char *body, size_t body_len,
                   char *out, size_t out_n, int *status, char *err, size_t errn)
{
    char auth[SETTINGS_KEY_MAX + 16];
    const char *authp = NULL;
    if (key && key[0]) {
        snprintf(auth, sizeof(auth), "Bearer %s", key);
        authp = auth;
    }
    int ok = http_call(method, url, g_insecure, authp, ctype, body, body_len, out, out_n, status, err, errn);
    if (!ok && !g_insecure && err && (strstr(err, "certificate") || strstr(err, "cert") || strstr(err, "SSL"))) {
        g_insecure = 1;
        log_line("alldebrid: TLS fallback enabled for api.alldebrid.com");
        ok = http_call(method, url, g_insecure, authp, ctype, body, body_len, out, out_n, status, err, errn);
    }
    return ok;
}

static int ad_err_from_json(const char *body, char *code_out, size_t cn, char *msg_out, size_t mn)
{
    if (code_out && cn) code_out[0] = 0;
    if (msg_out && mn) msg_out[0] = 0;
    const char *p = body ? strchr(body, '{') : NULL;
    if (!p) return 0;
    char st[32] = "";
    json_str(p, "status", st, sizeof(st));
    if (!strcmp(st, "success")) return 0;
    const char *eo = json_get(p, "error");
    if (eo && *eo == '{') {
        if (code_out && cn) json_str(eo, "code", code_out, cn);
        if (msg_out && mn) json_str(eo, "message", msg_out, mn);
    } else if (msg_out && mn) {
        snprintf(msg_out, mn, "AllDebrid error");
    }
    return 1;
}

/* ---------- persistence ---------- */

static void save_locked(void)
{
    if (!g_file[0]) return;
    jb_t b;
    char tmp[FS_PATH_MAX + 32];
    jb_init(&b);
    jb_printf(&b, "{\"next_id\":%d,\"jobs\":[", g_next_id);
    int first = 1;
    for (int i = 0; i < MAX_JOBS; i++) {
        const ad_job_t *j = &g_job[i];
        if (!j->used || j->state == J_FAILED) continue;
        jb_printf(&b, "%s{\"id\":%d,\"state\":\"%s\",\"web\":%s,\"managed\":%s,\"stream_mode\":%d,\"conns\":%d,\"magnet_id\":%lld,\"dir\":",
                  first ? "" : ",", j->id, k_state[j->state], j->web ? "true" : "false",
                  j->managed ? "true" : "false", j->stream_mode, j->conns, j->magnet_id);
        jb_str(&b, j->dir);
        jb_printf(&b, ",\"name\":"); jb_str(&b, j->name);
        jb_printf(&b, ",\"link\":"); jb_str(&b, j->link);
        jb_printf(&b, ",\"orig_link\":"); jb_str(&b, j->orig_link);
        jb_printf(&b, ",\"ad_state\":"); jb_str(&b, j->ad_state);
        jb_printf(&b, ",\"size\":%lld,\"progress\":%.4f,\"seeds\":%d,\"speed\":%lld,\"files\":[",
                  j->size, j->progress, j->seeds, j->speed);
        for (int k = 0; k < j->nfile; k++) {
            jb_printf(&b, "%s{\"id\":%d,\"size\":%lld,\"name\":", k ? "," : "", j->file[k].id, j->file[k].size);
            jb_str(&b, j->file[k].name);
            jb_printf(&b, ",\"link\":"); jb_str(&b, j->file[k].link);
            jb_printf(&b, "}");
        }
        jb_printf(&b, "]}");
        first = 0;
    }
    jb_printf(&b, "]}\n");
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_file);
    FILE *f = b.failed ? NULL : fopen(tmp, "wb");
    int ok = f && fwrite(b.buf, 1, b.len, f) == b.len;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, g_file) != 0) log_line("alldebrid: failed to save state");
    jb_free(&b);
}

static void load_locked(void)
{
    FILE *f = fopen(g_file, "rb");
    if (!f) return;
    char *s = calloc(1, ANSWER_MAX);
    if (!s) { fclose(f); return; }
    size_t got = fread(s, 1, ANSWER_MAX - 1, f);
    fclose(f);
    if (got == 0) { free(s); return; }
    g_next_id = (int)json_num(s, "next_id", 1);
    if (g_next_id < 1) g_next_id = 1;
    const char *p = json_get(s, "jobs"), *item;
    int idx = 0, loaded = 0;
    while (p && idx < MAX_JOBS && (p = json_next(p, &item)) != NULL) {
        ad_job_t *j = &g_job[idx++];
        memset(j, 0, sizeof(*j));
        j->used = 1;
        j->id = (int)json_num(item, "id", g_next_id++);
        char st[16] = "";
        json_str(item, "state", st, sizeof(st));
        j->state = J_WAITING;
        for (int k = 0; k < 4; k++)
            if (!strcmp(st, k_state[k])) j->state = k;
        j->web = json_bool(item, "web", 0);
        j->managed = json_bool(item, "managed", 0);
        j->stream_mode = (int)json_num(item, "stream_mode", -1);
        j->conns = (int)json_num(item, "conns", 0);
        j->magnet_id = json_num(item, "magnet_id", 0);
        json_str(item, "dir", j->dir, sizeof(j->dir));
        json_str(item, "name", j->name, sizeof(j->name));
        json_str(item, "link", j->link, sizeof(j->link));
        json_str(item, "orig_link", j->orig_link, sizeof(j->orig_link));
        json_str(item, "ad_state", j->ad_state, sizeof(j->ad_state));
        j->size = json_num(item, "size", 0);
        j->seeds = (int)json_num(item, "seeds", 0);
        j->speed = json_num(item, "speed", 0);
        const char *fp = json_get(item, "files"), *fi;
        while (fp && j->nfile < AD_MAX_FILES && (fp = json_next(fp, &fi)) != NULL) {
            ad_file_t *af = &j->file[j->nfile++];
            af->id = (int)json_num(fi, "id", j->nfile);
            af->size = json_num(fi, "size", 0);
            json_str(fi, "name", af->name, sizeof(af->name));
            json_str(fi, "link", af->link, sizeof(af->link));
        }
        if (j->id >= g_next_id) g_next_id = j->id + 1;
        loaded++;
    }
    free(s);
    log_line("alldebrid: %d link(s) in the list", loaded);
}

static ad_job_t *find_locked(int id)
{
    for (int i = 0; i < MAX_JOBS; i++)
        if (g_job[i].used && g_job[i].id == id) return &g_job[i];
    return NULL;
}

static void fail_locked(ad_job_t *j, const char *err)
{
    j->state = J_FAILED;
    snprintf(j->error, sizeof(j->error), "%s", err && err[0] ? err : "AllDebrid error");
    memset(j->password, 0, sizeof(j->password));
    log_line("alldebrid %d: failed: %s", j->id, j->error);
    save_locked();
}

/* ---------- handoff to stream or disk download ---------- */

static int handoff_file(int job_id, const char *orig_link, const char *password, const char *name,
                        long long size, const char *dir, int conns, int stream_mode, int managed,
                        char *err, size_t errn)
{
    char safe[256];
    sanitize_name(name, safe, sizeof(safe));
    int want_stream = (stream_mode == 1) || (stream_mode < 0 && settings_pkg_stream_install());
    char sentinel[HTTP_URL_MAX];
    make_sentinel(orig_link, password, sentinel, sizeof(sentinel));

    if (want_stream && is_pkg_name(safe)) {
        if (stream_start(sentinel, dir, safe, size, conns, err, errn)) {
            record_handoff(job_id, 0, 1);
            log_line("alldebrid %d: started direct streaming install for %s", job_id, safe);
            return 1;
        }
        log_line("alldebrid %d: direct stream unavailable (%s), falling back to disk", job_id, err);
    }

    int use_conns = conns > 0 ? conns : DL_CONNS_AUTO;
    int dl_id = dl_add_sized(sentinel, dir, safe, size > 0 ? size : 0, use_conns, 1, NULL, err, errn);
    if (dl_id <= 0) return 0;
    dl_set_origin(dl_id, orig_link, "alldebrid");
    if (managed) dl_set_managed(dl_id, 1);
    record_handoff(job_id, dl_id, 0);
    log_line("alldebrid %d: queued download %d for %s (%lld bytes)", job_id, dl_id, safe, size);
    return dl_id;
}

/* ---------- unlock & direct resolution ---------- */

static int unlock_call(const char *key, const char *link, const char *password,
                       char *dl_url, size_t un, char *name_out, size_t nn, long long *size_out,
                       int *need_pw, char *err, size_t errn)
{
    if (need_pw) *need_pw = 0;
    if (dl_url && un) dl_url[0] = 0;
    if (name_out && nn) name_out[0] = 0;
    if (size_out) *size_out = 0;

    char *enc_l = malloc(LINK_MAX * 2);
    if (!enc_l) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    char enc_p[768];
    url_encode(link, enc_l, LINK_MAX * 2);
    size_t body_cap = strlen(enc_l) + 1024;
    char *body = malloc(body_cap);
    char *resp = malloc(SMALL_MAX);
    if (!body || !resp) {
        free(enc_l); free(body); free(resp);
        snprintf(err, errn, "out of memory");
        return 0;
    }
    if (password && password[0]) {
        url_encode(password, enc_p, sizeof(enc_p));
        snprintf(body, body_cap, "agent=%s&link=%s&password=%s", AD_AGENT, enc_l, enc_p);
    } else {
        snprintf(body, body_cap, "agent=%s&link=%s", AD_AGENT, enc_l);
    }
    free(enc_l);

    int st = 0;
    int ok = ad_http("POST", AD_API "/link/unlock", key, "application/x-www-form-urlencoded",
                     body, strlen(body), resp, SMALL_MAX, &st, err, errn);
    free(body);
    if (!ok) { free(resp); return 0; }

    char ecode[64] = "", emsg[160] = "";
    if (ad_err_from_json(resp, ecode, sizeof(ecode), emsg, sizeof(emsg))) {
        if (!strcasecmp(ecode, "LINK_PASS_PROTECTED") && need_pw) *need_pw = 1;
        snprintf(err, errn, "%s", emsg[0] ? emsg : (ecode[0] ? ecode : "AllDebrid unlock failed"));
        free(resp);
        return 0;
    }
    const char *data = json_get(resp, "data");
    if (!data || *data != '{') {
        snprintf(err, errn, "unexpected AllDebrid response");
        free(resp);
        return 0;
    }
    if (dl_url && un) json_str(data, "link", dl_url, un);
    if (name_out && nn) json_str(data, "filename", name_out, nn);
    if (size_out) *size_out = json_num(data, "filesize", 0);
    free(resp);
    if (dl_url && un && !dl_url[0]) {
        snprintf(err, errn, "AllDebrid returned no download link");
        return 0;
    }
    return 1;
}

int ad_file_link(const char *url, char *out, size_t n, char *err, size_t errn)
{
    char orig[LINK_MAX], pw[256], key[SETTINGS_KEY_MAX];
    if (!parse_sentinel(url, orig, sizeof(orig), pw, sizeof(pw))) return 0;
    if (!settings_ad_key(key, sizeof(key))) {
        snprintf(err, errn, "no AllDebrid API key saved");
        memset(pw, 0, sizeof(pw));
        return -1;
    }
    char h[128];
    int ok = unlock_call(key, orig, pw, out, n, NULL, 0, NULL, NULL, err, errn);
    memset(key, 0, sizeof(key));
    memset(pw, 0, sizeof(pw));
    if (!ok) return -1;
    host_of_url(out, h, sizeof(h));
    log_line("alldebrid: a file link was given (%s)", h[0] ? h : "?");
    return 1;
}

int ad_resolve_direct(const char *link, const char *password, char *out_url, size_t un, long long *out_size,
                      char *err, size_t errn)
{
    char key[SETTINGS_KEY_MAX];
    if (!settings_ad_key(key, sizeof(key))) {
        snprintf(err, errn, "no AllDebrid API key saved");
        return 0;
    }
    int ok = unlock_call(key, link, password, out_url, un, NULL, 0, out_size, NULL, err, errn);
    memset(key, 0, sizeof(key));
    return ok;
}

/* ---------- file tree flattening (n/e/s/l) ---------- */

static void flatten_files(const char *arr, ad_file_t *out, int *cnt, int max_files)
{
    const char *p = arr, *item;
    while (p && *cnt < max_files && (p = json_next(p, &item)) != NULL) {
        if (*item != '{') continue;
        const char *sub = json_get(item, "e");
        if (sub && *sub == '[') {
            flatten_files(sub, out, cnt, max_files);
            continue;
        }
        char lnk[1024] = "", nm[256] = "";
        json_str(item, "l", lnk, sizeof(lnk));
        json_str(item, "n", nm, sizeof(nm));
        long long sz = json_num(item, "s", 0);
        if (lnk[0]) {
            ad_file_t *af = &out[*cnt];
            af->id = *cnt + 1;
            af->size = sz;
            snprintf(af->name, sizeof(af->name), "%s", nm[0] ? nm : "file");
            snprintf(af->link, sizeof(af->link), "%s", lnk);
            (*cnt)++;
        }
    }
}

static int fetch_magnet_files(const char *key, long long magnet_id, ad_file_t *out, int *cnt, char *err, size_t errn)
{
    *cnt = 0;
    char body[128];
    snprintf(body, sizeof(body), "agent=%s&id[]=%lld", AD_AGENT, magnet_id);
    char *resp = malloc(ANSWER_MAX);
    if (!resp) { snprintf(err, errn, "out of memory"); return 0; }
    int st = 0;
    int ok = ad_http("POST", AD_API "/magnet/files", key, "application/x-www-form-urlencoded",
                     body, strlen(body), resp, ANSWER_MAX, &st, err, errn);
    if (!ok) { free(resp); return 0; }
    char ecode[64] = "", emsg[160] = "";
    if (ad_err_from_json(resp, ecode, sizeof(ecode), emsg, sizeof(emsg))) {
        snprintf(err, errn, "%s", emsg[0] ? emsg : "failed to list magnet files");
        free(resp);
        return 0;
    }
    const char *data = json_get(resp, "data");
    const char *marr = data ? json_get(data, "magnets") : NULL;
    const char *mitem = NULL;
    if (marr && *marr == '[') json_next(marr, &mitem);
    else if (marr && *marr == '{') mitem = marr;
    const char *farr = mitem ? json_get(mitem, "files") : NULL;
    if (farr && *farr == '[') flatten_files(farr, out, cnt, AD_MAX_FILES);
    free(resp);
    return *cnt > 0;
}

/* ---------- user key check ---------- */

int ad_check_key(const char *key, char *err, size_t errn)
{
    if (!key || !key[0]) { snprintf(err, errn, "API key is required"); return 0; }
    char *resp = malloc(SMALL_MAX);
    if (!resp) { snprintf(err, errn, "out of memory"); return 0; }
    int st = 0;
    int ok = ad_http("GET", AD_API "/user?agent=" AD_AGENT, key, NULL, NULL, 0, resp, SMALL_MAX, &st, err, errn);
    if (!ok) { free(resp); return 0; }
    char ecode[64] = "", emsg[160] = "";
    if (ad_err_from_json(resp, ecode, sizeof(ecode), emsg, sizeof(emsg))) {
        snprintf(err, errn, "%s", emsg[0] ? emsg : "invalid AllDebrid key");
        free(resp);
        return 0;
    }
    const char *data = json_get(resp, "data");
    const char *user = data ? json_get(data, "user") : NULL;
    if (!user || *user != '{') {
        snprintf(err, errn, "unexpected AllDebrid response");
        free(resp);
        return 0;
    }
    char uname[64] = "";
    json_str(user, "username", uname, sizeof(uname));
    int prem = json_bool(user, "isPremium", 0);
    long long until = json_num(user, "premiumUntil", 0);
    int days = 0;
    if (prem && until > 0) {
        long long left = until - (long long)time(NULL);
        days = left > 0 ? (int)((left + 86399) / 86400) : 0;
    }
    free(resp);
    char saved[SETTINGS_KEY_MAX];
    if (settings_ad_key(saved, sizeof(saved)) && !strcmp(saved, key))
        settings_set_ad_license(prem, days, uname);
    log_line("alldebrid: user=%s premium=%d days=%d (HTTP %d)", uname[0] ? uname : "?", prem, days, st);
    return 1;
}

/* ---------- PIN auth flow ---------- */

int ad_auth_start(char *err, size_t errn)
{
    char *resp = malloc(SMALL_MAX);
    if (!resp) { snprintf(err, errn, "out of memory"); return 0; }
    int st = 0;
    int ok = ad_http("GET", AD_API "/pin/get?agent=" AD_AGENT, NULL, NULL, NULL, 0, resp, SMALL_MAX, &st, err, errn);
    if (!ok) { free(resp); return 0; }
    char ecode[64] = "", emsg[160] = "";
    if (ad_err_from_json(resp, ecode, sizeof(ecode), emsg, sizeof(emsg))) {
        snprintf(err, errn, "%s", emsg[0] ? emsg : "could not get AllDebrid PIN");
        free(resp);
        return 0;
    }
    const char *data = json_get(resp, "data");
    char pin[32] = "", check[128] = "", uurl[384] = "", base[128] = "";
    long long exp = 600;
    if (data && *data == '{') {
        json_str(data, "pin", pin, sizeof(pin));
        json_str(data, "check", check, sizeof(check));
        json_str(data, "user_url", uurl, sizeof(uurl));
        json_str(data, "base_url", base, sizeof(base));
        exp = json_num(data, "expires_in", 600);
    }
    free(resp);
    if (!pin[0] || !check[0]) {
        snprintf(err, errn, "AllDebrid returned an empty PIN");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    memset(&g_auth, 0, sizeof(g_auth));
    g_auth.state = A_WAITING;
    snprintf(g_auth.pin, sizeof(g_auth.pin), "%s", pin);
    snprintf(g_auth.check, sizeof(g_auth.check), "%s", check);
    snprintf(g_auth.url, sizeof(g_auth.url), "%s", uurl[0] ? uurl : "https://alldebrid.com/pin/");
    snprintf(g_auth.friendly, sizeof(g_auth.friendly), "%s", base[0] ? base : "https://alldebrid.com/pin/");
    g_auth.next = now_ms() + 3000;
    g_auth.until = now_ms() + (exp > 30 ? exp : 600) * 1000LL;
    pthread_mutex_unlock(&g_lock);
    log_line("alldebrid: PIN auth started (%s)", g_auth.friendly);
    return 1;
}

void ad_auth_cancel(void)
{
    pthread_mutex_lock(&g_lock);
    memset(&g_auth, 0, sizeof(g_auth));
    g_auth.state = A_IDLE;
    pthread_mutex_unlock(&g_lock);
}

void ad_auth_json(jb_t *b)
{
    pthread_mutex_lock(&g_lock);
    if (g_auth.state == A_IDLE || ((g_auth.state == A_DONE || g_auth.state == A_FAILED) && now_ms() - g_auth.ended > 15000)) {
        jb_printf(b, "\"ad_auth\":null");
        pthread_mutex_unlock(&g_lock);
        return;
    }
    long long left = g_auth.until > now_ms() ? (g_auth.until - now_ms()) / 1000 : 0;
    jb_printf(b, "\"ad_auth\":{\"state\":\"%s\",\"code\":", k_auth_state[g_auth.state]);
    jb_str(b, g_auth.pin);
    jb_printf(b, ",\"url\":"); jb_str(b, g_auth.url);
    jb_printf(b, ",\"friendly\":"); jb_str(b, g_auth.friendly);
    jb_printf(b, ",\"left\":%lld,\"error\":", left);
    jb_str(b, g_auth.error);
    jb_printf(b, "}");
    pthread_mutex_unlock(&g_lock);
}

static void tick_auth(void)
{
    char pin[32], check[128];
    pthread_mutex_lock(&g_lock);
    if (g_auth.state != A_WAITING || now_ms() < g_auth.next) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    if (now_ms() >= g_auth.until) {
        g_auth.state = A_FAILED;
        g_auth.ended = now_ms();
        snprintf(g_auth.error, sizeof(g_auth.error), "PIN expired");
        pthread_mutex_unlock(&g_lock);
        return;
    }
    snprintf(pin, sizeof(pin), "%s", g_auth.pin);
    snprintf(check, sizeof(check), "%s", g_auth.check);
    g_auth.next = now_ms() + 4000;
    pthread_mutex_unlock(&g_lock);

    char url[512], resp[4096], err[192] = "";
    char enc_c[256], enc_p[64];
    url_encode(check, enc_c, sizeof(enc_c));
    url_encode(pin, enc_p, sizeof(enc_p));
    snprintf(url, sizeof(url), AD_API "/pin/check?agent=" AD_AGENT "&check=%s&pin=%s", enc_c, enc_p);
    int st = 0;
    if (!ad_http("GET", url, NULL, NULL, NULL, 0, resp, sizeof(resp), &st, err, sizeof(err))) return;
    const char *data = json_get(resp, "data");
    if (!data || *data != '{') return;
    if (!json_bool(data, "activated", 0)) return;
    char apikey[SETTINGS_KEY_MAX] = "";
    json_str(data, "apikey", apikey, sizeof(apikey));
    if (!apikey[0]) return;
    settings_set_ad_key(apikey);
    settings_set_ad_default(1);
    ad_check_key(apikey, err, sizeof(err));
    memset(apikey, 0, sizeof(apikey));
    pthread_mutex_lock(&g_lock);
    g_auth.state = A_DONE;
    g_auth.ended = now_ms();
    pthread_mutex_unlock(&g_lock);
    log_line("alldebrid: PIN authorization completed");
}

/* ---------- live hosters (30 min cache) ---------- */

static void append_host_unique(jb_t *b, int *first, const char *dom, char (*seen)[64], int *seen_n, int seen_max)
{
    if (!dom || !dom[0]) return;
    char clean[64];
    size_t o = 0;
    for (const char *p = dom; *p && o + 1 < sizeof(clean); p++)
        clean[o++] = (char)tolower((unsigned char)*p);
    clean[o] = 0;
    if (!clean[0]) return;
    for (int i = 0; i < *seen_n; i++)
        if (!strcmp(seen[i], clean)) return;
    if (*seen_n < seen_max) snprintf(seen[(*seen_n)++], 64, "%s", clean);
    if (!*first) jb_printf(b, ",");
    *first = 0;
    jb_str(b, clean);
}

void ad_hosters_json(jb_t *b, int force_refresh)
{
    long long now = now_ms();
    pthread_mutex_lock(&g_lock);
    if (!force_refresh && g_hosters_json && now - g_hosters_at < 30LL * 60 * 1000) {
        jb_printf(b, "%s", g_hosters_json);
        pthread_mutex_unlock(&g_lock);
        return;
    }
    pthread_mutex_unlock(&g_lock);

    char *resp = malloc(ANSWER_MAX);
    char err[128] = "";
    int st = 0;
    int ok = resp && ad_http("GET", AD_API "/hosts?agent=" AD_AGENT "&hostsOnly=1", NULL, NULL, NULL, 0, resp, ANSWER_MAX, &st, err, sizeof(err));
    if (!ok || st != 200) {
        free(resp);
        pthread_mutex_lock(&g_lock);
        if (g_hosters_json) jb_printf(b, "%s", g_hosters_json);
        else jb_printf(b, "{\"live\":false,\"up\":[],\"down\":[]}");
        pthread_mutex_unlock(&g_lock);
        return;
    }

    jb_t up, down;
    jb_init(&up);
    jb_init(&down);
    int f_up = 1, f_dn = 1;
    const int MAX_SEEN = 1024;
    char (*seen_up)[64] = calloc((size_t)MAX_SEEN, 64);
    char (*seen_dn)[64] = calloc((size_t)MAX_SEEN, 64);
    int n_up = 0, n_dn = 0;

    const char *data = json_get(resp, "data");
    const char *hosts = data ? json_get(data, "hosts") : NULL;
    if (hosts && *hosts == '{' && seen_up && seen_dn) {
        /* Walk top-level entries inside "hosts": { "name": { "domain":..., "domains":[...], "status":true/false }, ... } */
        const char *p = hosts + 1;
        while (*p && *p != '}') {
            while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) p++;
            if (*p != '"') break;
            p++;
            while (*p && *p != '"') { if (*p == '\\' && p[1]) p++; p++; }
            if (*p == '"') p++;
            while (*p && (*p == ' ' || *p == '\t' || *p == ':')) p++;
            if (*p != '{') break;
            const char *obj = p;
            int status = json_bool(obj, "status", 1);
            char dom[64] = "";
            if (json_str(obj, "domain", dom, sizeof(dom)) && dom[0]) {
                if (status) append_host_unique(&up, &f_up, dom, seen_up, &n_up, MAX_SEEN);
                else append_host_unique(&down, &f_dn, dom, seen_dn, &n_dn, MAX_SEEN);
            }
            const char *darr = json_get(obj, "domains"), *di;
            if (darr && *darr == '[') {
                while ((darr = json_next(darr, &di)) != NULL) {
                    if (json_str_at(di, dom, sizeof(dom)) && dom[0]) {
                        if (status) append_host_unique(&up, &f_up, dom, seen_up, &n_up, MAX_SEEN);
                        else append_host_unique(&down, &f_dn, dom, seen_dn, &n_dn, MAX_SEEN);
                    }
                }
            }
            /* Advance past matching '}' */
            int depth = 1;
            p++;
            while (*p && depth > 0) {
                if (*p == '"') {
                    p++;
                    while (*p && *p != '"') { if (*p == '\\' && p[1]) p++; p++; }
                    if (*p == '"') p++;
                    continue;
                }
                if (*p == '{') depth++;
                else if (*p == '}') depth--;
                p++;
            }
        }
    }
    free(seen_up);
    free(seen_dn);
    free(resp);

    jb_t out;
    jb_init(&out);
    jb_printf(&out, "{\"live\":true,\"up\":[%s],\"down\":[%s]}", up.buf ? up.buf : "", down.buf ? down.buf : "");
    jb_free(&up);
    jb_free(&down);
    if (!out.failed && out.buf) {
        pthread_mutex_lock(&g_lock);
        free(g_hosters_json);
        g_hosters_json = strdup(out.buf);
        g_hosters_at = now;
        pthread_mutex_unlock(&g_lock);
        jb_printf(b, "%s", out.buf);
        log_line("alldebrid: hosters refreshed (%d up, %d down)", n_up, n_dn);
    } else {
        jb_printf(b, "{\"live\":false,\"up\":[],\"down\":[]}");
    }
    jb_free(&out);
}

/* ---------- job worker steps ---------- */

static void step_add(const ad_job_t *copy)
{
    char key[SETTINGS_KEY_MAX], err[192] = "";
    if (!settings_ad_key(key, sizeof(key))) {
        pthread_mutex_lock(&g_lock);
        ad_job_t *j = find_locked(copy->id);
        if (j) fail_locked(j, "no AllDebrid API key saved");
        pthread_mutex_unlock(&g_lock);
        return;
    }

    if (copy->web) {
        char dl_url[LINK_MAX] = "", name[256] = "";
        long long size = 0;
        int need_pw = 0;
        int ok = unlock_call(key, copy->link, copy->password, dl_url, sizeof(dl_url), name, sizeof(name),
                             &size, &need_pw, err, sizeof(err));
        memset(key, 0, sizeof(key));
        if (!ok) {
            pthread_mutex_lock(&g_lock);
            ad_job_t *j = find_locked(copy->id);
            if (j) {
                j->need_password = need_pw;
                fail_locked(j, err);
            }
            pthread_mutex_unlock(&g_lock);
            return;
        }
        int handed = handoff_file(copy->id, copy->link, copy->password, name[0] ? name : copy->name,
                                  size, copy->dir, copy->conns, copy->stream_mode, copy->managed, err, sizeof(err));
        pthread_mutex_lock(&g_lock);
        ad_job_t *j = find_locked(copy->id);
        if (j) {
            if (handed > 0) {
                memset(j->password, 0, sizeof(j->password));
                j->used = 0;
                save_locked();
            } else {
                fail_locked(j, err[0] ? err : "could not start download");
            }
        }
        pthread_mutex_unlock(&g_lock);
        return;
    }

    /* Magnet upload */
    char *enc_m = malloc(LINK_MAX * 2);
    if (!enc_m) {
        memset(key, 0, sizeof(key));
        return;
    }
    url_encode(copy->link, enc_m, LINK_MAX * 2);
    size_t body_cap = strlen(enc_m) + 128;
    char *body = malloc(body_cap);
    char *resp = malloc(SMALL_MAX);
    if (!body || !resp) {
        free(enc_m); free(body); free(resp); memset(key, 0, sizeof(key));
        return;
    }
    snprintf(body, body_cap, "agent=%s&magnets[]=%s", AD_AGENT, enc_m);
    free(enc_m);
    int st = 0;
    int ok = ad_http("POST", AD_API "/magnet/upload", key, "application/x-www-form-urlencoded",
                     body, strlen(body), resp, SMALL_MAX, &st, err, sizeof(err));
    free(body);
    memset(key, 0, sizeof(key));
    if (!ok) {
        free(resp);
        pthread_mutex_lock(&g_lock);
        ad_job_t *j = find_locked(copy->id);
        if (j && ++j->tries >= MAX_TRIES) fail_locked(j, err);
        else if (j) j->next = now_ms() + RETRY_MS;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    char ecode[64] = "", emsg[160] = "";
    if (ad_err_from_json(resp, ecode, sizeof(ecode), emsg, sizeof(emsg))) {
        free(resp);
        pthread_mutex_lock(&g_lock);
        ad_job_t *j = find_locked(copy->id);
        if (j) fail_locked(j, emsg[0] ? emsg : "magnet rejected by AllDebrid");
        pthread_mutex_unlock(&g_lock);
        return;
    }
    const char *data = json_get(resp, "data");
    const char *marr = data ? json_get(data, "magnets") : NULL;
    const char *mitem = NULL;
    if (marr && *marr == '[') json_next(marr, &mitem);
    long long mid = mitem ? json_num(mitem, "id", 0) : 0;
    char mname[256] = "";
    long long msize = 0;
    if (mitem) {
        json_str(mitem, "name", mname, sizeof(mname));
        msize = json_num(mitem, "size", 0);
    }
    free(resp);
    pthread_mutex_lock(&g_lock);
    ad_job_t *j = find_locked(copy->id);
    if (j) {
        if (mid > 0) {
            j->magnet_id = mid;
            j->state = J_WAITING;
            j->next = now_ms() + 1500;
            snprintf(j->ad_state, sizeof(j->ad_state), "queued");
            if (mname[0]) snprintf(j->name, sizeof(j->name), "%s", mname);
            if (msize > 0) j->size = msize;
            log_line("alldebrid %d: magnet accepted (id=%lld)", j->id, mid);
            save_locked();
        } else {
            fail_locked(j, "AllDebrid returned no magnet id");
        }
    }
    pthread_mutex_unlock(&g_lock);
}

static void step_follow(const ad_job_t *copy)
{
    char key[SETTINGS_KEY_MAX], err[192] = "";
    if (!settings_ad_key(key, sizeof(key))) return;
    char url[256];
    snprintf(url, sizeof(url), AD_API41 "/magnet/status?agent=" AD_AGENT "&id=%lld", copy->magnet_id);
    char *resp = malloc(SMALL_MAX);
    if (!resp) { memset(key, 0, sizeof(key)); return; }
    int st = 0;
    int ok = ad_http("GET", url, key, NULL, NULL, 0, resp, SMALL_MAX, &st, err, sizeof(err));
    if (!ok) {
        free(resp); memset(key, 0, sizeof(key));
        pthread_mutex_lock(&g_lock);
        ad_job_t *j = find_locked(copy->id);
        if (j) j->next = now_ms() + RETRY_MS;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    char ecode[64] = "", emsg[160] = "";
    if (ad_err_from_json(resp, ecode, sizeof(ecode), emsg, sizeof(emsg))) {
        free(resp); memset(key, 0, sizeof(key));
        pthread_mutex_lock(&g_lock);
        ad_job_t *j = find_locked(copy->id);
        if (j) fail_locked(j, emsg[0] ? emsg : "magnet status failed");
        pthread_mutex_unlock(&g_lock);
        return;
    }
    const char *data = json_get(resp, "data");
    const char *m = data ? json_get(data, "magnets") : NULL;
    if (m && *m == '[') { const char *first = NULL; json_next(m, &first); m = first; }
    if (!m || *m != '{') {
        free(resp); memset(key, 0, sizeof(key));
        pthread_mutex_lock(&g_lock);
        ad_job_t *j = find_locked(copy->id);
        if (j) j->next = now_ms() + POLL_MS;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    int sc = (int)json_num(m, "statusCode", 0);
    long long sz = json_num(m, "size", 0);
    long long dl = json_num(m, "downloaded", 0);
    long long spd = json_num(m, "downloadSpeed", 0);
    int seeds = (int)json_num(m, "seeders", 0);
    char fname[256] = "", status_txt[32] = "";
    json_str(m, "filename", fname, sizeof(fname));
    json_str(m, "status", status_txt, sizeof(status_txt));
    free(resp);

    if (sc >= 5) {
        memset(key, 0, sizeof(key));
        pthread_mutex_lock(&g_lock);
        ad_job_t *j = find_locked(copy->id);
        if (j) fail_locked(j, status_txt[0] ? status_txt : "AllDebrid magnet error");
        pthread_mutex_unlock(&g_lock);
        return;
    }

    if (sc == 4) {
        ad_file_t *files = calloc(AD_MAX_FILES, sizeof(*files));
        int nf = 0;
        int gotf = files && fetch_magnet_files(key, copy->magnet_id, files, &nf, err, sizeof(err));
        memset(key, 0, sizeof(key));
        if (!gotf || nf <= 0) {
            free(files);
            pthread_mutex_lock(&g_lock);
            ad_job_t *j = find_locked(copy->id);
            if (j) fail_locked(j, err[0] ? err : "magnet has no downloadable files");
            pthread_mutex_unlock(&g_lock);
            return;
        }
        if (nf == 1) {
            int handed = handoff_file(copy->id, files[0].link, "", files[0].name, files[0].size,
                                      copy->dir, copy->conns, copy->stream_mode, copy->managed, err, sizeof(err));
            free(files);
            pthread_mutex_lock(&g_lock);
            ad_job_t *j = find_locked(copy->id);
            if (j) {
                if (handed > 0) { j->used = 0; save_locked(); }
                else fail_locked(j, err);
            }
            pthread_mutex_unlock(&g_lock);
            return;
        }
        pthread_mutex_lock(&g_lock);
        ad_job_t *j = find_locked(copy->id);
        if (j) {
            j->state = J_CHOOSE;
            j->progress = 1.0;
            j->nfile = nf;
            for (int k = 0; k < nf; k++) j->file[k] = files[k];
            if (fname[0]) snprintf(j->name, sizeof(j->name), "%s", fname);
            if (sz > 0) j->size = sz;
            snprintf(j->ad_state, sizeof(j->ad_state), "ready");
            save_locked();
        }
        pthread_mutex_unlock(&g_lock);
        free(files);
        return;
    }

    memset(key, 0, sizeof(key));
    pthread_mutex_lock(&g_lock);
    ad_job_t *j = find_locked(copy->id);
    if (j) {
        if (fname[0]) snprintf(j->name, sizeof(j->name), "%s", fname);
        if (sz > 0) j->size = sz;
        j->progress = (sz > 0 && dl > 0) ? (double)dl / (double)sz : 0.0;
        if (j->progress > 1.0) j->progress = 1.0;
        j->speed = spd;
        j->seeds = seeds;
        snprintf(j->ad_state, sizeof(j->ad_state), "%s", status_txt[0] ? status_txt : (sc == 2 ? "compressing" : sc == 3 ? "uploading" : sc == 1 ? "downloading" : "queued"));
        if ((sc == 2 || sc == 3) && !j->notified_proc) {
            j->notified_proc = 1;
            notify_ps5(ui_text(UI_AD_PROCESSING), j->name[0] ? j->name : "torrent");
        }
        j->next = now_ms() + POLL_MS;
    }
    pthread_mutex_unlock(&g_lock);
}

static void *worker(void *arg)
{
    static ad_job_t copy;
    (void)arg;
    while (g_running) {
        tick_auth();
        int have = 0, adding = 0;
        long long now = now_ms();
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < MAX_JOBS; i++) {
            ad_job_t *j = &g_job[i];
            if (!j->used || (j->state != J_ADDING && j->state != J_WAITING) || now < j->next) continue;
            copy = *j;
            adding = (j->state == J_ADDING);
            j->next = now + POLL_MS;
            have = 1;
            break;
        }
        pthread_mutex_unlock(&g_lock);
        if (have) {
            if (adding) step_add(&copy);
            else step_follow(&copy);
        } else {
            sleep_ms(500);
        }
    }
    return NULL;
}

/* ---------- public API ---------- */

static void load_hidden_locked(void)
{
    g_nhidden = 0;
    FILE *f = fopen(g_hidden_file, "rb");
    if (!f) return;
    char *s = calloc(1, 128 * 1024);
    if (!s) { fclose(f); return; }
    size_t got = fread(s, 1, 128 * 1024 - 1, f);
    fclose(f);
    if (got > 0) {
        const char *p = json_get(s, "hidden"), *item;
        if (p && *p == '[') {
            while (g_nhidden < MAX_HIDDEN && (p = json_next(p, &item)) != NULL) {
                char u[512] = "";
                if (json_str_at(item, u, sizeof(u)) && u[0])
                    snprintf(g_hidden[g_nhidden++], sizeof(g_hidden[0]), "%s", u);
            }
        }
    }
    free(s);
}

static void save_hidden_locked(void)
{
    if (!g_hidden_file[0]) return;
    jb_t b;
    jb_init(&b);
    jb_printf(&b, "{\"hidden\":[");
    for (int i = 0; i < g_nhidden; i++) {
        if (i) jb_printf(&b, ",");
        jb_str(&b, g_hidden[i]);
    }
    jb_printf(&b, "]}");
    if (!b.failed && b.buf) {
        char tmp[FS_PATH_MAX + 40];
        snprintf(tmp, sizeof(tmp), "%s.tmp", g_hidden_file);
        FILE *f = fopen(tmp, "wb");
        if (f) {
            fwrite(b.buf, 1, b.len, f);
            fclose(f);
            rename(tmp, g_hidden_file);
        }
    }
    jb_free(&b);
}

static int is_hidden_locked(const char *lnk)
{
    if (!lnk || !lnk[0]) return 0;
    for (int i = 0; i < g_nhidden; i++)
        if (!strncmp(g_hidden[i], lnk, sizeof(g_hidden[0]) - 1)) return 1;
    return 0;
}

static void add_hidden_locked(const char *lnk)
{
    if (!lnk || !lnk[0] || is_hidden_locked(lnk)) return;
    if (g_nhidden >= MAX_HIDDEN) {
        memmove(&g_hidden[0], &g_hidden[1], sizeof(g_hidden[0]) * (MAX_HIDDEN - 1));
        g_nhidden = MAX_HIDDEN - 1;
    }
    snprintf(g_hidden[g_nhidden++], sizeof(g_hidden[0]), "%s", lnk);
    save_hidden_locked();
}

int ad_init(const char *state_dir)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_file, sizeof(g_file), "%s/alldebrid.json", state_dir);
    snprintf(g_hidden_file, sizeof(g_hidden_file), "%s/alldebrid_hidden.json", state_dir);
    load_locked();
    load_hidden_locked();
    pthread_mutex_unlock(&g_lock);
    char key[SETTINGS_KEY_MAX], err[128] = "";
    if (settings_ad_key(key, sizeof(key))) {
        ad_check_key(key, err, sizeof(err));
        memset(key, 0, sizeof(key));
    }
    g_running = 1;
    if (thread_start(&g_thread, worker, NULL, "alldebrid")) return 1;
    g_running = 0;
    return 0;
}

void ad_stop(void)
{
    if (!g_running) return;
    g_running = 0;
    pthread_join(g_thread, NULL);
    pthread_mutex_lock(&g_lock);
    save_locked();
    free(g_hosters_json);
    g_hosters_json = NULL;
    pthread_mutex_unlock(&g_lock);
}

int ad_add_managed(const char *link, const char *dir, int conns, const char *password, int stream_mode, char *err, size_t errn)
{
    if (!link || !link[0]) { snprintf(err, errn, "link is required"); return 0; }
    if (!is_magnet(link) && strncmp(link, "http://", 7) && strncmp(link, "https://", 8)) {
        snprintf(err, errn, "unsupported link for AllDebrid");
        return 0;
    }
    char key[SETTINGS_KEY_MAX];
    if (!settings_ad_key(key, sizeof(key))) {
        snprintf(err, errn, "no AllDebrid API key saved");
        return 0;
    }
    memset(key, 0, sizeof(key));
    char real[FS_PATH_MAX];
    if (!fs_resolve(dir, real, sizeof(real))) {
        snprintf(err, errn, "the folder is outside the allowed drives");
        return 0;
    }
    int web = !is_magnet(link);
    pthread_mutex_lock(&g_lock);
    int slot = -1;
    for (int i = 0; i < MAX_JOBS; i++)
        if (!g_job[i].used) { slot = i; break; }
    if (slot < 0) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "AllDebrid queue is full");
        return 0;
    }
    ad_job_t *j = &g_job[slot];
    memset(j, 0, sizeof(*j));
    j->used = 1;
    j->id = g_next_id++;
    j->state = J_ADDING;
    j->web = web;
    j->managed = 1;
    j->stream_mode = stream_mode;
    j->conns = conns;
    snprintf(j->dir, sizeof(j->dir), "%s", real);
    snprintf(j->link, sizeof(j->link), "%s", link);
    snprintf(j->orig_link, sizeof(j->orig_link), "%s", link);
    if (password && password[0]) snprintf(j->password, sizeof(j->password), "%s", password);
    snprintf(j->name, sizeof(j->name), "%s", web ? "AllDebrid link" : "AllDebrid magnet");
    j->next = now_ms();
    int id = j->id;
    save_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("alldebrid %d: %s added, to %s", id, web ? "hoster link" : "magnet", real);
    return id;
}

int ad_add_mode(const char *link, const char *dir, int conns, const char *password, int stream_mode, char *err, size_t errn)
{
    int id = ad_add_managed(link, dir, conns, password, stream_mode, err, errn);
    if (id > 0) ad_set_managed(id, 0);
    return id;
}

int ad_add(const char *link, const char *dir, int conns, const char *password, char *err, size_t errn)
{
    return ad_add_mode(link, dir, conns, password, -1, err, errn);
}

void ad_set_managed(int id, int managed)
{
    pthread_mutex_lock(&g_lock);
    ad_job_t *j = find_locked(id);
    if (j) {
        j->managed = managed ? 1 : 0;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
}

int ad_add_torrent_file(const char *name, const unsigned char *data, size_t len, const char *dir, int conns,
                        int stream_mode, char *err, size_t errn)
{
    if (!data || len == 0 || len > 4 * 1024 * 1024) {
        snprintf(err, errn, "invalid torrent file size");
        return 0;
    }
    char key[SETTINGS_KEY_MAX];
    if (!settings_ad_key(key, sizeof(key))) {
        snprintf(err, errn, "no AllDebrid API key saved");
        return 0;
    }
    char real[FS_PATH_MAX];
    if (!fs_resolve(dir, real, sizeof(real))) {
        memset(key, 0, sizeof(key));
        snprintf(err, errn, "the folder is outside the allowed drives");
        return 0;
    }
    const char *boundary = "----RelayAllDebridBoundary7f3a";
    char head[512], tail[64];
    char safe[256];
    sanitize_name(name && name[0] ? name : "upload.torrent", safe, sizeof(safe));
    int hn = snprintf(head, sizeof(head),
                      "--%s\r\nContent-Disposition: form-data; name=\"agent\"\r\n\r\n%s\r\n"
                      "--%s\r\nContent-Disposition: form-data; name=\"files[]\"; filename=\"%s\"\r\n"
                      "Content-Type: application/x-bittorrent\r\n\r\n",
                      boundary, AD_AGENT, boundary, safe);
    int tn = snprintf(tail, sizeof(tail), "\r\n--%s--\r\n", boundary);
    size_t body_len = (size_t)hn + len + (size_t)tn;
    char *body = malloc(body_len);
    char *resp = malloc(SMALL_MAX);
    if (!body || !resp) {
        free(body); free(resp); memset(key, 0, sizeof(key));
        snprintf(err, errn, "out of memory");
        return 0;
    }
    memcpy(body, head, (size_t)hn);
    memcpy(body + hn, data, len);
    memcpy(body + hn + len, tail, (size_t)tn);
    char ctype[128];
    snprintf(ctype, sizeof(ctype), "multipart/form-data; boundary=%s", boundary);
    int st = 0;
    int ok = ad_http("POST", AD_API "/magnet/upload/file", key, ctype, body, body_len, resp, SMALL_MAX, &st, err, errn);
    free(body);
    memset(key, 0, sizeof(key));
    if (!ok) { free(resp); return 0; }

    char ecode[64] = "", emsg[160] = "";
    if (ad_err_from_json(resp, ecode, sizeof(ecode), emsg, sizeof(emsg))) {
        snprintf(err, errn, "%s", emsg[0] ? emsg : "torrent upload failed");
        free(resp);
        return 0;
    }
    const char *data_o = json_get(resp, "data");
    const char *farr = data_o ? json_get(data_o, "files") : NULL;
    const char *fi = NULL;
    if (farr && *farr == '[') json_next(farr, &fi);
    long long mid = fi ? json_num(fi, "id", 0) : 0;
    char mname[256] = "";
    long long msize = 0;
    if (fi) {
        json_str(fi, "name", mname, sizeof(mname));
        msize = json_num(fi, "size", 0);
    }
    free(resp);
    if (mid <= 0) {
        snprintf(err, errn, "AllDebrid returned no magnet id");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    int slot = -1;
    for (int i = 0; i < MAX_JOBS; i++)
        if (!g_job[i].used) { slot = i; break; }
    if (slot < 0) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "AllDebrid queue is full");
        return 0;
    }
    ad_job_t *j = &g_job[slot];
    memset(j, 0, sizeof(*j));
    j->used = 1;
    j->id = g_next_id++;
    j->state = J_WAITING;
    j->magnet_id = mid;
    j->stream_mode = stream_mode;
    j->conns = conns;
    snprintf(j->dir, sizeof(j->dir), "%s", real);
    snprintf(j->name, sizeof(j->name), "%s", mname[0] ? mname : safe);
    snprintf(j->ad_state, sizeof(j->ad_state), "queued");
    j->size = msize;
    j->next = now_ms() + 1500;
    int id = j->id;
    save_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("alldebrid %d: .torrent uploaded (id=%lld)", id, mid);
    return id;
}

int ad_pick(int id, const int *ids, int n, char *err, size_t errn)
{
    if (!ids || n <= 0) { snprintf(err, errn, "select at least one file"); return 0; }
    ad_job_t *copy = malloc(sizeof(*copy));
    if (!copy) { snprintf(err, errn, "out of memory"); return 0; }
    int found = 0;
    pthread_mutex_lock(&g_lock);
    ad_job_t *j = find_locked(id);
    if (j && j->state == J_CHOOSE) { *copy = *j; found = 1; }
    pthread_mutex_unlock(&g_lock);
    if (!found) { free(copy); snprintf(err, errn, "job is not waiting for selection"); return 0; }

    int added = 0;
    for (int k = 0; k < n; k++) {
        for (int i = 0; i < copy->nfile; i++) {
            if (copy->file[i].id != ids[k]) continue;
            if (handoff_file(copy->id, copy->file[i].link, "", copy->file[i].name, copy->file[i].size,
                             copy->dir, copy->conns, copy->stream_mode, copy->managed, err, errn) > 0)
                added++;
            break;
        }
    }
    free(copy);
    if (added == 0) return 0;
    pthread_mutex_lock(&g_lock);
    j = find_locked(id);
    if (j) { j->used = 0; save_locked(); }
    pthread_mutex_unlock(&g_lock);
    return 1;
}

int ad_retry_password(int id, const char *password, char *err, size_t errn)
{
    pthread_mutex_lock(&g_lock);
    ad_job_t *j = find_locked(id);
    int ok = j && j->used && j->web && j->state == J_FAILED;
    if (ok) {
        j->state = J_ADDING;
        j->need_password = 0;
        j->error[0] = 0;
        j->tries = 0;
        snprintf(j->password, sizeof(j->password), "%s", password ? password : "");
        j->next = now_ms();
        save_locked();
    } else {
        snprintf(err, errn, "no such failed link");
    }
    pthread_mutex_unlock(&g_lock);
    return ok;
}

int ad_fallback_direct(int id, char *err, size_t errn)
{
    char *lnk = malloc(LINK_MAX);
    char dir[FS_PATH_MAX] = "";
    int conns = 0, ok = 0;
    if (!lnk) { snprintf(err, errn, "out of memory"); return 0; }
    pthread_mutex_lock(&g_lock);
    ad_job_t *j = find_locked(id);
    if (j && j->used && j->web && j->link[0]) {
        snprintf(lnk, LINK_MAX, "%s", j->link);
        snprintf(dir, sizeof(dir), "%s", j->dir);
        conns = j->conns;
        ok = 1;
    }
    pthread_mutex_unlock(&g_lock);
    if (!ok) { free(lnk); snprintf(err, errn, "no such web link"); return 0; }
    int dl_id = dl_add(lnk, dir, "", conns > 0 ? conns : DL_CONNS_AUTO, 1, NULL, err, errn);
    free(lnk);
    if (dl_id <= 0) return 0;
    pthread_mutex_lock(&g_lock);
    j = find_locked(id);
    if (j) { j->used = 0; save_locked(); }
    pthread_mutex_unlock(&g_lock);
    return 1;
}

int ad_remove(int id)
{
    pthread_mutex_lock(&g_lock);
    ad_job_t *j = find_locked(id);
    int ok = j != NULL;
    if (ok) { j->used = 0; memset(j->password, 0, sizeof(j->password)); save_locked(); }
    pthread_mutex_unlock(&g_lock);
    return ok;
}

int ad_is_active(void)
{
    int on = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_JOBS; i++)
        if (g_job[i].used && (g_job[i].state == J_ADDING || g_job[i].state == J_WAITING)) { on = 1; break; }
    pthread_mutex_unlock(&g_lock);
    return on;
}

int ad_get_status(int id, char *state_out, size_t sn, int *dl_id_out, int *stream_out, char *err_out, size_t en)
{
    int found = 0;
    if (state_out && sn) state_out[0] = 0;
    if (dl_id_out) *dl_id_out = 0;
    if (stream_out) *stream_out = 0;
    if (err_out && en) err_out[0] = 0;
    pthread_mutex_lock(&g_lock);
    ad_job_t *j = find_locked(id);
    if (j) {
        found = 1;
        if (state_out && sn) snprintf(state_out, sn, "%s", k_state[j->state]);
        if (err_out && en) snprintf(err_out, en, "%s", j->state == J_FAILED ? j->error : "");
    } else {
        for (int i = 0; i < MAX_HANDOFF; i++) {
            if (g_handoff[i].id == id) {
                found = 1;
                if (state_out && sn) snprintf(state_out, sn, "handed_off");
                if (dl_id_out) *dl_id_out = g_handoff[i].dl_id;
                if (stream_out) *stream_out = g_handoff[i].used_stream;
                break;
            }
        }
    }
    pthread_mutex_unlock(&g_lock);
    return found;
}

void ad_json(jb_t *b)
{
    pthread_mutex_lock(&g_lock);
    jb_printf(b, "\"alldebrid\":[");
    int first = 1;
    for (int i = 0; i < MAX_JOBS; i++) {
        const ad_job_t *j = &g_job[i];
        if (!j->used) continue;
        jb_printf(b, "%s{\"id\":%d,\"state\":\"%s\",\"ad_state\":", first ? "" : ",", j->id, k_state[j->state]);
        jb_str(b, j->ad_state);
        jb_printf(b, ",\"name\":"); jb_str(b, j->name);
        jb_printf(b, ",\"dir\":"); jb_str(b, j->dir);
        jb_printf(b, ",\"web\":%s,\"managed\":%s,\"need_password\":%s,\"size\":%lld,\"progress\":%.4f,\"speed\":%lld,\"seeds\":%d,\"error\":",
                  j->web ? "true" : "false", j->managed ? "true" : "false",
                  j->need_password ? "true" : "false", j->size, j->progress, j->speed, j->seeds);
        jb_str(b, j->error);
        jb_printf(b, ",\"files\":[");
        for (int k = 0; k < j->nfile; k++) {
            jb_printf(b, "%s{\"id\":%d,\"size\":%lld,\"name\":", k ? "," : "", j->file[k].id, j->file[k].size);
            jb_str(b, j->file[k].name);
            jb_printf(b, "}");
        }
        jb_printf(b, "]}");
        first = 0;
    }
    jb_printf(b, "]");
    pthread_mutex_unlock(&g_lock);
}

/* ---------- library ---------- */

int ad_library_json(jb_t *b, char *err, size_t errn)
{
    char key[SETTINGS_KEY_MAX];
    if (!settings_ad_key(key, sizeof(key))) {
        snprintf(err, errn, "no AllDebrid API key saved");
        return 0;
    }
    char *resp = malloc(ANSWER_MAX);
    if (!resp) { memset(key, 0, sizeof(key)); snprintf(err, errn, "out of memory"); return 0; }

    jb_printf(b, "{\"ok\":true,\"items\":[");
    int first = 1;

    /* 1. Ready magnets */
    int st = 0;
    if (ad_http("GET", AD_API41 "/magnet/status?agent=" AD_AGENT "&status=ready", key, NULL, NULL, 0,
                resp, ANSWER_MAX, &st, err, errn) && st == 200) {
        const char *data = json_get(resp, "data");
        const char *arr = data ? json_get(data, "magnets") : NULL, *item;
        if (arr && *arr == '[') while ((arr = json_next(arr, &item)) != NULL) {
            long long mid = json_num(item, "id", 0);
            if (mid <= 0) continue;
            char nm[256] = "";
            json_str(item, "filename", nm, sizeof(nm));
            long long sz = json_num(item, "size", 0);
            long long date = json_num(item, "completionDate", 0);
            jb_printf(b, "%s{\"kind\":\"torrent\",\"id\":\"%lld\",\"name\":", first ? "" : ",", mid);
            jb_str(b, nm[0] ? nm : "magnet");
            jb_printf(b, ",\"size\":%lld,\"time\":%lld}", sz, date);
            first = 0;
        }
    }

    /* 2. Saved links + recent history (deduplicated) */
    const int MAX_SEEN = 200;
    char (*seen)[256] = calloc((size_t)MAX_SEEN, 256);
    int n_seen = 0;
    static const char *const urls[] = {
        AD_API "/user/links?agent=" AD_AGENT,
        AD_API "/user/history?agent=" AD_AGENT
    };
    for (int u = 0; u < 2; u++) {
        if (!ad_http("GET", urls[u], key, NULL, NULL, 0, resp, ANSWER_MAX, &st, err, errn) || st != 200) continue;
        const char *data = json_get(resp, "data");
        const char *arr = data ? json_get(data, "links") : NULL, *item;
        if (arr && *arr == '[') while ((arr = json_next(arr, &item)) != NULL) {
            char lnk[1024] = "", nm[256] = "";
            json_str(item, "link", lnk, sizeof(lnk));
            json_str(item, "filename", nm, sizeof(nm));
            if (!lnk[0]) continue;
            long long sz = json_num(item, "size", 0);
            /* Skip failed/error entries in /user/history (size == 0) and locally deleted links */
            if (u == 1 && sz <= 0) continue;
            pthread_mutex_lock(&g_lock);
            int hid = is_hidden_locked(lnk);
            pthread_mutex_unlock(&g_lock);
            if (hid) continue;
            int dup = 0;
            for (int k = 0; k < n_seen; k++)
                if (!strncmp(seen[k], lnk, 255)) { dup = 1; break; }
            if (dup) continue;
            if (seen && n_seen < MAX_SEEN) snprintf(seen[n_seen++], 256, "%s", lnk);
            long long date = json_num(item, "date", 0);
            jb_printf(b, "%s{\"kind\":\"download\",\"id\":", first ? "" : ",");
            jb_str(b, lnk);
            jb_printf(b, ",\"name\":");
            jb_str(b, nm[0] ? nm : lnk);
            jb_printf(b, ",\"size\":%lld,\"time\":%lld}", sz, date);
            first = 0;
        }
    }
    free(seen);
    free(resp);
    memset(key, 0, sizeof(key));
    jb_printf(b, "]}");
    return 1;
}

int ad_library_download(const char *kind, const char *item_id, const char *dir, int conns, int stream_mode, char *err, size_t errn)
{
    if (!kind || !item_id || !item_id[0]) { snprintf(err, errn, "kind and id are required"); return 0; }
    char key[SETTINGS_KEY_MAX];
    if (!settings_ad_key(key, sizeof(key))) {
        snprintf(err, errn, "no AllDebrid API key saved");
        return 0;
    }
    char real[FS_PATH_MAX];
    if (!fs_resolve(dir, real, sizeof(real))) {
        memset(key, 0, sizeof(key));
        snprintf(err, errn, "the folder is outside the allowed drives");
        return 0;
    }

    if (!strcmp(kind, "download")) {
        char dl_url[LINK_MAX] = "", name[256] = "";
        long long size = 0;
        int ok = unlock_call(key, item_id, "", dl_url, sizeof(dl_url), name, sizeof(name), &size, NULL, err, errn);
        memset(key, 0, sizeof(key));
        if (!ok) return 0;
        return handoff_file(0, item_id, "", name[0] ? name : "download.bin", size, real, conns, stream_mode, 0, err, errn) > 0 ? 1 : 0;
    }

    long long mid = strtoll(item_id, NULL, 10);
    if (mid <= 0) { memset(key, 0, sizeof(key)); snprintf(err, errn, "invalid magnet id"); return 0; }
    ad_file_t *files = calloc(AD_MAX_FILES, sizeof(*files));
    int nf = 0;
    int gotf = files && fetch_magnet_files(key, mid, files, &nf, err, errn);
    memset(key, 0, sizeof(key));
    if (!gotf || nf <= 0) { free(files); return 0; }
    int added = 0;
    for (int i = 0; i < nf; i++) {
        if (handoff_file(0, files[i].link, "", files[i].name, files[i].size, real, conns, stream_mode, 0, err, errn) > 0)
            added++;
    }
    free(files);
    return added;
}

int ad_library_delete(const char *kind, const char *item_id, char *err, size_t errn)
{
    if (!kind || !item_id || !item_id[0]) { snprintf(err, errn, "kind and id are required"); return 0; }
    char key[SETTINGS_KEY_MAX];
    if (!settings_ad_key(key, sizeof(key))) {
        snprintf(err, errn, "no AllDebrid API key saved");
        return 0;
    }
    char resp[4096];
    int st = 0, ok = 0;
    if (!strcmp(kind, "torrent")) {
        char url[256];
        snprintf(url, sizeof(url), AD_API "/magnet/delete?agent=" AD_AGENT "&id=%lld", strtoll(item_id, NULL, 10));
        ok = ad_http("GET", url, key, NULL, NULL, 0, resp, sizeof(resp), &st, err, errn);
    } else {
        size_t cap = LINK_MAX * 2;
        char *enc = malloc(cap);
        char *body = malloc(cap + 64);
        if (!enc || !body) {
            free(enc); free(body); memset(key, 0, sizeof(key));
            snprintf(err, errn, "out of memory");
            return 0;
        }
        url_encode(item_id, enc, cap);
        snprintf(body, cap + 64, "agent=%s&link=%s", AD_AGENT, enc);
        ok = ad_http("POST", AD_API "/user/links/delete", key, "application/x-www-form-urlencoded",
                     body, strlen(body), resp, sizeof(resp), &st, err, errn);
        free(enc);
        free(body);
    }
    memset(key, 0, sizeof(key));
    if (!strcmp(kind, "download")) {
        /* Always persist in hidden list so /user/history (which has no per-item delete API) does not resurrect it */
        pthread_mutex_lock(&g_lock);
        add_hidden_locked(item_id);
        pthread_mutex_unlock(&g_lock);
        log_line("alldebrid: deleted library link");
        return 1;
    }
    if (!ok) return 0;
    char ecode[64] = "", emsg[160] = "";
    if (ad_err_from_json(resp, ecode, sizeof(ecode), emsg, sizeof(emsg))) {
        snprintf(err, errn, "%s", emsg[0] ? emsg : "delete failed");
        return 0;
    }
    log_line("alldebrid: deleted library magnet %s", item_id);
    return 1;
}
