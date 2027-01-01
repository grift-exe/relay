#include "after.h"
#include "arc.h"
#include "exhistory.h"
#include "extract.h"
#include "fs.h"
#include "log.h"
#include "pkg.h"
#include "platform.h"
#include "settings.h"
#include "util.h"

#include <dirent.h>
#include <fcntl.h>
#include <mbedtls/sha256.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define QUEUE 24
#define WORDS 12
#define DEEP  3
#define KEPT  16
#define APPS  64
#define TRIES (WORDS + KEPT + 12)  /* none, the listings', what the file name says, what worked before, the usual ones */

typedef struct { char path[FS_PATH_MAX], password[256]; int asked, turns; } todo_t;  /* turns: how often it was begun */
enum { A_NONE, A_UNPACKING, A_DONE, A_FAILED };

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static todo_t g_todo[QUEUE];
static todo_t g_doing;  /* what is worked on now; path "" when nothing is */
static int g_ntodo, g_started, g_stop;
static pthread_t g_thread;
static char g_word[WORDS][256];
static int g_nword;
static char g_kept[KEPT][256];  /* passwords that opened something here, the newest first */
static int g_nkept;
static char g_file[FS_PATH_MAX], g_list_file[FS_PATH_MAX], g_app_file[FS_PATH_MAX];
typedef struct { char path[FS_PATH_MAX], to[FS_PATH_MAX], id[16], sum[65]; } app_t;
static app_t g_app[APPS];       /* homebrew on its way, the oldest first */
static int g_napp;
#define TURNS 2                 /* interrupted this often, it is left alone: it may be what stops Relay PS5 */
static struct { int state; char path[FS_PATH_MAX], title[128], kind[12], code[24], error[256]; } g_now;

/* The two the built-in catalogs use, tried after what a listing said */
static const char *const k_usual[] = { "DLPSGAME.COM", "SuperPSX", "[DLPSGAME.COM]", "(DLPSGAME.COM)" };

static int ends(const char *s, const char *with)
{
    size_t a = strlen(s), b = strlen(with);
    return a > b && !strcasecmp(s + a - b, with);
}

static int is_package(const char *path) { return ends(path, ".pkg") || ends(path, ".fpkg"); }
static int is_image(const char *path) { return ends(path, ".exfat") || ends(path, ".ffpkg") || ends(path, ".ffpfs") || ends(path, ".ffpfsc"); }

static int is_archive(const char *path)
{
    static const char *const kinds[] = { ".rar", ".zip", ".7z", ".001", ".tar", ".tar.gz", ".tgz", ".tar.xz", ".txz" };
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
        if (ends(path, kinds[i])) return 1;
    const char *dot = strrchr(path, '.');
    /* The later parts: .r00, .z01, .002 */
    return dot && strlen(dot) == 4 && strchr("rRzZ0", dot[1]) && strspn(dot + 2, "0123456789") == 2;
}

static int stopping(void)
{
    pthread_mutex_lock(&g_lock);
    int s = g_stop;
    pthread_mutex_unlock(&g_lock);
    return s;
}

static void now_is(int state, const char *path, const char *kind, const char *code, const char *error)
{
    pthread_mutex_lock(&g_lock);
    g_now.state = state;
    if (path) snprintf(g_now.path, sizeof(g_now.path), "%s", path);
    if (state == A_UNPACKING) g_now.title[0] = 0;
    snprintf(g_now.kind, sizeof(g_now.kind), "%s", kind);
    snprintf(g_now.code, sizeof(g_now.code), "%s", code);
    snprintf(g_now.error, sizeof(g_now.error), "%s", error);
    pthread_mutex_unlock(&g_lock);
}

static int write_private(const char *path, jb_t *b)
{
    char tmp[FS_PATH_MAX + 8];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = b->failed ? -1 : open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    int ok = fd >= 0 && write(fd, b->buf, b->len) == (ssize_t)b->len;
    if (fd >= 0 && close(fd) != 0) ok = 0;
    if (ok && rename(tmp, path) != 0) ok = 0;
    if (b->buf) memset(b->buf, 0, b->len);
    jb_free(b);
    return ok;
}

/* What waits or is worked on, with the passwords to try: a restart carries on from it. Under the lock. */
static void save_list(void)
{
    jb_t b;
    int first = 1;
    if (!g_list_file[0]) return;
    if (!g_ntodo && !g_doing.path[0]) {
        unlink(g_list_file);
        return;
    }
    jb_init(&b);
    jb_printf(&b, "{\"todo\":[");
    for (int i = -1; i < g_ntodo; i++) {
        const todo_t *t = i < 0 ? &g_doing : &g_todo[i];
        if (!t->path[0]) continue;
        jb_printf(&b, "%s{\"asked\":%d,\"turns\":%d,\"path\":", first ? "" : ",", t->asked, t->turns);
        jb_str(&b, t->path);
        jb_printf(&b, ",\"password\":");
        jb_str(&b, t->password);
        jb_printf(&b, "}");
        first = 0;
    }
    jb_printf(&b, "],\"words\":[");
    for (int i = 0; i < g_nword; i++) {
        if (i) jb_printf(&b, ",");
        jb_str(&b, g_word[i]);
    }
    jb_printf(&b, "]}\n");
    if (!write_private(g_list_file, &b)) log_line("after: the list was not saved");
}

static void load_list(void)
{
    struct stat st;
    const char *item = NULL;
    FILE *f = stat(g_list_file, &st) == 0 && st.st_size > 0 && st.st_size < 512 * 1024 ? fopen(g_list_file, "rb") : NULL;
    char *text = f ? calloc(1, (size_t)st.st_size + 1) : NULL;
    size_t n = text ? fread(text, 1, (size_t)st.st_size, f) : 0;
    if (f) fclose(f);
    for (const char *p = n ? json_get(text, "words") : NULL; p && g_nword < WORDS && (p = json_next(p, &item)) != NULL;)
        if (json_str_at(item, g_word[g_nword], sizeof(g_word[0])) && g_word[g_nword][0]) g_nword++;
    for (const char *p = n ? json_get(text, "todo") : NULL; p && g_ntodo < QUEUE && (p = json_next(p, &item)) != NULL;) {
        todo_t *t = &g_todo[g_ntodo];
        memset(t, 0, sizeof(*t));
        if (!json_str(item, "path", t->path, sizeof(t->path)) || stat(t->path, &st) != 0) continue;
        json_str(item, "password", t->password, sizeof(t->password));
        t->asked = (int)json_num(item, "asked", 0);
        t->turns = (int)json_num(item, "turns", 0);
        if (t->turns >= TURNS) {
            now_is(A_FAILED, t->path, "", "stopped", "Unpacking was cut off twice, so Relay stopped trying by itself");
            continue;
        }
        g_ntodo++;
    }
    if (g_ntodo) log_line("after: %d left from the last run", g_ntodo);
    if (text) memset(text, 0, n);
    free(text);
    save_list();
}

static int push(const char *path, const char *password, int asked)
{
    int ok = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_ntodo; i++)
        if (!strcmp(g_todo[i].path, path)) ok = 1;
    if (!ok && g_ntodo < QUEUE && strlen(path) < FS_PATH_MAX) {
        todo_t *t = &g_todo[g_ntodo++];
        snprintf(t->path, sizeof(t->path), "%s", path);
        snprintf(t->password, sizeof(t->password), "%s", password);
        t->asked = asked;
        t->turns = 0;
        ok = 1;
        save_list();
    }
    pthread_mutex_unlock(&g_lock);
    return ok;
}

/* Under the lock. */
static int save_apps(void)
{
    jb_t b;
    if (!g_napp) return unlink(g_app_file) == 0 || access(g_app_file, F_OK) != 0;
    jb_init(&b);
    jb_printf(&b, "{\"apps\":[");
    for (int i = 0; i < g_napp; i++) {
        jb_printf(&b, "%s{\"title_id\":\"%s\",\"sha256\":\"%s\",\"path\":", i ? "," : "", g_app[i].id, g_app[i].sum);
        jb_str(&b, g_app[i].path);
        jb_printf(&b, ",\"to\":");
        jb_str(&b, g_app[i].to);
        jb_printf(&b, "}");
    }
    jb_printf(&b, "]}\n");
    return write_private(g_app_file, &b);
}

static void load_apps(void)
{
    struct stat st;
    const char *item = NULL;
    FILE *f = stat(g_app_file, &st) == 0 && st.st_size > 0 && st.st_size < 512 * 1024 ? fopen(g_app_file, "rb") : NULL;
    char *text = f ? calloc(1, (size_t)st.st_size + 1) : NULL;
    size_t n = text ? fread(text, 1, (size_t)st.st_size, f) : 0;
    if (f) fclose(f);
    for (const char *p = n ? json_get(text, "apps") : NULL; p && g_napp < APPS && (p = json_next(p, &item)) != NULL;) {
        app_t *a = &g_app[g_napp];
        g_napp += json_str(item, "path", a->path, sizeof(a->path)) && json_str(item, "to", a->to, sizeof(a->to)) &&
                  json_str(item, "title_id", a->id, sizeof(a->id)) && json_str(item, "sha256", a->sum, sizeof(a->sum));
    }
    free(text);
}

static void drop_app(int at) { memmove(&g_app[at], &g_app[at + 1], sizeof(g_app[0]) * (size_t)(--g_napp - at)); }

int after_expect(const char *path, const char *to, const char *title_id, const char *sha256)
{
    if (strlen(path) >= FS_PATH_MAX || strlen(to) >= FS_PATH_MAX || strlen(title_id) >= sizeof(g_app[0].id) || strlen(sha256) != 64) return 0;
    pthread_mutex_lock(&g_lock);
    for (int i = g_napp - 1; i >= 0; i--)
        if (!strcmp(g_app[i].path, path) || !strcmp(g_app[i].to, to)) drop_app(i);
    if (g_napp == APPS) drop_app(0);
    app_t *a = &g_app[g_napp++];
    snprintf(a->path, sizeof(a->path), "%s", path);
    snprintf(a->to, sizeof(a->to), "%s", to);
    snprintf(a->id, sizeof(a->id), "%s", title_id);
    snprintf(a->sum, sizeof(a->sum), "%s", sha256);
    int ok = save_apps();
    if (!ok) g_napp--;
    pthread_mutex_unlock(&g_lock);
    return ok;
}

int after_expected(const char *to, char *path, size_t n)
{
    int found = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_napp && !found; i++)
        if (!strcmp(g_app[i].to, to)) {
            snprintf(path, n, "%s", g_app[i].path);
            found = 1;
        }
    pthread_mutex_unlock(&g_lock);
    return found;
}

/* The app that comes in this archive. With take it is no longer waited for. */
static int app_in(const char *path, app_t *app, int take)
{
    int found = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_napp && !found; i++)
        if (!strcmp(g_app[i].path, path)) {
            if (app) *app = g_app[i];
            found = 1;
            if (take) {
                drop_app(i);
                save_apps();
            }
        }
    pthread_mutex_unlock(&g_lock);
    return found;
}

void after_finished(const char *path)
{
    if (app_in(path, NULL, 0)) push(path, "", 1);
    else if (is_archive(path) || is_package(path)) push(path, "", 0);
}

int after_unpack(const char *path, const char *password, char *err, size_t errn)
{
    char real[FS_PATH_MAX];
    struct stat st;
    if (!fs_resolve(path, real, sizeof(real)) || stat(real, &st) != 0 || !S_ISREG(st.st_mode)) {
        snprintf(err, errn, "This file is no longer on the PS5");
        return 0;
    }
    if (!is_archive(real)) {
        snprintf(err, errn, "This is not an archive");
        return 0;
    }
    if (!push(real, password, 1)) {
        snprintf(err, errn, "Too many archives are waiting");
        return 0;
    }
    return 1;
}

void after_password(const char *password)
{
    if (!password || !password[0] || strlen(password) >= sizeof(g_word[0])) return;
    pthread_mutex_lock(&g_lock);
    int at = 0;
    while (at < g_nword && strcmp(g_word[at], password)) at++;
    if (at == g_nword) {
        /* The newest first; the oldest falls out */
        if (g_nword < WORDS) g_nword++;
        else at = WORDS - 1;
    }
    memmove(g_word[1], g_word[0], sizeof(g_word[0]) * (size_t)at);
    snprintf(g_word[0], sizeof(g_word[0]), "%s", password);
    pthread_mutex_unlock(&g_lock);
}

/* A folder in dir, or dir itself, that holds a game. */
static int find_game(const char *dir, int deep, char *out, pkg_info_t *info)
{
    struct dirent *e;
    struct stat st;
    int found = 0;
    if (pkg_read_dir(dir, info)) {
        snprintf(out, FS_PATH_MAX, "%s", dir);
        return 1;
    }
    DIR *d = deep > 0 ? opendir(dir) : NULL;
    char *path = d ? malloc(FS_PATH_MAX) : NULL;
    while (path && !found && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        int k = snprintf(path, FS_PATH_MAX, "%s/%s", dir, e->d_name);
        if (k > 0 && k < FS_PATH_MAX && lstat(path, &st) == 0 && S_ISDIR(st.st_mode)) found = find_game(path, deep - 1, out, info);
    }
    free(path);
    if (d) closedir(d);
    return found;
}

static int find_image(const char *dir, int deep, char *out)
{
    struct dirent *e;
    struct stat st;
    int found = 0;
    DIR *d = deep > 0 ? opendir(dir) : NULL;
    char *path = d ? malloc(FS_PATH_MAX) : NULL;
    while (path && !found && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        int k = snprintf(path, FS_PATH_MAX, "%s/%s", dir, e->d_name);
        if (k <= 0 || k >= FS_PATH_MAX || lstat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) found = find_image(path, deep - 1, out);
        else if (S_ISREG(st.st_mode) && is_image(path)) {
            snprintf(out, FS_PATH_MAX, "%s", path);
            found = 1;
        }
    }
    free(path);
    if (d) closedir(d);
    return found;
}

/* The sites' small notes go along into the game's folder, so no folder stays behind for them alone. */
static void bring_notes(const char *from, const char *to)
{
    static const char *const ends[] = { ".txt", ".nfo", ".url", ".html", ".htm" };
    struct dirent *e;
    struct stat st;
    DIR *d = opendir(from);
    char *a = d ? malloc(FS_PATH_MAX * 2) : NULL, *b = d ? malloc(FS_PATH_MAX * 2) : NULL;
    while (a && b && (e = readdir(d)) != NULL) {
        const char *dot = strrchr(e->d_name, '.');
        int note = 0;
        for (size_t i = 0; dot && i < sizeof(ends) / sizeof(ends[0]); i++) note |= !strcasecmp(dot, ends[i]);
        snprintf(a, FS_PATH_MAX * 2, "%s/%s", from, e->d_name);
        snprintf(b, FS_PATH_MAX * 2, "%s/%s", to, e->d_name);
        if (note && lstat(a, &st) == 0 && S_ISREG(st.st_mode) && st.st_size < 256 * 1024 && lstat(b, &st) != 0 && rename(a, b) != 0) break;
    }
    free(a);
    free(b);
    if (d) closedir(d);
}

/* Moves what was found up beside the other games, and drops the folders that leaves empty. The user's own files
 * are never replaced: when the name is taken, everything stays where it is. */
static int bring_up(const char *found, const char *out, const char *dir, const char *name, char *err, size_t errn)
{
    char *to = malloc(FS_PATH_MAX * 2), *up = malloc(FS_PATH_MAX);
    struct stat st;
    int ok = 0;
    if (to && up) {
        snprintf(to, FS_PATH_MAX * 2, "%s/%s", dir, name);
        if (!strcmp(to, found)) ok = 1;
        else if (lstat(to, &st) == 0) snprintf(err, errn, "%s is already in %s, so the new copy stayed in its own folder: %s", name, dir, strrchr(out, '/') + 1);
        else if (rename(found, to) != 0) snprintf(err, errn, "It is unpacked, but could not be moved to %s", dir);
        else {
            ok = 1;
            fs_tell_changed(found, to);
            snprintf(up, FS_PATH_MAX, "%s", found);
            size_t top = strlen(out);
            for (char *cut = strrchr(up, '/'); cut && (size_t)(cut - up) >= top; cut = strrchr(up, '/')) {
                *cut = 0;
                if (stat(to, &st) == 0 && S_ISDIR(st.st_mode)) bring_notes(up, to);
                if (rmdir(up) != 0) break;
            }
        }
    }
    free(to);
    free(up);
    return ok;
}

static int rank(const pkg_info_t *i) { return !strcmp(i->kind, "game") ? 0 : !strcmp(i->kind, "update") ? 1 : 2; }

/* The game first, then its update, then its DLC. */
static int install_all(char (*pkg)[FS_PATH_MAX], int n, char *err, size_t errn)
{
    int ok = 0;
    for (int r = 0; r < 3; r++)
        for (int i = 0; i < n; i++) {
            pkg_info_t info;
            char why[160] = "";
            memset(&info, 0, sizeof(info));
            if (!pkg_read(pkg[i], &info, why, sizeof(why))) {
                if (r == 0) snprintf(err, errn, "%s", why);
                continue;
            }
            if (rank(&info) != r) continue;
            if (pkg_install(pkg[i], settings_pkg_auto_delete(), why, sizeof(why))) ok++;
            else snprintf(err, errn, "%s", why);
        }
    return ok;
}

/* What came out of an archive */
static void sort_out(const char *path, const char *out, const char *dir, char (*pkg)[FS_PATH_MAX], int npkg)
{
    char err[256] = "", *found = malloc(FS_PATH_MAX);
    pkg_info_t info;
    memset(&info, 0, sizeof(info));
    if (npkg > 0) {
        if (!settings_pkg_auto_install()) now_is(A_DONE, path, "files", "", "");
        else if (install_all(pkg, npkg, err, sizeof(err)) == npkg) now_is(A_DONE, path, "packages", "", "");
        else now_is(A_FAILED, path, "packages", "install", err[0] ? err : "A package could not be installed");
    } else if (found && strcmp(out, dir) && find_game(out, DEEP, found, &info)) {
        int ok = bring_up(found, out, dir, info.title_id, err, sizeof(err));
        pthread_mutex_lock(&g_lock);
        snprintf(g_now.title, sizeof(g_now.title), "%s", info.name);
        pthread_mutex_unlock(&g_lock);
        now_is(ok ? A_DONE : A_FAILED, path, "game", ok ? "" : "place", err);
    } else if (found && strcmp(out, dir) && find_image(out, DEEP, found)) {
        char name[256];
        snprintf(name, sizeof(name), "%.255s", strrchr(found, '/') + 1);
        int ok = bring_up(found, out, dir, name, err, sizeof(err));
        now_is(ok ? A_DONE : A_FAILED, path, "image", ok ? "" : "place", err);
    } else {
        now_is(A_DONE, path, "files", "", "");
    }
    free(found);
}

/* 1 when the file has this SHA-256, 0 when not, -1 when it was not read to its end. */
static int sum_is(const char *path, const char *sum)
{
    mbedtls_sha256_context c;
    unsigned char out[32], *buf = malloc(1 << 20);
    char hex[65];
    FILE *f = buf ? fopen(path, "rb") : NULL;
    size_t n = 0;
    int ok = f != NULL;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    while (ok && !stopping() && (n = fread(buf, 1, 1 << 20, f)) > 0) mbedtls_sha256_update(&c, buf, n);
    ok = ok && !ferror(f) && !stopping();
    mbedtls_sha256_finish(&c, out);
    mbedtls_sha256_free(&c);
    if (f) fclose(f);
    free(buf);
    for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", out[i]);
    return !ok ? -1 : !strcasecmp(hex, sum);
}

/* Moves every file of `from` into `to`, over the one that is there. What only `to` has stays: an app may keep its
 * own files beside its program. sce_sys goes last, as it says which version this is. */
static int put_over(const char *from, const char *to, int deep)
{
    char *a = malloc(FS_PATH_MAX * 2), *b = malloc(FS_PATH_MAX * 2);
    struct stat st, old;
    struct dirent *e;
    int ok = a && b && deep > 0;
    for (int last = 0; last < 2 && ok; last++) {
        DIR *d = opendir(from);
        if (!d) ok = 0;
        while (ok && (e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || (strcmp(e->d_name, "sce_sys") == 0) != last) continue;
            int n = snprintf(a, FS_PATH_MAX * 2, "%s/%s", from, e->d_name), m = snprintf(b, FS_PATH_MAX * 2, "%s/%s", to, e->d_name);
            if (n >= FS_PATH_MAX || m >= FS_PATH_MAX || lstat(a, &st) != 0) ok = 0;
            else if (S_ISDIR(st.st_mode)) ok = (mkdir(b, 0777) == 0 || (lstat(b, &old) == 0 && S_ISDIR(old.st_mode))) && put_over(a, b, deep - 1);
            else if (S_ISREG(st.st_mode)) ok = rename(a, b) == 0;
        }
        if (d) closedir(d);
    }
    free(a);
    free(b);
    return ok;
}

/* The unpacked app goes to its folder, new or over the older copy of itself. Nothing of it stays anywhere else. */
static void place_app(const char *path, const app_t *app, const char *out, const char *dir)
{
    char err[256] = "", *found = malloc(FS_PATH_MAX);
    size_t top = strlen(dir);
    pkg_info_t info, old;
    struct stat st;
    int ok = 0, own = !strncmp(out, dir, top) && out[top] == '/' && out[top + 1];
    memset(&info, 0, sizeof(info));
    memset(&old, 0, sizeof(old));
    if (!found || !own || !find_game(out, DEEP, found, &info) || strcmp(info.title_id, app->id)) {
        snprintf(err, sizeof(err), "The archive holds something else than this app");
    } else if (lstat(app->to, &st) != 0) {
        ok = bring_up(found, out, dir, strrchr(app->to, '/') + 1, err, sizeof(err));
    } else if (!S_ISDIR(st.st_mode) || !pkg_read_dir(app->to, &old) || strcmp(old.title_id, app->id)) {
        snprintf(err, sizeof(err), "Something else is already in %s", app->to);
    } else if (!put_over(found, app->to, 32)) {
        snprintf(err, sizeof(err), "Some of its files could not be replaced. Install it again");
    } else {
        ok = 1;
    }
    if (own) fs_remove_tree(out);
    free(found);
    pthread_mutex_lock(&g_lock);
    snprintf(g_now.title, sizeof(g_now.title), "%s", info.name);
    pthread_mutex_unlock(&g_lock);
    log_line("after: app %s %s%s%s", app->id, ok ? "is in place" : "was not placed", ok ? "" : ": ", err);
    now_is(ok ? A_DONE : A_FAILED, path, "app", ok ? "" : "place", err);
}

/* Runs one extraction. 1 done, 0 failed, -1 when the password was wrong. */
static int extract_with(const char *path, const char *dir, const char *pw, int tidy, char *code, size_t coden, char *err, size_t errn)
{
    while (fs_job_running() && !stopping()) sleep_ms(300);
    if (stopping()) return 0;
    if (!extract_start_managed(path, dir, pw, 1, tidy, 0, err, errn)) {
        snprintf(code, coden, "start");
        return 0;
    }
    while (fs_job_running()) sleep_ms(300);
    fs_job_failure(code, coden, err, errn);
    if (!code[0] && !fs_job_cancelled()) return 1;
    if (!code[0]) {
        snprintf(code, coden, "stopped");
        snprintf(err, errn, "Unpacking was stopped");
    }
    return !strcmp(code, "wrong_password") || !strcmp(code, "need_password") ? -1 : 0;
}

/* "(SITE.COM)-Game.rar": sites often use the tag before the name as the password, with its brackets or without.
 * Returns how many it wrote. */
static int name_tag(const char *path, char with[256], char without[256])
{
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    char close = *name == '(' ? ')' : *name == '[' ? ']' : 0;
    const char *end = close ? strchr(name, close) : NULL;
    if (!end || end - name < 3 || end - name > 200) return 0;
    snprintf(with, 256, "%.*s", (int)(end - name) + 1, name);
    snprintf(without, 256, "%.*s", (int)(end - name) - 1, name + 1);
    return 2;
}

/* "PPSA00001-Game.rar": the game's ID is another common one, whole or only its digits. */
static int name_id(const char *path, char whole[256], char digits[256])
{
    const char *name = strrchr(path, '/');
    for (name = name ? name + 1 : path; *name; name++)
        if ((!strncasecmp(name, "PPSA", 4) || !strncasecmp(name, "CUSA", 4)) && strspn(name + 4, "0123456789") == 5) {
            snprintf(whole, 256, "%.4s%.5s", name[0] == 'P' || name[0] == 'p' ? "PPSA" : "CUSA", name + 4);
            snprintf(digits, 256, "%.5s", name + 4);
            return 2;
        }
    return 0;
}

static void keep(const char *password);

static void unpack(const todo_t *t)
{
    char (*word)[256] = calloc(TRIES, sizeof(*word)), (*pkg)[FS_PATH_MAX] = calloc(EXHIST_PKGS, sizeof(*pkg));
    char *dir = calloc(1, FS_PATH_MAX), *out = calloc(1, FS_PATH_MAX), code[24] = "", err[256] = "";
    int n = 0, done = 0, locked = 0, npkg = 0, ok = 0;
    app_t *app = calloc(1, sizeof(*app));
    if (!word || !pkg || !dir || !out || !app) goto end;
    int ours = app_in(t->path, app, 0);
    if (ours) {
        now_is(A_UNPACKING, t->path, "", "", "");
        if (platform_title_running(app->id) > 0) {
            now_is(A_FAILED, t->path, "app", "open", "Close this app on the PS5, then press Try again");
            goto end;
        }
        int same = sum_is(t->path, app->sum);
        if (same < 0) {
            if (!stopping()) now_is(A_FAILED, t->path, "app", "damaged", "The download could not be read");
            goto end;
        }
        if (!same) {
            unlink(t->path);
            app_in(t->path, NULL, 1);
            log_line("after: app %s is not the file its catalog lists, deleted", app->id);
            now_is(A_FAILED, t->path, "app", "sum", "This is not the file the catalog lists, so Relay deleted it. Its author may have just replaced it: try again later");
            goto end;
        }
    }
    if (t->password[0]) snprintf(word[n++], sizeof(*word), "%s", t->password);
    else {
        n++;  /* none first */
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < g_nword; i++) snprintf(word[n++], sizeof(*word), "%s", g_word[i]);
        pthread_mutex_unlock(&g_lock);
        n += name_tag(t->path, word[n], word[n + 1]);
        for (int i = 0; i < g_nkept; i++) snprintf(word[n++], sizeof(*word), "%s", g_kept[i]);
        for (size_t i = 0; i < sizeof(k_usual) / sizeof(k_usual[0]); i++) snprintf(word[n++], sizeof(*word), "%s", k_usual[i]);
        n += name_id(t->path, word[n], word[n + 1]);
    }
    snprintf(dir, FS_PATH_MAX, "%s", t->path);
    *strrchr(dir, '/') = 0;
    for (int i = 0; i < n && !done && !stopping(); i++) {
        int why = ARC_OK, again = 0;
        for (int k = 0; k < i; k++) again |= !strcmp(word[k], word[i]);
        if (again) continue;
        arc_t *a = arc_open(t->path, word[i], &why, err, sizeof(err));
        if (!a) {
            if (why == ARC_NEED_PASSWORD || why == ARC_WRONG_PASSWORD) {
                locked = 1;
                continue;
            }
            /* The other parts are still on their way: the last one to finish starts it */
            if (why == ARC_MISSING && !t->asked) goto end;
            now_is(A_FAILED, t->path, "", why == ARC_MISSING ? "missing" : "damaged", err[0] ? err : "The archive could not be read");
            goto end;
        }
        const arc_parts_t *p = arc_parts(a);
        int busy = 0;
        for (int k = 0; k < p->n; k++) busy |= fs_path_busy(p->path[k]);
        arc_close(a);
        if (busy && !t->asked) goto end;
        now_is(A_UNPACKING, t->path, "", "", "");
        done = extract_with(t->path, dir, word[i], ours || settings_arc_auto_delete(), code, sizeof(code), err, sizeof(err));
        locked = done < 0;
        if (done > 0) keep(word[i]);
        if (done < 0) done = 0;
        else if (!done) break;
    }
    if (!done) {
        if (locked) now_is(A_FAILED, t->path, "", "password", t->password[0] ? "That password did not work" : "This archive needs a password");
        else if (!stopping()) now_is(A_FAILED, t->path, "", code, err);
        goto end;
    }
    exhist_last_pkgs(t->path, &ok, out, FS_PATH_MAX, pkg, EXHIST_PKGS, &npkg, err, sizeof(err));
    if (ours) {
        app_in(t->path, NULL, 1);
        place_app(t->path, app, out, dir);
    } else {
        sort_out(t->path, out, dir, pkg, npkg);
    }
end:
    free(app);
    if (word) memset(word, 0, sizeof(*word) * TRIES);
    free(word);
    free(pkg);
    free(dir);
    free(out);
}

/* The passwords that worked stay on this PS5, for the next archive from the same place. */
static void keep(const char *password)
{
    jb_t b;
    if (!password[0] || strlen(password) >= sizeof(g_kept[0])) return;
    for (size_t i = 0; i < sizeof(k_usual) / sizeof(k_usual[0]); i++)
        if (!strcmp(k_usual[i], password)) return;
    int at = 0;
    while (at < g_nkept && strcmp(g_kept[at], password)) at++;
    if (at == 0 && g_nkept > 0) return;
    if (at == g_nkept) {
        if (g_nkept < KEPT) g_nkept++;
        else at = KEPT - 1;
    }
    memmove(g_kept[1], g_kept[0], sizeof(g_kept[0]) * (size_t)at);
    snprintf(g_kept[0], sizeof(g_kept[0]), "%s", password);
    if (!g_file[0]) return;
    jb_init(&b);
    jb_printf(&b, "{\"passwords\":[");
    for (int i = 0; i < g_nkept; i++) {
        if (i) jb_printf(&b, ",");
        jb_str(&b, g_kept[i]);
    }
    jb_printf(&b, "]}\n");
    if (!write_private(g_file, &b)) log_line("after: passwords not saved");
}

static void load_kept(void)
{
    static char text[KEPT * 1600];
    const char *item = NULL;
    FILE *f = fopen(g_file, "rb");
    if (!f) return;
    size_t n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = 0;
    const char *p = json_get(text, "passwords");
    while (p && g_nkept < KEPT && (p = json_next(p, &item)) != NULL)
        if (json_str_at(item, g_kept[g_nkept], sizeof(g_kept[0])) && g_kept[g_nkept][0]) g_nkept++;
    memset(text, 0, sizeof(text));
}

static void finished_one(void)
{
    pthread_mutex_lock(&g_lock);
    memset(&g_doing, 0, sizeof(g_doing));
    save_list();
    pthread_mutex_unlock(&g_lock);
}

static void *worker(void *arg)
{
    todo_t *t = malloc(sizeof(*t));
    (void)arg;
    while (t && !stopping()) {
        struct stat st;
        pthread_mutex_lock(&g_lock);
        int have = g_ntodo > 0;
        if (have) {
            *t = g_todo[0];
            memmove(g_todo, g_todo + 1, sizeof(g_todo[0]) * (size_t)--g_ntodo);
            t->turns++;
            g_doing = *t;
            save_list();
        }
        pthread_mutex_unlock(&g_lock);
        if (!have) {
            sleep_ms(300);
            continue;
        }
        /* A part whose archive was unpacked meanwhile is gone */
        if (stat(t->path, &st) != 0) {
            finished_one();
            continue;
        }
        if (is_package(t->path)) {
            char err[256] = "";
            if (settings_pkg_auto_install() && !pkg_install(t->path, settings_pkg_auto_delete(), err, sizeof(err)))
                now_is(A_FAILED, t->path, "packages", "install", err);
        } else if (t->asked || settings_arc_auto_extract()) {
            log_line("after: unpacking what finished");
            unpack(t);
        }
        memset(t->password, 0, sizeof(t->password));
        if (!stopping()) finished_one();
    }
    free(t);
    return NULL;
}

int after_init(const char *state_dir)
{
    snprintf(g_file, sizeof(g_file), "%s/passwords.json", state_dir);
    snprintf(g_list_file, sizeof(g_list_file), "%s/unpack.json", state_dir);
    snprintf(g_app_file, sizeof(g_app_file), "%s/apps.json", state_dir);
    load_apps();
    load_kept();
    load_list();
    g_started = thread_start(&g_thread, worker, NULL, "after");
    return g_started;
}

void after_stop(void)
{
    pthread_mutex_lock(&g_lock);
    g_stop = 1;
    pthread_mutex_unlock(&g_lock);
    if (g_started) {
        fs_job_cancel();
        pthread_join(g_thread, NULL);
    }
    g_started = 0;
}

void after_clear(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_now.state != A_UNPACKING) g_now.state = A_NONE;
    pthread_mutex_unlock(&g_lock);
}

int after_active(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_ntodo > 0 || g_now.state == A_UNPACKING;
    pthread_mutex_unlock(&g_lock);
    return on;
}

void after_json(jb_t *b)
{
    static const char *const names[] = { "", "unpacking", "done", "failed" };
    pthread_mutex_lock(&g_lock);
    if (g_now.state == A_NONE) {
        jb_printf(b, "\"after\":null");
    } else {
        const char *slash = strrchr(g_now.path, '/');
        jb_printf(b, "\"after\":{\"state\":\"%s\",\"name\":", names[g_now.state]);
        jb_str(b, slash ? slash + 1 : g_now.path);
        jb_printf(b, ",\"title\":");
        jb_str(b, g_now.title);
        jb_printf(b, ",\"path\":");
        jb_str(b, g_now.path);
        jb_printf(b, ",\"kind\":\"%s\",\"code\":", g_now.kind);
        jb_str(b, g_now.code);
        jb_printf(b, ",\"error\":");
        jb_str(b, g_now.error);
        jb_printf(b, "}");
    }
    pthread_mutex_unlock(&g_lock);
}
