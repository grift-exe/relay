#include "realdebrid.h"
#include "torbox.h"
#include "dl.h"
#include "fs.h"
#include "http.h"
#include "log.h"
#include "settings.h"
#include "stream.h"
#include "ui_text.h"
#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

/* Real-Debrid integration: OAuth2 device code auth (with automatic token refresh),
 * private API token support, instant hoster unrestrict (1x streaming for PKG/FPKG),
 * magnet & raw .torrent upload, file selection, and library browsing.
 * Only api.real-debrid.com and the file links it returns are contacted. */

#define RD_API        "https://api.real-debrid.com/rest/1.0"
#define RD_OAUTH      "https://api.real-debrid.com/oauth/v2"
#define RD_PUBLIC_CID "X245A4XAIBGVM"
#define RD_SENTINEL   "https://api.real-debrid.com/rest/1.0/relay_unrestrict?link="
#define RD_CONNS      8
#define MAX_JOBS      16
#define LINK_MAX      4096
#define POLL_MS       4000
#define RETRY_MS      10000
#define MAX_TRIES     3
#define ANSWER_MAX    (256 * 1024)
#define SMALL_MAX     (32 * 1024)
#define MAX_LINKS     100

enum { J_ADDING, J_WAITING, J_CHOOSE, J_FAILED };
static const char *const k_state[] = { "adding", "waiting", "choose", "failed" };

typedef struct {
    int used, id, state, tries, conns;
    int stream_mode;             /* -1 = follow setting, 0 = disk download, 1 = direct stream */
    int managed;                 /* 1 when orchestrated by Easy Setup */
    int web;                     /* 1 = hoster link (unrestrict), 0 = magnet / .torrent */
    int no_switch;               /* 1 when switched from TorBox (prevents loops) */
    int need_password;           /* 1 when Real-Debrid asked for a password */
    int finalizing;              /* 1 while compressing/uploading on Real-Debrid */
    int notified_proc;
    char rd_id[64], rd_state[32];
    char name[256], dir[FS_PATH_MAX], link[LINK_MAX], orig_link[LINK_MAX], password[256], error[192];
    double progress;             /* 0 to 1 */
    long long size, speed, next;
    int seeds;
    rd_file_t file[RD_MAX_FILES];
    int nfile;
} rd_job_t;

typedef struct {
    char id[64], name[256], status[32];
    double progress;
    long long size, speed;
    int seeds;
    rd_file_t file[RD_MAX_FILES];
    int nfile;
    char links[MAX_LINKS][512];
    int nlinks;
} rd_torrent_t;

enum { A_IDLE, A_WAITING, A_DONE, A_FAILED };
static const char *const k_auth_state[] = { "idle", "waiting", "done", "failed" };

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static rd_job_t g_job[MAX_JOBS];
static struct {
    int state, interval;
    char device_code[128], code[32], url[384], friendly[128], error[192];
    long long next, until, ended;
} g_auth;
static int g_next_id = 1;
static char g_file[FS_PATH_MAX + 24];
static volatile int g_running;
static pthread_t g_thread;
static int g_insecure;
static char g_last_orig_host[64], g_last_dl_host[128];
static int g_last_chunks, g_last_is_cloud, g_last_route_ok;
static char g_rd_cdn[48], g_rd_port[24];

typedef struct {
    int id, dl_id, used_stream;
} rd_handoff_t;
#define MAX_HANDOFF 32
static rd_handoff_t g_handoff[MAX_HANDOFF];
static int g_handoff_pos;

static void record_handoff(int job_id, int dl_id, int used_stream)
{
    if (job_id <= 0) return;
    pthread_mutex_lock(&g_lock);
    rd_handoff_t *h = &g_handoff[g_handoff_pos++ % MAX_HANDOFF];
    h->id = job_id;
    h->dl_id = dl_id;
    h->used_stream = used_stream;
    pthread_mutex_unlock(&g_lock);
}

/* ---------- small helpers ---------- */

static int has_ci(const char *hay, const char *needle)
{
    size_t n = needle ? strlen(needle) : 0;
    if (!hay || !n) return 0;
    for (; *hay; hay++)
        if (!strncasecmp(hay, needle, n)) return 1;
    return 0;
}

static int hexval(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static void url_encode(const char *in, char *out, size_t n)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (size_t i = 0; in && in[i] && o + 1 < n; i++) {
        unsigned char c = (unsigned char)in[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out[o++] = (char)c;
        } else if (o + 3 < n) {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        } else {
            break;
        }
    }
    out[o] = 0;
}

static void url_decode(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (size_t i = 0; in && in[i] && o + 1 < n; i++) {
        if (in[i] == '+') {
            out[o++] = ' ';
        } else if (in[i] == '%' && hexval(in[i + 1]) >= 0 && hexval(in[i + 2]) >= 0) {
            out[o++] = (char)(hexval(in[i + 1]) * 16 + hexval(in[i + 2]));
            i += 2;
        } else {
            out[o++] = in[i];
        }
    }
    out[o] = 0;
}

static void host_of(const char *url, char *out, size_t n)
{
    const char *s = strstr(url, "://");
    s = s ? s + 3 : url;
    snprintf(out, n, "%.*s", (int)strcspn(s, "/?#"), s);
}

static int magnet_ok(const char *m)
{
    size_t len = m ? strlen(m) : 0;
    if (len < 20 || len >= LINK_MAX || strncasecmp(m, "magnet:?", 8)) return 0;
    for (size_t i = 0; i < len; i++)
        if ((unsigned char)m[i] <= ' ' || m[i] == 127) return 0;
    for (const char *p = m + 7; (p = strchr(p, 'x')) != NULL; p++)
        if ((p[-1] == '?' || p[-1] == '&') && (!strncasecmp(p, "xt=urn:btih:", 12) || !strncasecmp(p, "xt=urn:btmh:", 12))) return 1;
    return 0;
}

static int magnet_name(const char *m, char *out, size_t n)
{
    const char *p = strchr(m, '?');
    size_t o = 0;
    out[0] = 0;
    while (p && strncmp(p + 1, "dn=", 3)) p = strchr(p + 1, '&');
    if (!p || n == 0) return 0;
    for (p += 4; *p && *p != '&' && o + 1 < n; p++) {
        char c = *p;
        if (c == '+') c = ' ';
        else if (c == '%' && hexval(p[1]) >= 0 && hexval(p[2]) >= 0) {
            c = (char)(hexval(p[1]) * 16 + hexval(p[2]));
            p += 2;
        }
        if ((unsigned char)c >= ' ') out[o++] = c;
    }
    out[o] = 0;
    return o > 0;
}

static int web_link_ok(const char *link)
{
    size_t len = link ? strlen(link) : 0;
    if (len < 10 || len >= LINK_MAX || (strncasecmp(link, "https://", 8) && strncasecmp(link, "http://", 7))) return 0;
    for (size_t i = 0; i < len; i++)
        if ((unsigned char)link[i] <= ' ' || link[i] == 127) return 0;
    return 1;
}

static int token_ok(const char *tok)
{
    size_t len = tok ? strlen(tok) : 0;
    if (len < 12 || len >= SETTINGS_RD_TOKEN_MAX) return 0;
    for (size_t i = 0; i < len; i++)
        if ((unsigned char)tok[i] <= ' ' || tok[i] == 127) return 0;
    return 1;
}

static const char *object_of(const char *json)
{
    return json ? strchr(json, '{') : NULL;
}

static double number_of(const char *obj, const char *key)
{
    const char *p = json_get(obj, key);
    return p ? strtod(p, NULL) : 0;
}

static void rd_parse_error(const char *json, int status, char *err, size_t errn, int *err_code)
{
    char msg[160] = "";
    const char *obj = object_of(json);
    if (err_code) *err_code = 0;
    if (obj) {
        if (err_code) *err_code = (int)json_num(obj, "error_code", 0);
        json_str(obj, "error", msg, sizeof(msg));
    }
    if (msg[0]) snprintf(err, errn, "Real-Debrid: %s", msg);
    else snprintf(err, errn, "Real-Debrid answered HTTP %d", status);
}

static void log_rd_path(const char *method, const char *url)
{
    const char *p = strstr(url, "real-debrid.com");
    p = p ? p + strlen("real-debrid.com") : url;
    log_line("realdebrid: %s %.*s", method, (int)strcspn(p, "?"), p);
}

/* ---------- HTTP / OAuth refresh ---------- */

static int raw_call(const char *method, const char *full_url, const char *token, const char *ctype,
                    const char *body, size_t body_len, char *out, size_t n, int *status, char *err, size_t errn)
{
    char auth[SETTINGS_RD_TOKEN_MAX + 16] = "";
    if (token && token[0]) snprintf(auth, sizeof(auth), "Bearer %s", token);
    int insecure = __atomic_load_n(&g_insecure, __ATOMIC_RELAXED);
    int ok = http_call(method, full_url, insecure, auth, ctype, body, body_len, out, n, status, err, errn);
    if (!ok && !insecure && strstr(err, "certificate")) {
        log_line("realdebrid: API certificate not trusted (%s); continuing without verifying", err);
        __atomic_store_n(&g_insecure, 1, __ATOMIC_RELAXED);
        ok = http_call(method, full_url, 1, auth, ctype, body, body_len, out, n, status, err, errn);
    }
    if (!ok) {
        log_rd_path(method, full_url);
        log_line("realdebrid: request failed: %s", err);
    }
    memset(auth, 0, sizeof(auth));
    return ok;
}

static int rd_refresh_token_if_needed(char *token_out, size_t tn, int force, char *err, size_t errn)
{
    if (!settings_rd_token(token_out, tn)) {
        snprintf(err, errn, "Real-Debrid is not connected");
        return 0;
    }
    char *refresh = malloc(SETTINGS_RD_TOKEN_MAX);
    char cid[128] = "", csec[128] = "";
    long long expires_at = 0;
    int has_oauth = refresh && settings_rd_oauth(refresh, SETTINGS_RD_TOKEN_MAX, cid, sizeof(cid), csec, sizeof(csec), &expires_at);
    long long now_s = (long long)time(NULL);
    int need = has_oauth && (force || (expires_at > 0 && now_s + 120 >= expires_at));
    if (!need) {
        free(refresh);
        memset(csec, 0, sizeof(csec));
        return 1;
    }
    char *enc_cid = malloc(300), *enc_csec = malloc(300), *enc_ref = malloc(SETTINGS_RD_TOKEN_MAX * 3);
    char *form = malloc(SETTINGS_RD_TOKEN_MAX * 3 + 800), *ans = malloc(SMALL_MAX);
    if (!enc_cid || !enc_csec || !enc_ref || !form || !ans) {
        free(refresh); free(enc_cid); free(enc_csec); free(enc_ref); free(form); free(ans);
        memset(csec, 0, sizeof(csec));
        snprintf(err, errn, "out of memory");
        return 0;
    }
    url_encode(cid, enc_cid, 300);
    url_encode(csec, enc_csec, 300);
    url_encode(refresh, enc_ref, SETTINGS_RD_TOKEN_MAX * 3);
    int flen = snprintf(form, SETTINGS_RD_TOKEN_MAX * 3 + 800,
                        "client_id=%s&client_secret=%s&code=%s&grant_type=http://oauth.net/grant_type/device/1.0",
                        enc_cid, enc_csec, enc_ref);
    int status = 0;
    int ok = raw_call("POST", RD_OAUTH "/token", NULL, "application/x-www-form-urlencoded", form, (size_t)flen,
                      ans, SMALL_MAX, &status, err, errn);
    char *new_tok = malloc(SETTINGS_RD_TOKEN_MAX), *new_ref = malloc(SETTINGS_RD_TOKEN_MAX);
    int refreshed = 0;
    if (ok && status >= 200 && status < 300 && new_tok && new_ref) {
        new_tok[0] = 0;
        new_ref[0] = 0;
        const char *obj = object_of(ans);
        if (obj) {
            json_str(obj, "access_token", new_tok, SETTINGS_RD_TOKEN_MAX);
            json_str(obj, "refresh_token", new_ref, SETTINGS_RD_TOKEN_MAX);
            long long exp_in = json_num(obj, "expires_in", 0);
            if (token_ok(new_tok)) {
                settings_set_rd_oauth(new_tok, new_ref[0] ? new_ref : refresh, cid, csec,
                                      exp_in > 0 ? (long long)time(NULL) + exp_in : 0);
                snprintf(token_out, tn, "%s", new_tok);
                refreshed = 1;
                log_line("realdebrid: OAuth token refreshed");
            }
        }
    }
    if (!refreshed && ok) rd_parse_error(ans, status, err, errn, NULL);
    memset(refresh, 0, SETTINGS_RD_TOKEN_MAX);
    memset(csec, 0, sizeof(csec));
    memset(form, 0, SETTINGS_RD_TOKEN_MAX * 3 + 800);
    memset(ans, 0, SMALL_MAX);
    if (new_tok) memset(new_tok, 0, SETTINGS_RD_TOKEN_MAX);
    if (new_ref) memset(new_ref, 0, SETTINGS_RD_TOKEN_MAX);
    free(refresh); free(enc_cid); free(enc_csec); free(enc_ref); free(form); free(ans); free(new_tok); free(new_ref);
    return refreshed;
}

static int rd_call(const char *method, const char *path, const char *explicit_token, const char *ctype,
                   const char *body, size_t body_len, char *out, size_t n, int *status, char *err, size_t errn)
{
    char full_url[HTTP_URL_MAX];
    snprintf(full_url, sizeof(full_url), "%s%s", RD_API, path);
    if (explicit_token && explicit_token[0])
        return raw_call(method, full_url, explicit_token, ctype, body, body_len, out, n, status, err, errn);

    char *tok = malloc(SETTINGS_RD_TOKEN_MAX);
    if (!tok) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    if (!rd_refresh_token_if_needed(tok, SETTINGS_RD_TOKEN_MAX, 0, err, errn)) {
        free(tok);
        return 0;
    }
    int ok = raw_call(method, full_url, tok, ctype, body, body_len, out, n, status, err, errn);
    if (ok && *status == 401) {
        char rerr[192] = "";
        if (rd_refresh_token_if_needed(tok, SETTINGS_RD_TOKEN_MAX, 1, rerr, sizeof(rerr)))
            ok = raw_call(method, full_url, tok, ctype, body, body_len, out, n, status, err, errn);
    }
    memset(tok, 0, SETTINGS_RD_TOKEN_MAX);
    free(tok);
    return ok;
}

/* ---------- parsing Real-Debrid responses ---------- */

static int rd_parse_torrent(const char *obj, rd_torrent_t *t)
{
    const char *p, *item;
    memset(t, 0, sizeof(*t));
    if (!obj || *obj != '{') return 0;
    json_str(obj, "id", t->id, sizeof(t->id));
    json_str(obj, "filename", t->name, sizeof(t->name));
    json_str(obj, "status", t->status, sizeof(t->status));
    t->size = json_num(obj, "bytes", 0);
    t->speed = json_num(obj, "speed", 0);
    t->seeds = (int)json_num(obj, "seeders", 0);
    t->progress = number_of(obj, "progress") / 100.0;
    if (t->progress < 0) t->progress = 0;
    if (t->progress > 1) t->progress = 1;

    p = json_get(obj, "files");
    if (p && *p != '[') p = NULL;
    while (p && t->nfile < RD_MAX_FILES && (p = json_next(p, &item)) != NULL) {
        char path[512] = "";
        if (*item != '{') continue;
        rd_file_t *f = &t->file[t->nfile];
        f->id = (int)json_num(item, "id", -1);
        f->size = json_num(item, "bytes", 0);
        json_str(item, "path", path, sizeof(path));
        const char *slash = strrchr(path, '/');
        snprintf(f->name, sizeof(f->name), "%s", slash ? slash + 1 : path);
        if (f->id >= 0 && f->name[0]) t->nfile++;
    }

    p = json_get(obj, "links");
    if (p && *p != '[') p = NULL;
    while (p && t->nlinks < MAX_LINKS && (p = json_next(p, &item)) != NULL) {
        char lnk[512] = "";
        if (json_str_at(item, lnk, sizeof(lnk)) && lnk[0])
            snprintf(t->links[t->nlinks++], sizeof(t->links[0]), "%s", lnk);
    }
    return t->id[0] != 0;
}

static int rd_unrestrict(const char *orig_link, const char *password, char *dl_url, size_t dln,
                         char *name, size_t namen, long long *size, int *err_code, char *err, size_t errn)
{
    size_t enc_sz = LINK_MAX * 3;
    char *enc_link = malloc(enc_sz), *enc_pw = malloc(1024), *form = malloc(enc_sz + 1200), *ans = malloc(SMALL_MAX);
    if (!enc_link || !enc_pw || !form || !ans) {
        free(enc_link); free(enc_pw); free(form); free(ans);
        snprintf(err, errn, "out of memory");
        return 0;
    }
    url_encode(orig_link, enc_link, enc_sz);
    int flen;
    if (password && password[0]) {
        url_encode(password, enc_pw, 1024);
        flen = snprintf(form, enc_sz + 1200, "link=%s&password=%s", enc_link, enc_pw);
    } else {
        flen = snprintf(form, enc_sz + 1200, "link=%s", enc_link);
    }
    int status = 0;
    int answered = rd_call("POST", "/unrestrict/link", NULL, "application/x-www-form-urlencoded",
                           form, (size_t)flen, ans, SMALL_MAX, &status, err, errn);
    int ok = 0;
    if (err_code) *err_code = 0;
    if (answered && status >= 200 && status < 300) {
        const char *obj = object_of(ans);
        if (obj && json_str(obj, "download", dl_url, dln) &&
            (!strncmp(dl_url, "https://", 8) || !strncmp(dl_url, "http://", 7))) {
            char orig_host[64] = "", dl_host[128] = "";
            json_str(obj, "host", orig_host, sizeof(orig_host));
            host_of(dl_url, dl_host, sizeof(dl_host));
            int chunks = (int)json_num(obj, "chunks", 0);
            int is_cloud = (!orig_host[0] || !strcasecmp(orig_host, "real-debrid.com") ||
                            strstr(orig_link, "real-debrid.com/d/") != NULL);
            pthread_mutex_lock(&g_lock);
            snprintf(g_last_orig_host, sizeof(g_last_orig_host), "%s", orig_host);
            snprintf(g_last_dl_host, sizeof(g_last_dl_host), "%s", dl_host);
            g_last_chunks = chunks;
            g_last_is_cloud = is_cloud;
            g_last_route_ok = 1;
            pthread_mutex_unlock(&g_lock);
            log_line("realdebrid: unrestricted -> %s (origin=%s, chunks=%d, %s)",
                     dl_host[0] ? dl_host : "?", orig_host[0] ? orig_host : "?", chunks,
                     is_cloud ? "cloud" : "hoster");
            if (name && namen) {
                name[0] = 0;
                json_str(obj, "filename", name, namen);
            }
            if (size) *size = json_num(obj, "filesize", 0);
            ok = 1;
        } else {
            snprintf(err, errn, "Real-Debrid gave no direct download link");
        }
    } else if (answered) {
        rd_parse_error(ans, status, err, errn, err_code);
    }
    memset(enc_pw, 0, 1024);
    memset(form, 0, enc_sz + 1200);
    free(enc_link); free(enc_pw); free(form); free(ans);
    return ok;
}

static void make_sentinel(const char *orig_link, char *out, size_t n)
{
    char *enc = malloc(LINK_MAX * 3);
    if (!enc) {
        snprintf(out, n, "%s", orig_link);
        return;
    }
    url_encode(orig_link, enc, LINK_MAX * 3);
    snprintf(out, n, "%s%s", RD_SENTINEL, enc);
    free(enc);
}

static int queue_unrestricted_file(int job_id, const char *orig_link, const char *password, const char *dir,
                                   int conns, int allow_stream, int is_torrent, int seeds, int managed, char *err, size_t errn)
{
    char *dl_url = malloc(HTTP_URL_MAX), *target = malloc(HTTP_URL_MAX);
    char raw_name[256] = "", clean[256] = "";
    long long size = 0;
    int err_code = 0;
    if (!dl_url || !target) {
        free(dl_url); free(target);
        snprintf(err, errn, "out of memory");
        return 0;
    }
    if (!rd_unrestrict(orig_link, password, dl_url, HTTP_URL_MAX, raw_name, sizeof(raw_name), &size, &err_code, err, errn)) {
        free(dl_url); free(target);
        if (err_code == 20 || has_ci(err, "password")) return -2;
        if (err_code == 16 || err_code == 19 || err_code == 24 ||
            has_ci(err, "hoster_unsupported") || has_ci(err, "hoster_unavailable")) return -3;
        return 0;
    }
    if (raw_name[0]) fs_clean_name(raw_name, clean, sizeof(clean));
    if (!clean[0] && http_url_name(dl_url, raw_name, sizeof(raw_name))) fs_clean_name(raw_name, clean, sizeof(clean));
    if (!clean[0]) snprintf(clean, sizeof(clean), "download.bin");

    /* Use sentinel URL when no password was used so resume/retry can re-unrestrict automatically. */
    if (!password || !password[0]) make_sentinel(orig_link, target, HTTP_URL_MAX);
    else snprintf(target, HTTP_URL_MAX, "%s", dl_url);

    int ok = 0;
    int dl_id = 0, used_stream = 0;
    int want_stream = (allow_stream == 2) || (allow_stream == 1 && settings_pkg_stream_install());
    if (want_stream && stream_is_pkg_name(clean) && !stream_is_active()) {
        char serr[192] = "";
        if (stream_start(target, dir, clean, size, conns == DL_CONNS_AUTO ? 0 : conns, serr, sizeof(serr))) {
            if (is_torrent) stream_set_torrent_meta(1, seeds, 0);
            log_line("realdebrid %d: started direct streaming install for %s", job_id, clean);
            ok = 1;
            used_stream = 1;
        } else {
            log_line("realdebrid %d: stream start failed (%s), falling back to disk download", job_id, serr);
        }
    }
    if (!ok) {
        dl_id = dl_add_sized(target, dir, clean, size > 0 ? size : -1,
                             conns == DL_CONNS_AUTO ? DL_CONNS_AUTO : (conns > 0 ? conns : RD_CONNS),
                             1, NULL, err, errn);
        if (dl_id > 0) {
            dl_set_origin(dl_id, orig_link, "realdebrid");
            if (managed) dl_set_managed(dl_id, 1);
            ok = 1;
        }
    }
    if (ok && job_id > 0) record_handoff(job_id, dl_id, used_stream);
    memset(dl_url, 0, HTTP_URL_MAX);
    free(dl_url); free(target);
    return ok ? 1 : 0;
}

/* ---------- persistence ---------- */

static rd_job_t *find_job(int id)
{
    for (int i = 0; i < MAX_JOBS; i++)
        if (g_job[i].used && g_job[i].id == id) return &g_job[i];
    return NULL;
}

static void save_locked(void)
{
    jb_t b;
    char tmp[FS_PATH_MAX + 32];
    jb_init(&b);
    jb_printf(&b, "{\"jobs\":[");
    int first = 1;
    for (int i = 0; i < MAX_JOBS; i++) {
        const rd_job_t *j = &g_job[i];
        if (!j->used || (j->state != J_ADDING && j->state != J_WAITING)) continue;
        jb_printf(&b, "%s{\"id\":%d,\"state\":\"%s\",\"web\":%s,\"conns\":%d,\"stream_mode\":%d,\"managed\":%d,\"rd_id\":",
                  first ? "" : ",", j->id, k_state[j->state], j->web ? "true" : "false", j->conns, j->stream_mode, j->managed);
        jb_str(&b, j->rd_id);
        jb_printf(&b, ",\"name\":");
        jb_str(&b, j->name);
        jb_printf(&b, ",\"dir\":");
        jb_str(&b, j->dir);
        jb_printf(&b, ",\"link\":");
        jb_str(&b, j->link);
        jb_printf(&b, "}");
        first = 0;
    }
    jb_printf(&b, "]}");
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_file);
    FILE *f = b.failed ? NULL : fopen(tmp, "wb");
    int ok = f && fwrite(b.buf, 1, b.len, f) == b.len;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, g_file) != 0) log_line("realdebrid: list not saved (%s)", strerror(errno));
    jb_free(&b);
}

static void load_locked(void)
{
    FILE *f = fopen(g_file, "rb");
    if (!f) return;
    char *s = malloc(ANSWER_MAX);
    if (!s) {
        fclose(f);
        return;
    }
    size_t n = fread(s, 1, ANSWER_MAX - 1, f);
    s[n] = 0;
    fclose(f);
    int loaded = 0;
    const char *p = json_get(s, "jobs"), *item;
    if (p && *p == '[') {
        while (loaded < MAX_JOBS && (p = json_next(p, &item)) != NULL) {
            if (*item != '{') continue;
            rd_job_t *j = &g_job[loaded];
            char st[24] = "";
            memset(j, 0, sizeof(*j));
            j->id = (int)json_num(item, "id", 0);
            j->conns = (int)json_num(item, "conns", 0);
            j->stream_mode = (int)json_num(item, "stream_mode", -1);
            j->managed = json_bool(item, "managed", 0);
            j->web = json_bool(item, "web", 0);
            json_str(item, "rd_id", j->rd_id, sizeof(j->rd_id));
            json_str(item, "name", j->name, sizeof(j->name));
            json_str(item, "dir", j->dir, sizeof(j->dir));
            json_str(item, "link", j->link, sizeof(j->link));
            json_str(item, "state", st, sizeof(st));
            j->state = !strcmp(st, "waiting") ? J_WAITING : J_ADDING;
            if (j->id <= 0 || !j->dir[0]) continue;
            if (j->state == J_WAITING && !j->rd_id[0]) continue;
            if (j->state == J_ADDING && !j->link[0]) continue;
            j->used = 1;
            if (j->id >= g_next_id) g_next_id = j->id + 1;
            loaded++;
        }
    }
    free(s);
    log_line("realdebrid: %d link(s) in the list", loaded);
}

static void fail_locked(rd_job_t *j, const char *msg)
{
    j->state = J_FAILED;
    j->need_password = 0;
    snprintf(j->error, sizeof(j->error), "%s", msg);
    j->link[0] = 0;
    memset(j->password, 0, sizeof(j->password));
    log_line("realdebrid %d: failed: %s", j->id, msg);
    save_locked();
}

/* ---------- worker steps ---------- */

static void step_add(int id)
{
    char *link = malloc(LINK_MAX);
    char pw[256] = "", dir[FS_PATH_MAX] = "", err[192] = "";
    int web = 0, conns = 0, stream_mode = -1, no_switch = 0, managed = 0;
    if (!link) return;
    pthread_mutex_lock(&g_lock);
    rd_job_t *j = find_job(id);
    if (j) {
        web = j->web;
        no_switch = j->no_switch;
        conns = j->conns;
        stream_mode = j->stream_mode;
        managed = j->managed;
        snprintf(link, LINK_MAX, "%s", j->link);
        snprintf(dir, sizeof(dir), "%s", j->dir);
        snprintf(pw, sizeof(pw), "%s", j->password);
        memset(j->password, 0, sizeof(j->password));
    }
    pthread_mutex_unlock(&g_lock);
    if (!j) {
        memset(pw, 0, sizeof(pw));
        free(link);
        return;
    }

    if (web) {
        int allow_sm = stream_mode == 0 ? 0 : (stream_mode == 1 ? 2 : 1);
        int res = queue_unrestricted_file(id, link, pw, dir, conns, allow_sm, 0, 0, managed, err, sizeof(err));
        if (res == -3 && !no_switch && settings_torbox_licensed()) {
            char sw_err[192] = "";
            int tid = tb_add_switched(link, dir, conns, pw, sw_err, sizeof(sw_err));
            if (tid > 0) {
                if (managed) tb_set_managed(tid, 1);
                memset(pw, 0, sizeof(pw));
                free(link);
                pthread_mutex_lock(&g_lock);
                j = find_job(id);
                if (j) {
                    memset(j->password, 0, sizeof(j->password));
                    j->link[0] = 0;
                    j->orig_link[0] = 0;
                    j->used = 0;
                    save_locked();
                }
                pthread_mutex_unlock(&g_lock);
                log_line("realdebrid %d: %s — auto-switched to TorBox %d", id, err, tid);
                return;
            }
        }
        memset(pw, 0, sizeof(pw));
        free(link);
        pthread_mutex_lock(&g_lock);
        j = find_job(id);
        if (j && res == 1) {
            memset(j->orig_link, 0, sizeof(j->orig_link));
            j->link[0] = 0;
            j->used = 0;
            save_locked();
        } else if (j && res == -2) {
            j->state = J_FAILED;
            j->need_password = 1;
            snprintf(j->error, sizeof(j->error), "%s", err);
            log_line("realdebrid %d: password needed", id);
            save_locked();
        } else if (j) {
            fail_locked(j, err[0] ? err : "Real-Debrid could not unrestrict this link");
        }
        pthread_mutex_unlock(&g_lock);
        return;
    }

    /* Magnet link -> POST /torrents/addMagnet */
    char *enc = malloc(LINK_MAX * 3), *form = malloc(LINK_MAX * 3 + 32), *ans = malloc(SMALL_MAX);
    if (!enc || !form || !ans) {
        free(enc); free(form); free(ans); free(link);
        return;
    }
    url_encode(link, enc, LINK_MAX * 3);
    int flen = snprintf(form, LINK_MAX * 3 + 32, "magnet=%s", enc);
    int status = 0;
    int answered = rd_call("POST", "/torrents/addMagnet", NULL, "application/x-www-form-urlencoded",
                           form, (size_t)flen, ans, SMALL_MAX, &status, err, sizeof(err));
    char rd_id[64] = "";
    int ok = 0;
    if (answered && status >= 200 && status < 300) {
        const char *obj = object_of(ans);
        ok = obj && json_str(obj, "id", rd_id, sizeof(rd_id)) && rd_id[0];
        if (!ok) snprintf(err, sizeof(err), "Real-Debrid did not return a torrent id");
    } else if (answered) {
        rd_parse_error(ans, status, err, sizeof(err), NULL);
    }
    free(enc); free(form); free(ans); free(link);

    pthread_mutex_lock(&g_lock);
    j = find_job(id);
    if (j && ok) {
        j->state = J_WAITING;
        snprintf(j->rd_id, sizeof(j->rd_id), "%s", rd_id);
        j->link[0] = 0;
        j->error[0] = 0;
        j->next = now_ms();
        log_line("realdebrid %d: magnet added (%s)", id, rd_id);
        save_locked();
    } else if (j && !answered && ++j->tries < MAX_TRIES) {
        j->next = now_ms() + RETRY_MS;
    } else if (j) {
        fail_locked(j, err);
    }
    pthread_mutex_unlock(&g_lock);
}

static int select_files_api(const char *rd_id, const char *files_csv, char *err, size_t errn)
{
    char path[128], body[512];
    char *ans = malloc(SMALL_MAX);
    if (!ans) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    snprintf(path, sizeof(path), "/torrents/selectFiles/%s", rd_id);
    int blen = snprintf(body, sizeof(body), "files=%s", files_csv);
    int status = 0;
    int answered = rd_call("POST", path, NULL, "application/x-www-form-urlencoded",
                           body, (size_t)blen, ans, SMALL_MAX, &status, err, errn);
    int ok = answered && status >= 200 && status < 300;
    if (!ok && answered) rd_parse_error(ans, status, err, errn, NULL);
    free(ans);
    return ok;
}

static void step_follow(int id)
{
    char rd_id[64] = "", dir[FS_PATH_MAX] = "", path[128], err[192] = "";
    int conns = 0, stream_mode = -1, job_seeds = 0, managed = 0;
    pthread_mutex_lock(&g_lock);
    rd_job_t *j = find_job(id);
    if (j) {
        snprintf(rd_id, sizeof(rd_id), "%s", j->rd_id);
        snprintf(dir, sizeof(dir), "%s", j->dir);
        conns = j->conns;
        stream_mode = j->stream_mode;
        managed = j->managed;
        job_seeds = j->seeds;
    }
    pthread_mutex_unlock(&g_lock);
    if (!j || !rd_id[0]) return;

    char *ans = malloc(ANSWER_MAX);
    rd_torrent_t *t = calloc(1, sizeof(*t));
    if (!ans || !t) {
        free(ans); free(t);
        return;
    }
    snprintf(path, sizeof(path), "/torrents/info/%s", rd_id);
    int status = 0;
    int answered = rd_call("GET", path, NULL, NULL, NULL, 0, ans, ANSWER_MAX, &status, err, sizeof(err));
    int ok = answered && status >= 200 && status < 300 && rd_parse_torrent(object_of(ans), t);
    if (!ok && answered && status >= 400) rd_parse_error(ans, status, err, sizeof(err), NULL);
    free(ans);

    if (ok && !strcmp(t->status, "waiting_files_selection") && t->nfile == 1) {
        char serr[192] = "";
        if (select_files_api(rd_id, "all", serr, sizeof(serr))) {
            pthread_mutex_lock(&g_lock);
            j = find_job(id);
            if (j) {
                if (t->name[0]) snprintf(j->name, sizeof(j->name), "%s", t->name);
                j->size = t->size;
                j->next = now_ms() + 1000;
            }
            pthread_mutex_unlock(&g_lock);
            log_line("realdebrid %d: auto-selected single file", id);
            free(t);
            return;
        }
    }

    if (ok && !strcmp(t->status, "downloaded") && t->nlinks > 0) {
        int added = 0;
        for (int i = 0; i < t->nlinks; i++) {
            char qerr[192] = "";
            int allow_sm = (t->nlinks == 1) ? (stream_mode == 0 ? 0 : (stream_mode == 1 ? 2 : 1)) : 0;
            if (queue_unrestricted_file(id, t->links[i], NULL, dir, conns, allow_sm, 1, t->seeds > 0 ? t->seeds : job_seeds, managed, qerr, sizeof(qerr)) == 1)
                added++;
            else if (!err[0])
                snprintf(err, sizeof(err), "%s", qerr);
        }
        pthread_mutex_lock(&g_lock);
        j = find_job(id);
        if (j && added > 0) {
            j->used = 0;
            save_locked();
            log_line("realdebrid %d: %d of %d file(s) added to downloads", id, added, t->nlinks);
        } else if (j) {
            fail_locked(j, err[0] ? err : "Real-Debrid did not release any download link");
        }
        pthread_mutex_unlock(&g_lock);
        free(t);
        return;
    }

    char notify_name[256] = "";
    pthread_mutex_lock(&g_lock);
    j = find_job(id);
    if (!j || j->state != J_WAITING) {
        pthread_mutex_unlock(&g_lock);
        free(t);
        return;
    }
    j->next = now_ms() + (answered ? POLL_MS : RETRY_MS);
    if (!ok && status == 404) {
        fail_locked(j, "the torrent is no longer in the Real-Debrid account");
    } else if (!ok && answered && status != 429 && status < 500) {
        fail_locked(j, err[0] ? err : "Real-Debrid refused the request");
    } else if (!ok) {
        snprintf(j->error, sizeof(j->error), "%s", err);
    } else {
        if (t->name[0]) snprintf(j->name, sizeof(j->name), "%s", t->name);
        snprintf(j->rd_state, sizeof(j->rd_state), "%s", t->status);
        j->progress = t->progress;
        j->size = t->size;
        j->speed = t->speed;
        if (t->seeds > 0) j->seeds = t->seeds;
        j->error[0] = 0;
        int broken = !strcmp(t->status, "error") || !strcmp(t->status, "magnet_error") ||
                     !strcmp(t->status, "virus") || !strcmp(t->status, "dead");
        int proc = !strcmp(t->status, "compressing") || !strcmp(t->status, "uploading");
        if (broken) {
            snprintf(err, sizeof(err), "Real-Debrid failed (%s)", t->status);
            fail_locked(j, err);
        } else if (!strcmp(t->status, "waiting_files_selection") && t->nfile > 1) {
            memcpy(j->file, t->file, sizeof(j->file));
            j->nfile = t->nfile;
            j->state = J_CHOOSE;
            log_line("realdebrid %d: waiting for file choice (%d files)", id, t->nfile);
        } else if (proc) {
            j->finalizing = 1;
            if (!j->notified_proc) {
                j->notified_proc = 1;
                snprintf(notify_name, sizeof(notify_name), "%s", j->name[0] ? j->name : "file");
                log_line("realdebrid %d: processing (%s)", id, t->status);
            }
        } else {
            j->finalizing = 0;
        }
    }
    pthread_mutex_unlock(&g_lock);
    free(t);
    if (notify_name[0]) notify_ps5(ui_text(UI_RD_PROCESSING), notify_name);
}

static void step_auth(void)
{
    char device_code[128], err[192] = "";
    long long now = now_ms();
    int interval = 5;
    pthread_mutex_lock(&g_lock);
    if (g_auth.state != A_WAITING) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    if (now >= g_auth.until) {
        memset(g_auth.device_code, 0, sizeof(g_auth.device_code));
        g_auth.state = A_FAILED;
        g_auth.ended = now;
        snprintf(g_auth.error, sizeof(g_auth.error), "the code expired: start again");
        pthread_mutex_unlock(&g_lock);
        log_line("realdebrid: device link expired");
        return;
    }
    snprintf(device_code, sizeof(device_code), "%s", g_auth.device_code);
    interval = g_auth.interval > 0 ? g_auth.interval : 5;
    pthread_mutex_unlock(&g_lock);

    char *cred_url = malloc(512), *ans = malloc(SMALL_MAX);
    if (!cred_url || !ans) {
        free(cred_url); free(ans);
        pthread_mutex_lock(&g_lock);
        if (g_auth.state == A_WAITING) g_auth.next = now_ms() + interval * 1000LL;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    char enc_code[256];
    url_encode(device_code, enc_code, sizeof(enc_code));
    snprintf(cred_url, 512, RD_OAUTH "/device/credentials?client_id=" RD_PUBLIC_CID "&code=%s", enc_code);
    int status = 0;
    int answered = raw_call("GET", cred_url, NULL, NULL, NULL, 0, ans, SMALL_MAX, &status, err, sizeof(err));
    free(cred_url);

    if (!answered || status == 403 || status == 429 || status >= 500) {
        free(ans);
        pthread_mutex_lock(&g_lock);
        if (g_auth.state == A_WAITING) g_auth.next = now_ms() + interval * 1000LL;
        pthread_mutex_unlock(&g_lock);
        return;
    }

    char cid[128] = "", csec[128] = "";
    const char *obj = object_of(ans);
    int got_creds = status == 200 && obj && json_str(obj, "client_id", cid, sizeof(cid)) &&
                    json_str(obj, "client_secret", csec, sizeof(csec)) && cid[0] && csec[0];
    if (!got_creds) {
        rd_parse_error(ans, status, err, sizeof(err), NULL);
        free(ans);
        pthread_mutex_lock(&g_lock);
        if (g_auth.state == A_WAITING) {
            memset(g_auth.device_code, 0, sizeof(g_auth.device_code));
            g_auth.state = A_FAILED;
            g_auth.ended = now_ms();
            snprintf(g_auth.error, sizeof(g_auth.error), "%s", err[0] ? err : "Real-Debrid refused the device code");
            log_line("realdebrid: device link failed: %s", g_auth.error);
        }
        pthread_mutex_unlock(&g_lock);
        return;
    }

    /* Exchange device_code + client credentials for OAuth access/refresh tokens. */
    char enc_cid[300], enc_csec[300];
    url_encode(cid, enc_cid, sizeof(enc_cid));
    url_encode(csec, enc_csec, sizeof(enc_csec));
    char *form = malloc(1200);
    char *acc = malloc(SETTINGS_RD_TOKEN_MAX), *ref = malloc(SETTINGS_RD_TOKEN_MAX);
    int ok = 0;
    if (form && acc && ref) {
        int flen = snprintf(form, 1200,
                            "client_id=%s&client_secret=%s&code=%s&grant_type=http://oauth.net/grant_type/device/1.0",
                            enc_cid, enc_csec, enc_code);
        int tstatus = 0;
        int t_ans = raw_call("POST", RD_OAUTH "/token", NULL, "application/x-www-form-urlencoded",
                             form, (size_t)flen, ans, SMALL_MAX, &tstatus, err, sizeof(err));
        if (t_ans && tstatus >= 200 && tstatus < 300) {
            const char *tobj = object_of(ans);
            acc[0] = 0; ref[0] = 0;
            if (tobj) {
                json_str(tobj, "access_token", acc, SETTINGS_RD_TOKEN_MAX);
                json_str(tobj, "refresh_token", ref, SETTINGS_RD_TOKEN_MAX);
                long long exp_in = json_num(tobj, "expires_in", 0);
                if (token_ok(acc)) {
                    settings_set_rd_oauth(acc, ref, cid, csec, exp_in > 0 ? (long long)time(NULL) + exp_in : 0);
                    settings_set_rd_default(1);
                    char kerr[192] = "";
                    rd_check_key(acc, kerr, sizeof(kerr));
                    ok = 1;
                }
            }
        }
        if (!ok && t_ans) rd_parse_error(ans, tstatus, err, sizeof(err), NULL);
    } else {
        snprintf(err, sizeof(err), "out of memory");
    }
    if (form) memset(form, 0, 1200);
    if (acc) memset(acc, 0, SETTINGS_RD_TOKEN_MAX);
    if (ref) memset(ref, 0, SETTINGS_RD_TOKEN_MAX);
    memset(csec, 0, sizeof(csec));
    free(form); free(acc); free(ref); free(ans);

    pthread_mutex_lock(&g_lock);
    if (g_auth.state == A_WAITING) {
        memset(g_auth.device_code, 0, sizeof(g_auth.device_code));
        if (ok) {
            g_auth.state = A_DONE;
            g_auth.ended = now_ms();
            g_auth.error[0] = 0;
            log_line("realdebrid: connected via OAuth device link");
        } else {
            g_auth.state = A_FAILED;
            g_auth.ended = now_ms();
            snprintf(g_auth.error, sizeof(g_auth.error), "%s", err[0] ? err : "Real-Debrid did not return an OAuth token");
            log_line("realdebrid: token exchange failed: %s", g_auth.error);
        }
    }
    pthread_mutex_unlock(&g_lock);
}

static void *worker(void *arg)
{
    int license_checked = 0;
    (void)arg;
    while (g_running) {
        if (!license_checked) {
            char *tok = malloc(SETTINGS_RD_TOKEN_MAX);
            if (tok && settings_rd_token(tok, SETTINGS_RD_TOKEN_MAX)) {
                char kerr[192] = "";
                if (rd_refresh_token_if_needed(tok, SETTINGS_RD_TOKEN_MAX, 0, kerr, sizeof(kerr)))
                    rd_check_key(tok, kerr, sizeof(kerr));
                memset(tok, 0, SETTINGS_RD_TOKEN_MAX);
            }
            free(tok);
            license_checked = 1;
        }
        int id = 0, state = 0, do_auth = 0;
        long long now = now_ms();
        pthread_mutex_lock(&g_lock);
        if (g_auth.state == A_WAITING && g_auth.next <= now) do_auth = 1;
        for (int i = 0; !do_auth && i < MAX_JOBS && !id; i++) {
            rd_job_t *j = &g_job[i];
            if (j->used && (j->state == J_ADDING || j->state == J_WAITING) && j->next <= now) {
                id = j->id;
                state = j->state;
            }
        }
        if (id) {
            char chk[8];
            if (!settings_rd_token(chk, sizeof(chk))) {
                fail_locked(find_job(id), "Real-Debrid is not connected: sign in on the page");
                id = 0;
            }
        }
        pthread_mutex_unlock(&g_lock);
        if (do_auth) {
            step_auth();
            continue;
        }
        if (!id) {
            sleep_ms(250);
            continue;
        }
        if (state == J_ADDING) step_add(id);
        else step_follow(id);
    }
    return NULL;
}

/* ---------- public API ---------- */

int rd_init(const char *state_dir)
{
    pthread_mutex_lock(&g_lock);
    memset(g_job, 0, sizeof(g_job));
    memset(&g_auth, 0, sizeof(g_auth));
    snprintf(g_file, sizeof(g_file), "%s/realdebrid.json", state_dir);
    load_locked();
    pthread_mutex_unlock(&g_lock);
    g_running = 1;
    if (!thread_start(&g_thread, worker, NULL, "realdebrid")) {
        g_running = 0;
        return 0;
    }
    return 1;
}

void rd_stop(void)
{
    if (!g_running) return;
    g_running = 0;
    pthread_join(g_thread, NULL);
    pthread_mutex_lock(&g_lock);
    memset(&g_auth, 0, sizeof(g_auth));
    for (int i = 0; i < MAX_JOBS; i++) {
        memset(g_job[i].password, 0, sizeof(g_job[i].password));
        memset(g_job[i].orig_link, 0, sizeof(g_job[i].orig_link));
    }
    save_locked();
    pthread_mutex_unlock(&g_lock);
}

static void rd_fetch_settings(const char *explicit_token)
{
    char *ans = malloc(SMALL_MAX);
    if (!ans) return;
    int status = 0;
    char err[192] = "";
    int ok = rd_call("GET", "/settings", explicit_token, NULL, NULL, 0, ans, SMALL_MAX, &status, err, sizeof(err));
    if (ok && status >= 200 && status < 300) {
        const char *obj = object_of(ans);
        if (obj) {
            char port[24] = "", cdn[48] = "";
            json_str(obj, "download_port", port, sizeof(port));
            json_str(obj, "cdn", cdn, sizeof(cdn));
            if (!cdn[0]) json_str(obj, "cdn_server", cdn, sizeof(cdn));
            pthread_mutex_lock(&g_lock);
            snprintf(g_rd_port, sizeof(g_rd_port), "%s", port);
            snprintf(g_rd_cdn, sizeof(g_rd_cdn), "%s", cdn);
            pthread_mutex_unlock(&g_lock);
            log_line("realdebrid: account settings (port=%s, cdn=%s)",
                     port[0] ? port : "?", cdn[0] ? cdn : "auto");
        }
    } else {
        log_line("realdebrid: /settings returned HTTP %d (%s)", status, err[0] ? err : "n/a");
    }
    free(ans);
}

int rd_check_key(const char *token, char *err, size_t errn)
{
    if (!token_ok(token)) {
        snprintf(err, errn, "this is not a valid Real-Debrid API token");
        return 0;
    }
    char *ans = malloc(SMALL_MAX);
    if (!ans) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    int status = 0;
    int ok = rd_call("GET", "/user", token, NULL, NULL, 0, ans, SMALL_MAX, &status, err, errn);
    if (ok && status >= 200 && status < 300) {
        const char *obj = object_of(ans);
        char user[64] = "", type[32] = "";
        if (obj) {
            json_str(obj, "username", user, sizeof(user));
            json_str(obj, "type", type, sizeof(type));
            long long prem = json_num(obj, "premium", 0);
            int licensed = (!strcasecmp(type, "premium") && prem > 0) ? 1 : 0;
            int days = prem > 0 ? (int)(prem / 86400) : 0;
            settings_set_rd_license(licensed, days, user);
            log_line("realdebrid: user %s, type=%s, days=%d", user[0] ? user : "?", type[0] ? type : "?", days);
            free(ans);
            rd_fetch_settings(token);
            return 1;
        }
    }
    if (ok && (status == 401 || status == 403))
        snprintf(err, errn, "Real-Debrid did not accept this token");
    else if (ok)
        rd_parse_error(ans, status, err, errn, NULL);
    free(ans);
    return 0;
}

int rd_auth_start(char *err, size_t errn)
{
    char *ans = malloc(SMALL_MAX);
    if (!ans) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    int status = 0;
    int answered = raw_call("GET", RD_OAUTH "/device/code?client_id=" RD_PUBLIC_CID "&new_credentials=yes",
                            NULL, NULL, NULL, 0, ans, SMALL_MAX, &status, err, errn);
    const char *obj = answered && status == 200 ? object_of(ans) : NULL;
    char dev_code[128] = "", user_code[32] = "", vurl[384] = "", durl[384] = "";
    int interval = 5, expires_in = 600;
    if (obj) {
        json_str(obj, "device_code", dev_code, sizeof(dev_code));
        json_str(obj, "user_code", user_code, sizeof(user_code));
        json_str(obj, "verification_url", vurl, sizeof(vurl));
        json_str(obj, "direct_verification_url", durl, sizeof(durl));
        interval = (int)json_num(obj, "interval", 5);
        expires_in = (int)json_num(obj, "expires_in", 600);
    }
    if (!dev_code[0] || !user_code[0]) {
        if (answered) rd_parse_error(ans, status, err, errn, NULL);
        free(ans);
        return 0;
    }
    free(ans);
    if (interval < 5) interval = 5;
    if (interval > 30) interval = 30;
    if (expires_in < 60) expires_in = 60;
    if (expires_in > 1800) expires_in = 1800;
    long long now = now_ms();
    pthread_mutex_lock(&g_lock);
    memset(&g_auth, 0, sizeof(g_auth));
    g_auth.state = A_WAITING;
    g_auth.interval = interval;
    snprintf(g_auth.device_code, sizeof(g_auth.device_code), "%s", dev_code);
    snprintf(g_auth.code, sizeof(g_auth.code), "%s", user_code);
    snprintf(g_auth.url, sizeof(g_auth.url), "%s", durl[0] ? durl : (vurl[0] ? vurl : "https://real-debrid.com/device"));
    snprintf(g_auth.friendly, sizeof(g_auth.friendly), "%s", vurl[0] ? vurl : "https://real-debrid.com/device");
    g_auth.next = now + interval * 1000LL;
    g_auth.until = now + expires_in * 1000LL;
    pthread_mutex_unlock(&g_lock);
    memset(dev_code, 0, sizeof(dev_code));
    log_line("realdebrid: device link started");
    return 1;
}

void rd_auth_cancel(void)
{
    pthread_mutex_lock(&g_lock);
    memset(&g_auth, 0, sizeof(g_auth));
    pthread_mutex_unlock(&g_lock);
}

void rd_auth_json(jb_t *b)
{
    long long now = now_ms();
    pthread_mutex_lock(&g_lock);
    int expired_end = (g_auth.state == A_DONE || g_auth.state == A_FAILED) && (now - g_auth.ended > 15000);
    if (g_auth.state == A_IDLE || expired_end) {
        jb_printf(b, "\"rd_auth\":null");
    } else {
        long long left = g_auth.state == A_WAITING ? (g_auth.until - now) / 1000 : 0;
        jb_printf(b, "\"rd_auth\":{\"state\":\"%s\",\"code\":", k_auth_state[g_auth.state]);
        jb_str(b, g_auth.code);
        jb_printf(b, ",\"url\":");
        jb_str(b, g_auth.url);
        jb_printf(b, ",\"friendly\":");
        jb_str(b, g_auth.friendly);
        jb_printf(b, ",\"left\":%lld,\"error\":", left > 0 ? left : 0);
        jb_str(b, g_auth.error);
        jb_printf(b, "}");
    }
    pthread_mutex_unlock(&g_lock);
}

static int rd_add_internal(const char *link, const char *dir, int conns, const char *password, int no_switch, int stream_mode, int managed, char *err, size_t errn)
{
    char resolved[FS_PATH_MAX], chk[8];
    struct stat st;
    if (!settings_rd_token(chk, sizeof(chk))) {
        snprintf(err, errn, "Real-Debrid is not connected: sign in in the Real-Debrid box");
        return 0;
    }
    int web = link && !strncasecmp(link, "magnet:", 7) ? 0 : 1;
    if (!link || (!web && !magnet_ok(link))) {
        snprintf(err, errn, "this magnet link is not complete");
        return 0;
    }
    if (web && !web_link_ok(link)) {
        snprintf(err, errn, "the link must start with http:// or https://");
        return 0;
    }
    if (!fs_resolve(dir, resolved, sizeof(resolved)) || stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode)) {
        snprintf(err, errn, "the folder is outside the allowed drives");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    rd_job_t *j = NULL;
    for (int i = 0; i < MAX_JOBS && !j; i++)
        if (!g_job[i].used) j = &g_job[i];
    if (!j) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "there are already %d links waiting for Real-Debrid", MAX_JOBS);
        return 0;
    }
    memset(j, 0, sizeof(*j));
    j->used = 1;
    j->id = g_next_id++;
    j->state = J_ADDING;
    j->conns = conns == DL_CONNS_AUTO ? DL_CONNS_AUTO : (conns > 0 && conns <= DL_MAX_CONNS ? conns : RD_CONNS);
    j->stream_mode = stream_mode;
    j->managed = managed ? 1 : 0;
    j->web = web;
    j->no_switch = no_switch ? 1 : 0;
    snprintf(j->dir, sizeof(j->dir), "%s", resolved);
    snprintf(j->link, sizeof(j->link), "%s", link);
    if (web) {
        snprintf(j->orig_link, sizeof(j->orig_link), "%s", link);
        if (password && password[0] && strlen(password) < sizeof(j->password))
            snprintf(j->password, sizeof(j->password), "%s", password);
        if (!http_url_name(j->link, j->name, sizeof(j->name))) host_of(j->link, j->name, sizeof(j->name));
    } else {
        magnet_name(link, j->name, sizeof(j->name));
    }
    int id = j->id;
    save_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("realdebrid %d: %s added, to %s", id, web ? "a hoster link" : "a magnet link", resolved);
    return id;
}

int rd_add(const char *link, const char *dir, int conns, const char *password, char *err, size_t errn)
{
    return rd_add_internal(link, dir, conns, password, 0, -1, 0, err, errn);
}

int rd_add_mode(const char *link, const char *dir, int conns, const char *password, int stream_mode, char *err, size_t errn)
{
    return rd_add_internal(link, dir, conns, password, 0, stream_mode, 0, err, errn);
}

int rd_add_managed(const char *link, const char *dir, int conns, const char *password, int stream_mode, char *err, size_t errn)
{
    return rd_add_internal(link, dir, conns, password, 0, stream_mode, 1, err, errn);
}

void rd_set_managed(int id, int managed)
{
    pthread_mutex_lock(&g_lock);
    rd_job_t *j = find_job(id);
    if (j) {
        j->managed = managed ? 1 : 0;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
}

int rd_add_switched(const char *link, const char *dir, int conns, const char *password, char *err, size_t errn)
{
    return rd_add_internal(link, dir, conns, password, 1, -1, 0, err, errn);
}

int rd_add_torrent_file(const char *name, const unsigned char *data, size_t len, const char *dir, int conns,
                        int stream_mode, char *err, size_t errn)
{
    char resolved[FS_PATH_MAX], clean[256] = "upload.torrent", chk[8];
    struct stat st;
    if (!settings_rd_token(chk, sizeof(chk))) {
        snprintf(err, errn, "Real-Debrid is not connected: sign in in the Real-Debrid box");
        return 0;
    }
    if (!data || len <= 20 || len > 1536 * 1024 || data[0] != 'd') {
        snprintf(err, errn, "invalid .torrent file");
        return 0;
    }
    if (!fs_resolve(dir, resolved, sizeof(resolved)) || stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode)) {
        snprintf(err, errn, "the folder is outside the allowed drives");
        return 0;
    }
    if (name && name[0]) {
        fs_clean_name(name, clean, sizeof(clean));
        if (!clean[0]) snprintf(clean, sizeof(clean), "upload.torrent");
    }

    char *ans = malloc(SMALL_MAX);
    if (!ans) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    int status = 0;
    int answered = rd_call("PUT", "/torrents/addTorrent", NULL, "application/octet-stream",
                           (const char *)data, len, ans, SMALL_MAX, &status, err, errn);
    char rd_id[64] = "";
    int ok = 0;
    if (answered && status >= 200 && status < 300) {
        const char *obj = object_of(ans);
        ok = obj && json_str(obj, "id", rd_id, sizeof(rd_id)) && rd_id[0];
        if (!ok) snprintf(err, errn, "Real-Debrid did not return a torrent id");
    } else if (answered) {
        rd_parse_error(ans, status, err, errn, NULL);
    }
    free(ans);
    if (!ok) return 0;

    pthread_mutex_lock(&g_lock);
    rd_job_t *j = NULL;
    for (int i = 0; i < MAX_JOBS && !j; i++)
        if (!g_job[i].used) j = &g_job[i];
    if (!j) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "there are already %d links waiting for Real-Debrid", MAX_JOBS);
        return 0;
    }
    memset(j, 0, sizeof(*j));
    j->used = 1;
    j->id = g_next_id++;
    j->state = J_WAITING;
    j->stream_mode = stream_mode;
    j->web = 0;
    j->conns = conns == DL_CONNS_AUTO ? DL_CONNS_AUTO : (conns > 0 && conns <= DL_MAX_CONNS ? conns : RD_CONNS);
    snprintf(j->rd_id, sizeof(j->rd_id), "%s", rd_id);
    snprintf(j->dir, sizeof(j->dir), "%s", resolved);
    snprintf(j->name, sizeof(j->name), "%s", clean);
    size_t nlen = strlen(j->name);
    if (nlen > 8 && !strcasecmp(j->name + nlen - 8, ".torrent")) j->name[nlen - 8] = 0;
    j->next = now_ms();
    int id = j->id;
    save_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("realdebrid %d: .torrent uploaded (%s)", id, rd_id);
    return id;
}

int rd_pick(int id, const int *ids, int n, char *err, size_t errn)
{
    char rd_id[64] = "";
    pthread_mutex_lock(&g_lock);
    rd_job_t *j = find_job(id);
    int ok = j && j->state == J_CHOOSE && j->rd_id[0];
    if (ok) snprintf(rd_id, sizeof(rd_id), "%s", j->rd_id);
    pthread_mutex_unlock(&g_lock);
    if (!ok) {
        snprintf(err, errn, "this download is not waiting for a choice");
        return 0;
    }
    if (n <= 0 || !ids) {
        snprintf(err, errn, "no file was chosen");
        return 0;
    }
    char csv[480];
    size_t pos = 0;
    for (int i = 0; i < n && pos + 16 < sizeof(csv); i++)
        pos += (size_t)snprintf(csv + pos, sizeof(csv) - pos, "%s%d", i ? "," : "", ids[i]);
    if (!select_files_api(rd_id, csv, err, errn)) return 0;

    pthread_mutex_lock(&g_lock);
    j = find_job(id);
    if (j) {
        j->state = J_WAITING;
        j->nfile = 0;
        j->error[0] = 0;
        j->next = now_ms() + 1000;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    log_line("realdebrid %d: selected %d file(s)", id, n);
    return 1;
}

int rd_retry_password(int id, const char *password, char *err, size_t errn)
{
    if (!password || !password[0] || strlen(password) >= sizeof(g_job[0].password)) {
        snprintf(err, errn, "password is required");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    rd_job_t *j = find_job(id);
    int ok = j && j->web && j->state == J_FAILED && j->need_password && j->orig_link[0];
    if (ok) {
        snprintf(j->link, sizeof(j->link), "%s", j->orig_link);
        snprintf(j->password, sizeof(j->password), "%s", password);
        j->need_password = 0;
        j->error[0] = 0;
        j->tries = 0;
        j->state = J_ADDING;
        j->next = now_ms();
        save_locked();
    } else {
        snprintf(err, errn, "this link is not waiting for a password");
    }
    pthread_mutex_unlock(&g_lock);
    if (ok) log_line("realdebrid %d: retrying with a password", id);
    return ok;
}

int rd_fallback_direct(int id, char *err, size_t errn)
{
    char *url = malloc(LINK_MAX);
    char dir[FS_PATH_MAX];
    int conns = 0;
    if (!url) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    rd_job_t *j = find_job(id);
    int ok = j && j->web && j->state == J_FAILED && j->orig_link[0];
    if (ok) {
        snprintf(url, LINK_MAX, "%s", j->orig_link);
        snprintf(dir, sizeof(dir), "%s", j->dir);
        conns = j->conns;
    } else {
        snprintf(err, errn, "this link cannot be moved to a direct download");
    }
    pthread_mutex_unlock(&g_lock);
    if (!ok) {
        free(url);
        return 0;
    }
    int dl_id = dl_add(url, dir, NULL, conns == DL_CONNS_AUTO ? DL_CONNS_AUTO : (conns > 0 ? conns : RD_CONNS), 1, NULL, err, errn);
    memset(url, 0, LINK_MAX);
    free(url);
    if (!dl_id) return 0;
    pthread_mutex_lock(&g_lock);
    j = find_job(id);
    if (j) {
        memset(j->password, 0, sizeof(j->password));
        j->link[0] = 0;
        j->orig_link[0] = 0;
        j->used = 0;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    log_line("realdebrid %d: moved to direct download %d", id, dl_id);
    return 1;
}

int rd_switch_torbox(int id, char *err, size_t errn)
{
    char *url = malloc(LINK_MAX);
    char dir[FS_PATH_MAX];
    int conns = 0;
    if (!url) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    rd_job_t *j = find_job(id);
    int ok = j && j->web && j->state == J_FAILED && j->orig_link[0];
    if (ok) {
        snprintf(url, LINK_MAX, "%s", j->orig_link);
        snprintf(dir, sizeof(dir), "%s", j->dir);
        conns = j->conns;
    } else {
        snprintf(err, errn, "this link cannot be moved to TorBox");
    }
    pthread_mutex_unlock(&g_lock);
    if (!ok) {
        free(url);
        return 0;
    }
    int tid = tb_add_switched(url, dir, conns, NULL, err, errn);
    memset(url, 0, LINK_MAX);
    free(url);
    if (!tid) return 0;
    pthread_mutex_lock(&g_lock);
    j = find_job(id);
    if (j) {
        memset(j->password, 0, sizeof(j->password));
        j->link[0] = 0;
        j->orig_link[0] = 0;
        j->used = 0;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    log_line("realdebrid %d: switched to TorBox job %d", id, tid);
    return 1;
}

int rd_remove(int id)
{
    pthread_mutex_lock(&g_lock);
    rd_job_t *j = find_job(id);
    if (j) {
        memset(j->password, 0, sizeof(j->password));
        j->link[0] = 0;
        j->orig_link[0] = 0;
        j->used = 0;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    if (j) log_line("realdebrid %d: removed from the list", id);
    return j != NULL;
}

int rd_is_active(void)
{
    int active = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_JOBS && !active; i++)
        active = g_job[i].used && (g_job[i].state == J_ADDING || g_job[i].state == J_WAITING);
    pthread_mutex_unlock(&g_lock);
    return active;
}

void rd_json(jb_t *b)
{
    char tb_chk[8];
    int has_tb = settings_torbox_key(tb_chk, sizeof(tb_chk));
    pthread_mutex_lock(&g_lock);
    jb_printf(b, "\"realdebrid\":[");
    int first = 1;
    for (int i = 0; i < MAX_JOBS; i++) {
        const rd_job_t *j = &g_job[i];
        if (!j->used) continue;
        char host[96] = "";
        if (j->web) host_of(j->orig_link[0] ? j->orig_link : j->link, host, sizeof(host));
        jb_printf(b, "%s{\"id\":%d,\"name\":", first ? "" : ",", j->id);
        jb_str(b, j->name);
        jb_printf(b, ",\"state\":\"%s\",\"progress\":%.3f,\"size\":%lld,\"speed\":%lld,\"web\":%s,\"seeds\":%d,\"host\":",
                  k_state[j->state], j->progress, j->size, j->speed,
                  j->web ? "true" : "false", j->seeds);
        jb_str(b, host);
        jb_printf(b, ",\"finalizing\":%s,\"managed\":%s,\"need_password\":%s,\"can_direct\":%s,\"can_switch_tb\":%s,\"rd_state\":",
                  j->finalizing ? "true" : "false",
                  j->managed ? "true" : "false",
                  j->need_password ? "true" : "false",
                  (j->web && j->state == J_FAILED && j->orig_link[0]) ? "true" : "false",
                  (has_tb && j->web && j->state == J_FAILED && j->orig_link[0]) ? "true" : "false");
        jb_str(b, j->rd_state);
        jb_printf(b, ",\"error\":");
        jb_str(b, j->error);
        jb_printf(b, ",\"files\":[");
        for (int k = 0; j->state == J_CHOOSE && k < j->nfile; k++) {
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

int rd_library_json(jb_t *b, char *err, size_t errn)
{
    char chk[8];
    if (!settings_rd_token(chk, sizeof(chk))) {
        snprintf(err, errn, "Real-Debrid is not connected: sign in in the Real-Debrid box");
        return 0;
    }
    char *ans = malloc(ANSWER_MAX);
    rd_torrent_t *t = calloc(1, sizeof(*t));
    if (!ans || !t) {
        free(ans); free(t);
        snprintf(err, errn, "out of memory");
        return 0;
    }
    int status = 0, count = 0, first = 1;
    char err1[192] = "", err2[192] = "";
    jb_printf(b, "{\"ok\":true,\"items\":[");

    int ok1 = rd_call("GET", "/torrents?limit=40", NULL, NULL, NULL, 0, ans, ANSWER_MAX, &status, err1, sizeof(err1)) &&
              status >= 200 && status < 300;
    if (ok1) {
        const char *p = strchr(ans, '['), *item;
        while (p && count < 80 && (p = json_next(p, &item)) != NULL) {
            if (*item != '{' || !rd_parse_torrent(item, t) || !t->name[0]) continue;
            int ready = !strcmp(t->status, "downloaded") && t->nlinks > 0;
            jb_printf(b, "%s{\"id\":", first ? "" : ",");
            jb_str(b, t->id);
            jb_printf(b, ",\"kind\":\"torrent\",\"name\":");
            jb_str(b, t->name);
            jb_printf(b, ",\"state\":");
            jb_str(b, t->status);
            jb_printf(b, ",\"size\":%lld,\"progress\":%.3f,\"seeds\":%d,\"ready\":%s,\"files\":[]}",
                      t->size, t->progress, t->seeds, ready ? "true" : "false");
            first = 0;
            count++;
        }
    }

    int ok2 = rd_call("GET", "/downloads?limit=100", NULL, NULL, NULL, 0, ans, ANSWER_MAX, &status, err2, sizeof(err2)) &&
              status >= 200 && status < 300;
    if (ok2) {
        typedef struct {
            char id[64];
            char name[256];
            char link[1024];
            char host[64];
            long long size;
            int copies;
        } rd_dl_entry_t;
        rd_dl_entry_t *dls = calloc(64, sizeof(*dls));
        char *orig_link = calloc(1, LINK_MAX);
        int ndls = 0;
        if (dls && orig_link) {
            const char *p = strchr(ans, '['), *item;
            while (p && (p = json_next(p, &item)) != NULL) {
                char did[64] = "", fname[256] = "", host[64] = "";
                if (*item != '{') continue;
                json_str(item, "id", did, sizeof(did));
                json_str(item, "filename", fname, sizeof(fname));
                orig_link[0] = 0;
                json_str(item, "link", orig_link, LINK_MAX);
                json_str(item, "host", host, sizeof(host));
                if (!host[0] && orig_link[0]) host_of(orig_link, host, sizeof(host));
                long long fsz = json_num(item, "filesize", 0);
                if (!did[0] || !fname[0]) continue;
                int dup = -1;
                for (int k = 0; k < ndls; k++) {
                    if (orig_link[0] && dls[k].link[0]) {
                        if (!strcmp(dls[k].link, orig_link)) { dup = k; break; }
                    } else if (!orig_link[0] && !dls[k].link[0] &&
                               !strcmp(dls[k].name, fname) && dls[k].size == fsz) {
                        dup = k;
                        break;
                    }
                }
                if (dup >= 0) {
                    dls[dup].copies++;
                } else if (ndls < 64) {
                    snprintf(dls[ndls].id, sizeof(dls[ndls].id), "%s", did);
                    snprintf(dls[ndls].name, sizeof(dls[ndls].name), "%s", fname);
                    snprintf(dls[ndls].link, sizeof(dls[ndls].link), "%s", orig_link);
                    snprintf(dls[ndls].host, sizeof(dls[ndls].host), "%s", host);
                    dls[ndls].size = fsz;
                    dls[ndls].copies = 1;
                    ndls++;
                }
            }
            for (int k = 0; k < ndls && count < 80; k++) {
                jb_printf(b, "%s{\"id\":", first ? "" : ",");
                jb_str(b, dls[k].id);
                jb_printf(b, ",\"kind\":\"download\",\"name\":");
                jb_str(b, dls[k].name);
                jb_printf(b, ",\"host\":");
                jb_str(b, dls[k].host);
                jb_printf(b, ",\"state\":\"downloaded\",\"size\":%lld,\"progress\":1.0,\"copies\":%d,\"ready\":true,\"files\":[]}",
                          dls[k].size, dls[k].copies);
                first = 0;
                count++;
            }
        }
        free(orig_link);
        free(dls);
    }

    jb_printf(b, "]}");
    free(ans); free(t);
    if (!ok1 && !ok2) {
        snprintf(err, errn, "%s", err1[0] ? err1 : err2[0] ? err2 : "Real-Debrid did not answer");
        return 0;
    }
    log_line("realdebrid: library listed %d item(s)", count);
    return 1;
}

int rd_library_download(const char *kind, const char *item_id, const char *dir, int conns, int stream_mode, char *err, size_t errn)
{
    char resolved[FS_PATH_MAX], chk[8];
    struct stat st;
    if (!kind || !item_id || !item_id[0]) {
        snprintf(err, errn, "kind and id are required");
        return 0;
    }
    if (!settings_rd_token(chk, sizeof(chk))) {
        snprintf(err, errn, "Real-Debrid is not connected");
        return 0;
    }
    if (!fs_resolve(dir, resolved, sizeof(resolved)) || stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode)) {
        snprintf(err, errn, "the folder is outside the allowed drives");
        return 0;
    }
    char *ans = malloc(ANSWER_MAX);
    if (!ans) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    int status = 0, added = 0;

    if (!strcmp(kind, "download")) {
        if (rd_call("GET", "/downloads?limit=50", NULL, NULL, NULL, 0, ans, ANSWER_MAX, &status, err, errn) &&
            status >= 200 && status < 300) {
            const char *p = strchr(ans, '['), *item;
            int found = 0;
            while (p && !found && (p = json_next(p, &item)) != NULL) {
                char did[64] = "";
                if (*item != '{' || !json_str(item, "id", did, sizeof(did)) || strcmp(did, item_id)) continue;
                found = 1;
                char *orig = malloc(LINK_MAX);
                if (orig && json_str(item, "link", orig, LINK_MAX) && orig[0]) {
                    int allow_sm = stream_mode == 0 ? 0 : (stream_mode == 1 ? 2 : 1);
                    added = queue_unrestricted_file(0, orig, NULL, resolved, conns, allow_sm, 0, 0, 0, err, errn) == 1 ? 1 : 0;
                } else {
                    snprintf(err, errn, "this item has no valid link");
                }
                free(orig);
            }
            if (!found) snprintf(err, errn, "item not found in Real-Debrid downloads");
        }
        free(ans);
        return added;
    }

    if (!strcmp(kind, "torrent")) {
        char path[128];
        rd_torrent_t *t = calloc(1, sizeof(*t));
        if (!t) {
            free(ans);
            snprintf(err, errn, "out of memory");
            return 0;
        }
        snprintf(path, sizeof(path), "/torrents/info/%s", item_id);
        int ok = rd_call("GET", path, NULL, NULL, NULL, 0, ans, ANSWER_MAX, &status, err, errn) &&
                 status >= 200 && status < 300 && rd_parse_torrent(object_of(ans), t);
        if (ok && !strcmp(t->status, "downloaded") && t->nlinks > 0) {
            for (int i = 0; i < t->nlinks; i++) {
                char qerr[192] = "";
                int allow_sm = (t->nlinks == 1) ? (stream_mode == 0 ? 0 : (stream_mode == 1 ? 2 : 1)) : 0;
                if (queue_unrestricted_file(0, t->links[i], NULL, resolved, conns, allow_sm, 1, t->seeds, 0, qerr, sizeof(qerr)) == 1)
                    added++;
                else if (!err[0])
                    snprintf(err, errn, "%s", qerr);
            }
        } else if (ok) {
            snprintf(err, errn, "this torrent is not ready in Real-Debrid yet");
        }
        free(t);
        free(ans);
        return added;
    }

    free(ans);
    snprintf(err, errn, "unknown item kind");
    return 0;
}

static int rd_id_ok(const char *s)
{
    size_t len = s ? strlen(s) : 0;
    if (!len || len >= 64) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isalnum(c) && c != '-' && c != '_') return 0;
    }
    return 1;
}

int rd_library_delete(const char *kind, const char *item_id, char *err, size_t errn)
{
    char chk[8], path[128];
    if (!kind || !rd_id_ok(item_id) || (strcmp(kind, "torrent") && strcmp(kind, "download"))) {
        snprintf(err, errn, "kind and id are required");
        return 0;
    }
    if (!settings_rd_token(chk, sizeof(chk))) {
        snprintf(err, errn, "Real-Debrid is not connected: sign in in the Real-Debrid box");
        return 0;
    }
    if (!strcmp(kind, "torrent")) {
        char *ans = malloc(SMALL_MAX);
        if (!ans) {
            snprintf(err, errn, "out of memory");
            return 0;
        }
        int status = 0;
        snprintf(path, sizeof(path), "/torrents/delete/%s", item_id);
        int answered = rd_call("DELETE", path, NULL, NULL, NULL, 0, ans, SMALL_MAX, &status, err, errn);
        int ok = answered && status >= 200 && status < 300;
        if (!ok && answered) rd_parse_error(ans, status, err, errn, NULL);
        free(ans);
        if (ok) log_line("realdebrid: deleted library torrent %s", item_id);
        return ok;
    }

    char *ans = malloc(ANSWER_MAX);
    char (*ids)[64] = calloc(64, sizeof(*ids));
    char *target_link = calloc(1, LINK_MAX);
    char *cur_link = calloc(1, LINK_MAX);
    if (!ans || !ids || !target_link || !cur_link) {
        free(ans); free(ids); free(target_link); free(cur_link);
        snprintf(err, errn, "out of memory");
        return 0;
    }
    int nids = 0;
    snprintf(ids[nids++], sizeof(ids[0]), "%s", item_id);
    int status = 0;
    char lerr[192] = "";
    if (rd_call("GET", "/downloads?limit=100", NULL, NULL, NULL, 0, ans, ANSWER_MAX, &status, lerr, sizeof(lerr)) &&
        status >= 200 && status < 300) {
        const char *p = strchr(ans, '['), *item;
        while (p && (p = json_next(p, &item)) != NULL) {
            char did[64] = "";
            if (*item != '{' || !json_str(item, "id", did, sizeof(did)) || strcmp(did, item_id)) continue;
            json_str(item, "link", target_link, LINK_MAX);
            break;
        }
        if (target_link[0]) {
            p = strchr(ans, '[');
            while (p && nids < 64 && (p = json_next(p, &item)) != NULL) {
                char did[64] = "";
                if (*item != '{' || !json_str(item, "id", did, sizeof(did)) || !rd_id_ok(did)) continue;
                cur_link[0] = 0;
                if (!json_str(item, "link", cur_link, LINK_MAX) || strcmp(cur_link, target_link) != 0) continue;
                int seen = 0;
                for (int k = 0; k < nids; k++)
                    if (!strcmp(ids[k], did)) { seen = 1; break; }
                if (!seen) snprintf(ids[nids++], sizeof(ids[0]), "%s", did);
            }
        }
    }
    int deleted = 0;
    char *del_ans = malloc(SMALL_MAX);
    if (!del_ans) {
        free(ans); free(ids); free(target_link); free(cur_link);
        snprintf(err, errn, "out of memory");
        return 0;
    }
    for (int k = 0; k < nids; k++) {
        char derr[192] = "";
        int dstatus = 0;
        snprintf(path, sizeof(path), "/downloads/delete/%s", ids[k]);
        int answered = rd_call("DELETE", path, NULL, NULL, NULL, 0, del_ans, SMALL_MAX, &dstatus, derr, sizeof(derr));
        if (answered && dstatus >= 200 && dstatus < 300) {
            deleted++;
        } else {
            if (answered) rd_parse_error(del_ans, dstatus, derr, sizeof(derr), NULL);
            if (k == 0 && derr[0]) snprintf(err, errn, "%s", derr);
        }
    }
    free(del_ans);
    free(ans); free(ids); free(target_link); free(cur_link);
    if (deleted > 0) log_line("realdebrid: deleted library download %s (%d copy/copies)", item_id, deleted);
    return deleted > 0;
}

int rd_last_route(char *orig_host, size_t on, char *dl_host, size_t dn, int *chunks, int *is_cloud)
{
    pthread_mutex_lock(&g_lock);
    int ok = g_last_route_ok;
    if (ok) {
        if (orig_host && on) snprintf(orig_host, on, "%s", g_last_orig_host);
        if (dl_host && dn) snprintf(dl_host, dn, "%s", g_last_dl_host);
        if (chunks) *chunks = g_last_chunks;
        if (is_cloud) *is_cloud = g_last_is_cloud;
    }
    pthread_mutex_unlock(&g_lock);
    return ok;
}

void rd_info_json(jb_t *b)
{
    pthread_mutex_lock(&g_lock);
    jb_printf(b, "\"rd_info\":{\"cdn\":");
    jb_str(b, g_rd_cdn);
    jb_printf(b, ",\"port\":");
    jb_str(b, g_rd_port);
    jb_printf(b, "}");
    pthread_mutex_unlock(&g_lock);
}

int rd_file_link(const char *url, char *out, size_t n, char *err, size_t errn)
{
    if (!url || strncmp(url, RD_SENTINEL, strlen(RD_SENTINEL))) return 0;
    const char *enc = url + strlen(RD_SENTINEL);
    char *orig = malloc(LINK_MAX);
    if (!orig) {
        snprintf(err, errn, "out of memory");
        return -1;
    }
    url_decode(enc, orig, LINK_MAX);
    char *amp = strchr(orig, '&');
    if (amp && strncmp(amp + 1, "rd_sentinel_end", 15) == 0) *amp = 0;
    int ok = rd_unrestrict(orig, NULL, out, n, NULL, 0, NULL, NULL, err, errn);
    free(orig);
    if (ok) {
        char h[128] = "";
        host_of(out, h, sizeof(h));
        log_line("realdebrid: unrestricted link given (%s)", h[0] ? h : "cdn");
        return 1;
    }
    return -1;
}

/* ---------- live hoster status cache ---------- */
#define RD_H_UP_MAX   420
#define RD_H_DOWN_MAX 192
#define RD_H_TTL_MS   (30LL * 60 * 1000)

static pthread_mutex_t g_hlock = PTHREAD_MUTEX_INITIALIZER;
static char g_h_up[RD_H_UP_MAX][64], g_h_down[RD_H_DOWN_MAX][64];
static int g_h_nup, g_h_ndown;
static long long g_h_fetched;

static int rd_h_has(char list[][64], int count, const char *dom)
{
    for (int i = 0; i < count; i++)
        if (!strcmp(list[i], dom)) return 1;
    return 0;
}

static void rd_h_add_uniq(char list[][64], int *count, int max, const char *dom)
{
    char low[64];
    size_t len = dom ? strlen(dom) : 0;
    if (!len || len >= sizeof(low)) return;
    for (size_t i = 0; i < len; i++) low[i] = (char)tolower((unsigned char)dom[i]);
    low[len] = 0;
    if (!strncmp(low, "www.", 4)) memmove(low, low + 4, strlen(low + 4) + 1);
    if (rd_h_has(list, *count, low)) return;
    if (*count < max) snprintf(list[(*count)++], 64, "%s", low);
}

static const char *skip_json_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static const char *skip_json_str(const char *p)
{
    if (*p != '"') return p;
    p++;
    while (*p) {
        if (*p == '\\' && p[1]) { p += 2; continue; }
        if (*p == '"') return p + 1;
        p++;
    }
    return p;
}

static const char *skip_json_val(const char *p)
{
    p = skip_json_ws(p);
    if (*p == '"') return skip_json_str(p);
    if (*p == '{' || *p == '[') {
        int depth = 1;
        p++;
        while (*p && depth > 0) {
            if (*p == '"') { p = skip_json_str(p); continue; }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') depth--;
            p++;
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']') p++;
    return p;
}

void rd_hosters_json(jb_t *b, int force_refresh)
{
    char chk[8];
    if (!settings_rd_token(chk, sizeof(chk))) {
        jb_printf(b, "{\"live\":false,\"up\":[],\"down\":[]}");
        return;
    }
    pthread_mutex_lock(&g_hlock);
    long long now = now_ms();
    int stale = force_refresh || !g_h_fetched || (now - g_h_fetched > RD_H_TTL_MS);
    if (stale) {
        char *ans = malloc(ANSWER_MAX);
        if (ans) {
            int status = 0, got_any = 0;
            char err[192] = "";
            int new_up = 0, new_down = 0;
            if (rd_call("GET", "/hosts/status", NULL, NULL, NULL, 0, ans, ANSWER_MAX, &status, err, sizeof(err)) &&
                status >= 200 && status < 300) {
                g_h_nup = 0;
                g_h_ndown = 0;
                const char *p = skip_json_ws(ans);
                if (*p == '{') {
                    p = skip_json_ws(p + 1);
                    while (*p && *p != '}') {
                        char dom[64] = "";
                        if (*p != '"') break;
                        json_str_at(p, dom, sizeof(dom));
                        p = skip_json_ws(skip_json_str(p));
                        if (*p != ':') break;
                        p = skip_json_ws(p + 1);
                        if (*p == '{' && dom[0]) {
                            int sup = (int)json_num(p, "supported", 1);
                            char st[32] = "";
                            json_str(p, "status", st, sizeof(st));
                            if (sup != 0 && !strcasecmp(st, "up"))
                                rd_h_add_uniq(g_h_up, &g_h_nup, RD_H_UP_MAX, dom);
                            else if (!strcasecmp(st, "down"))
                                rd_h_add_uniq(g_h_down, &g_h_ndown, RD_H_DOWN_MAX, dom);
                            got_any = 1;
                        }
                        p = skip_json_ws(skip_json_val(p));
                        if (*p == ',') p = skip_json_ws(p + 1);
                    }
                }
                new_up = g_h_nup;
                new_down = g_h_ndown;
            }
            if (rd_call("GET", "/hosts/domains", NULL, NULL, NULL, 0, ans, ANSWER_MAX, &status, err, sizeof(err)) &&
                status >= 200 && status < 300) {
                const char *p = strchr(ans, '['), *item = NULL;
                if (!got_any) { g_h_nup = 0; g_h_ndown = 0; }
                while (p && (p = json_next(p, &item)) != NULL) {
                    char dom[64] = "", low[64];
                    if (!json_str_at(item, dom, sizeof(dom)) || !dom[0] || strlen(dom) >= sizeof(low)) continue;
                    size_t len = strlen(dom);
                    for (size_t i = 0; i < len; i++) low[i] = (char)tolower((unsigned char)dom[i]);
                    low[len] = 0;
                    if (!strncmp(low, "www.", 4)) memmove(low, low + 4, strlen(low + 4) + 1);
                    if (!rd_h_has(g_h_down, g_h_ndown, low))
                        rd_h_add_uniq(g_h_up, &g_h_nup, RD_H_UP_MAX, low);
                }
                got_any = 1;
                new_up = g_h_nup;
                new_down = g_h_ndown;
            }
            if (got_any) {
                g_h_fetched = now;
                log_line("realdebrid: hosters refreshed (%d up, %d down)", new_up, new_down);
            }
            free(ans);
        }
    }
    jb_printf(b, "{\"live\":%s,\"up\":[", g_h_fetched ? "true" : "false");
    for (int i = 0; i < g_h_nup; i++) {
        if (i) jb_printf(b, ",");
        jb_str(b, g_h_up[i]);
    }
    jb_printf(b, "],\"down\":[");
    for (int i = 0; i < g_h_ndown; i++) {
        if (i) jb_printf(b, ",");
        jb_str(b, g_h_down[i]);
    }
    jb_printf(b, "]}");
    pthread_mutex_unlock(&g_hlock);
}

int rd_resolve_direct(const char *link, const char *password, char *out_url, size_t un, long long *out_size,
                      char *err, size_t errn)
{
    if (!link || !link[0]) {
        snprintf(err, errn, "empty link");
        return 0;
    }
    if (!settings_rd_licensed()) {
        snprintf(err, errn, "Real-Debrid is not connected");
        return 0;
    }
    int err_code = 0;
    char raw_name[256] = "";
    return rd_unrestrict(link, password, out_url, un, raw_name, sizeof(raw_name), out_size, &err_code, err, errn);
}

int rd_get_status(int id, char *state_out, size_t sn, int *dl_id_out, int *stream_out, char *err_out, size_t en)
{
    if (dl_id_out) *dl_id_out = 0;
    if (stream_out) *stream_out = 0;
    if (err_out && en) err_out[0] = 0;
    if (id <= 0) return 0;
    pthread_mutex_lock(&g_lock);
    rd_job_t *j = find_job(id);
    if (j) {
        if (state_out && sn) snprintf(state_out, sn, "%s", k_state[j->state]);
        if (err_out && en && j->state == J_FAILED) snprintf(err_out, en, "%s", j->error);
        pthread_mutex_unlock(&g_lock);
        return 1;
    }
    for (int i = 0; i < MAX_HANDOFF; i++) {
        if (g_handoff[i].id == id) {
            if (state_out && sn) snprintf(state_out, sn, "handed_off");
            if (dl_id_out) *dl_id_out = g_handoff[i].dl_id;
            if (stream_out) *stream_out = g_handoff[i].used_stream;
            pthread_mutex_unlock(&g_lock);
            return 1;
        }
    }
    pthread_mutex_unlock(&g_lock);
    return 0;
}
