#include "torbox.h"
#include "md5.h"
#include "realdebrid.h"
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

/* TorBox downloads the torrent, or the file of a site's link, on its servers; the files then come from
 * TorBox over HTTPS, with the usual engine. Only api.torbox.app and the file links it gives are asked, with the user's key. */

#define TB_API      "https://api.torbox.app/v1/api"
/* Start TorBox at 8 connections (scaling up to 16 in auto mode) with fast backoff on 429/503 refusals. */
#define TB_CONNS    8
#define MAX_JOBS    64           /* a game in many parts has them all here at once */
#ifdef __PROSPERO__
#define LIMIT_MS    60000        /* before asking a TorBox that said it is too much */
#else
#define LIMIT_MS    1000
#endif
#define MAGNET_MAX  4096
#define POLL_MS     5000
#define RETRY_MS    10000
#define MAX_TRIES   3            /* times a new torrent is sent when TorBox does not answer */
#define ANSWER_MAX  (256 * 1024) /* the list of a torrent with its files */
#define SMALL_MAX   (16 * 1024)
#define BOUNDARY    "relay-ps5-torbox-form"

enum { J_ADDING, J_WAITING, J_CHOOSE, J_FAILED };
static const char *const k_state[] = { "adding", "waiting", "choose", "failed" };

typedef struct {
    int used, id, state, torrent_id, tries, conns;
    int stream_mode;             /* -1 = follow setting, 0 = disk download, 1 = direct stream */
    int managed;                 /* 1 when orchestrated by Easy Setup */
    int held_back;               /* 1 when part of a set (grab.c): waits for tb_pick once it is ready */
    int verdict;                 /* TB_*: why it failed */
    int limited;                 /* 1 while TorBox asks to wait */
    int not_found;               /* consecutive 404/missing polls right after create */
    int web;                     /* a site's link (TorBox's web downloads), not a magnet link */
    int no_switch;               /* 1 when switched from Real-Debrid (prevents loops) */
    int need_password;           /* 1 when TorBox asked for a password for this web link */
    int finalizing, wait_cache;  /* 1 while waiting for TorBox's CDN link after 100% */
    int notified_proc;           /* 1 once UI_TB_PROCESSING notification was shown */
    char tb_state[32];
    char hash[64], name[256], dir[FS_PATH_MAX], link[MAGNET_MAX], orig_link[MAGNET_MAX], password[256], error[192];
    double progress;
    long long size, speed, next;
    int seeds, peers;
    tb_file_t file[TB_MAX_FILES];
    int nfile;
} job_t;

enum { A_IDLE, A_WAITING, A_DONE, A_FAILED };
static const char *const k_auth_state[] = { "idle", "waiting", "done", "failed" };

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static job_t g_job[MAX_JOBS];

typedef struct {
    int id, dl_id, used_stream;
} tb_handoff_t;
#define MAX_HANDOFF 32
static tb_handoff_t g_handoff[MAX_HANDOFF];
static int g_handoff_pos;

static void record_handoff(int job_id, int dl_id, int used_stream)
{
    if (job_id <= 0) return;
    pthread_mutex_lock(&g_lock);
    tb_handoff_t *h = &g_handoff[g_handoff_pos++ % MAX_HANDOFF];
    h->id = job_id;
    h->dl_id = dl_id;
    h->used_stream = used_stream;
    pthread_mutex_unlock(&g_lock);
}
static struct {
    int state, interval;
    char device_code[128], code[32], url[384], friendly[128], error[192];
    long long next, until, ended;
} g_auth;
static int g_next_id = 1;
static char g_file[FS_PATH_MAX + 16];
static volatile int g_running;
static pthread_t g_thread;
static int g_insecure;           /* TorBox's certificate was not trusted once: it is no longer checked */

/* ---------- reading TorBox's answers ---------- */

static int has_ci(const char *hay, const char *needle);

static const char *object_of(const char *json)
{
    return json ? strchr(json, '{') : NULL;
}

int tb_parse_answer(const char *json, int status, const char **data, char *err, size_t errn)
{
    char code[64] = "", detail[160] = "";
    const char *obj = object_of(json);
    *data = NULL;
    if (obj && json_bool(obj, "success", 0) && status >= 200 && status < 300) {
        *data = json_get(obj, "data");
        return 1;
    }
    if (obj) {
        json_str(obj, "error", code, sizeof(code));
        json_str(obj, "detail", detail, sizeof(detail));
    }
    if (detail[0] && code[0]) snprintf(err, errn, "TorBox: %s (%s)", detail, code);
    else if (detail[0] || code[0]) snprintf(err, errn, "TorBox: %s", detail[0] ? detail : code);
    else snprintf(err, errn, "TorBox answered HTTP %d", status);
    return 0;
}

int tb_verdict(const char *json, int status)
{
    char code[64] = "";
    const char *obj = object_of(json);
    if (obj) json_str(obj, "error", code, sizeof(code));
    if (has_ci(code, "monthly") || has_ci(code, "auth") || has_ci(code, "token") || has_ci(code, "plan") || has_ci(code, "key") ||
        (!code[0] && (status == 401 || status == 403))) return TB_STOP;
    if (has_ci(code, "limit") || has_ci(code, "cooldown") || status == 429 || (!code[0] && status <= 0)) return TB_WAIT;
    return status >= 500 ? TB_RETRY : TB_NEXT;
}

int tb_parse_created(const char *json, int status, int *torrent_id, char *hash, size_t hn, char *err, size_t errn)
{
    const char *data;
    *torrent_id = 0;
    hash[0] = 0;
    if (!tb_parse_answer(json, status, &data, err, errn)) return 0;
    if (data && *data == '{') {
        *torrent_id = (int)json_num(data, "torrent_id", 0);
        if (*torrent_id <= 0) *torrent_id = (int)json_num(data, "webdownload_id", 0);
        json_str(data, "hash", hash, hn);
    }
    if (*torrent_id <= 0 && !hash[0]) {
        snprintf(err, errn, "TorBox did not say which torrent it is");
        return 0;
    }
    return 1;
}

static double number_of(const char *obj, const char *key)
{
    const char *p = json_get(obj, key);
    return p ? strtod(p, NULL) : 0;
}

int tb_parse_torrent(const char *obj, tb_torrent_t *t)
{
    const char *p, *item;
    memset(t, 0, sizeof(*t));
    if (!obj || *obj != '{') return 0;
    t->id = (int)json_num(obj, "id", 0);
    json_str(obj, "hash", t->hash, sizeof(t->hash));
    json_str(obj, "name", t->name, sizeof(t->name));
    json_str(obj, "download_state", t->state, sizeof(t->state));
    json_str(obj, "error", t->error, sizeof(t->error));
    t->progress = number_of(obj, "progress");
    t->size = json_num(obj, "size", 0);
    t->speed = json_num(obj, "download_speed", 0);
    t->finished = json_bool(obj, "download_finished", 0);
    t->present = json_bool(obj, "download_present", 0);
    t->seeds = (int)json_num(obj, "seeds", 0);
    t->peers = (int)json_num(obj, "peers", 0);
    /* files is null until the download has finished */
    p = json_get(obj, "files");
    if (p && *p != '[') p = NULL;
    while (p && t->nfile < TB_MAX_FILES && (p = json_next(p, &item)) != NULL) {
        tb_file_t *f = &t->file[t->nfile];
        char name[512];
        if (*item != '{') continue;
        f->id = (int)json_num(item, "id", -1);
        f->size = json_num(item, "size", 0);
        if (!json_str(item, "short_name", name, sizeof(name)) || !name[0]) json_str(item, "name", name, sizeof(name));
        const char *slash = strrchr(name, '/');
        snprintf(f->name, sizeof(f->name), "%s", slash ? slash + 1 : name);
        if (f->id >= 0 && f->name[0]) t->nfile++;
    }
    return t->id > 0;
}

int tb_parse_link(const char *json, int status, char *out, size_t n, char *err, size_t errn)
{
    const char *data;
    out[0] = 0;
    if (!tb_parse_answer(json, status, &data, err, errn)) return 0;
    if (!data || !json_str_at(data, out, n) || (strncmp(out, "https://", 8) && strncmp(out, "http://", 7))) {
        out[0] = 0;
        snprintf(err, errn, "TorBox gave no link for the file");
        return 0;
    }
    return 1;
}

static int key_ok(const char *key);

int tb_parse_device_start(const char *json, int status, tb_device_t *out, char *err, size_t errn)
{
    const char *data;
    memset(out, 0, sizeof(*out));
    if (!tb_parse_answer(json, status, &data, err, errn)) return 0;
    if (!data || *data != '{') {
        snprintf(err, errn, "TorBox did not give a device code");
        return 0;
    }
    json_str(data, "device_code", out->device_code, sizeof(out->device_code));
    json_str(data, "code", out->code, sizeof(out->code));
    if (!json_str(data, "verification_url_complete", out->url, sizeof(out->url)) || !out->url[0])
        json_str(data, "verification_url", out->url, sizeof(out->url));
    if (!json_str(data, "friendly_verification_url", out->friendly, sizeof(out->friendly)) || !out->friendly[0])
        snprintf(out->friendly, sizeof(out->friendly), "https://tor.box/link");
    out->interval = (int)json_num(data, "interval", 5);
    if (out->interval < 3) out->interval = 3;
    if (out->interval > 30) out->interval = 30;
    out->expires_in = (int)json_num(data, "expires_in", 600);
    if (out->expires_in < 60) out->expires_in = 60;
    if (out->expires_in > 1800) out->expires_in = 1800;
    if (!out->device_code[0] || !out->code[0]) {
        snprintf(err, errn, "TorBox did not give a device code");
        return 0;
    }
    if (!out->url[0]) snprintf(out->url, sizeof(out->url), "%s", out->friendly);
    return 1;
}

int tb_parse_device_token(const char *json, int status, char *token, size_t tn, int *pending, char *err, size_t errn)
{
    const char *data;
    *pending = 0;
    token[0] = 0;
    if (tb_parse_answer(json, status, &data, err, errn)) {
        if (data && *data == '{') json_str(data, "access_token", token, tn);
        else if (data && *data == '"') json_str_at(data, token, tn);
        if (key_ok(token)) return 1;
        token[0] = 0;
        snprintf(err, errn, "TorBox did not return a valid API key");
        return 0;
    }
    const char *obj = object_of(json);
    char code[64] = "";
    if (obj) json_str(obj, "error", code, sizeof(code));
    if (!strcmp(code, "DEVICE_CODE_NOT_USED") || !strcmp(code, "AUTHORIZATION_PENDING") || !strcmp(code, "SLOW_DOWN")) {
        *pending = 1;
        err[0] = 0;
    }
    return 0;
}

/* ---------- magnet links ---------- */

int tb_magnet_ok(const char *m)
{
    size_t len = strlen(m);
    if (len < 20 || len >= MAGNET_MAX || strncasecmp(m, "magnet:?", 8)) return 0;
    for (size_t i = 0; i < len; i++)
        if ((unsigned char)m[i] <= ' ' || m[i] == 127) return 0;
    for (const char *p = m + 7; (p = strchr(p, 'x')) != NULL; p++)
        if ((p[-1] == '?' || p[-1] == '&') && (!strncasecmp(p, "xt=urn:btih:", 12) || !strncasecmp(p, "xt=urn:btmh:", 12))) return 1;
    return 0;
}

static int hexval(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

int tb_magnet_name(const char *m, char *out, size_t n)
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

int tb_web_link_ok(const char *link)
{
    size_t len = strlen(link);
    if (len < 10 || len >= MAGNET_MAX || (strncasecmp(link, "https://", 8) && strncasecmp(link, "http://", 7))) return 0;
    for (size_t i = 0; i < len; i++)
        if ((unsigned char)link[i] <= ' ' || link[i] == 127) return 0;
    return 1;
}

static int has_ci(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    if (!hay || !n) return 0;
    for (; *hay; hay++)
        if (!strncasecmp(hay, needle, n)) return 1;
    return 0;
}

void tb_normalize_web_link(const char *in, char *out, size_t n)
{
    static const struct {
        const char *alias, *canon;
    } k_mirrors[] = {
        { "vik1ngf1le.online", "vikingfile.com" },
        { "vik1ngfile.online", "vikingfile.com" },
        { "vik1ngf1le.site",   "vikingfile.com" },
        { "vik1ngfile.site",   "vikingfile.com" },
        { "vikingf1le.us.to",  "vikingfile.com" },
        { "vik1ngf1le.us.to",  "vikingfile.com" },
        { "vikingfile.com",    "vikingfile.com" },
        { "alterupload.com",   "1fichier.com" },
        { "desfichiers.com",   "1fichier.com" },
        { "desfichiers.net",   "1fichier.com" },
        { "dfichiers.com",     "1fichier.com" },
        { "cjoint.net",        "1fichier.com" },
        { "mesfichiers.org",   "1fichier.com" },
        { "piecejointe.net",   "1fichier.com" },
        { "pjointe.com",       "1fichier.com" },
        { "tenvoi.com",        "1fichier.com" },
        { "dl4free.com",       "1fichier.com" },
        { "megadl.fr",         "1fichier.com" },
        { "1fichier.com",      "1fichier.com" },
        { "pixeldrain.net",    "pixeldrain.com" },
        { "pixeldrain.dev",    "pixeldrain.com" },
        { "bzzhr.to",          "buzzheavier.com" },
        { "bzzhr.co",          "buzzheavier.com" },
    };
    const char *s = !strncasecmp(in, "https://", 8) ? in + 8 : !strncasecmp(in, "http://", 7) ? in + 7 : NULL;
    if (!s) {
        snprintf(out, n, "%s", in);
        return;
    }
    if (!strncasecmp(s, "www.", 4)) s += 4;
    size_t hlen = strcspn(s, "/?#");
    char host[128];
    if (hlen > 0 && hlen < sizeof(host)) {
        for (size_t i = 0; i < hlen; i++) host[i] = (char)tolower((unsigned char)s[i]);
        host[hlen] = 0;
        for (size_t i = 0; i < sizeof(k_mirrors) / sizeof(k_mirrors[0]); i++) {
            if (!strcmp(host, k_mirrors[i].alias)) {
                const char *rest = s + hlen;
                snprintf(out, n, "https://%s%s", k_mirrors[i].canon, rest);
                return;
            }
        }
    }
    snprintf(out, n, "%s", in);
}

/* The host of a link, for its name until TorBox gives one */
static void host_of(const char *link, char *out, size_t n)
{
    const char *h = strstr(link, "://");
    h = h ? h + 3 : link;
    snprintf(out, n, "%.*s", (int)strcspn(h, "/?#:"), h);
}

/* ---------- talking to TorBox ---------- */

static const char *api_base(void)
{
#ifdef __PROSPERO__
    return TB_API;
#else
    /* The mock server on a PC */
    const char *e = getenv("RELAY_PS5_TORBOX");
    return e && e[0] ? e : TB_API;
#endif
}

/* path is the API's, after /v1/api. A certificate TorBox's is not trusted with goes on unchecked, as
 * downloads do by default, and is said in the log. */
static int call(const char *method, const char *path, const char *key, const char *type, const char *body, size_t body_len,
                char *out, size_t n, int *status, char *err, size_t errn)
{
    char url[HTTP_URL_MAX], auth[SETTINGS_KEY_MAX + 16] = "";
    snprintf(url, sizeof(url), "%s%s", api_base(), path);
    if (key && key[0]) snprintf(auth, sizeof(auth), "Bearer %s", key);
    int insecure = __atomic_load_n(&g_insecure, __ATOMIC_RELAXED);
    int ok = http_call(method, url, insecure, auth, type, body, body_len, out, n, status, err, errn);
    if (!ok && !insecure && strstr(err, "certificate")) {
        log_line("torbox: the certificate of the API was not trusted (%s); going on without checking it", err);
        __atomic_store_n(&g_insecure, 1, __ATOMIC_RELAXED);
        ok = http_call(method, url, 1, auth, type, body, body_len, out, n, status, err, errn);
    }
    if (!ok) log_line("torbox: %s %.*s: %s", method, (int)strcspn(path, "?"), path, err);
    return ok;
}

static int key_ok(const char *key)
{
    size_t len = strlen(key);
    if (len < 8 || len >= SETTINGS_KEY_MAX) return 0;
    for (size_t i = 0; i < len; i++)
        if (!isalnum((unsigned char)key[i]) && key[i] != '-' && key[i] != '_') return 0;
    return 1;
}

int tb_check_key(const char *key, char *err, size_t errn)
{
    const char *data;
    int status = 0;
    if (!key_ok(key)) {
        snprintf(err, errn, "this is not a TorBox key: it is in the TorBox settings, under API key");
        return 0;
    }
    char *out = malloc(SMALL_MAX);
    if (!out) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    int ok = call("GET", "/user/me", key, NULL, NULL, 0, out, SMALL_MAX, &status, err, errn) &&
             tb_parse_answer(out, status, &data, err, errn);
    if (ok && data && *data == '{') {
        int sub = json_bool(data, "is_subscribed", 0);
        int plan = (int)json_num(data, "plan", 0);
        int licensed = (sub || plan > 0) ? 1 : 0;
        const char *plan_name = plan == 1 ? "Essential" : plan == 2 ? "Pro" : plan == 3 ? "Standard" : (licensed ? "Premium" : "Free");
        int days = 0, yy = 0, mm = 0, dd = 0;
        char exp[48] = "";
        if (json_str(data, "premium_expires_at", exp, sizeof(exp)) &&
            sscanf(exp, "%d-%d-%d", &yy, &mm, &dd) == 3 &&
            yy >= 2020 && mm >= 1 && mm <= 12 && dd >= 1 && dd <= 31) {
            struct tm tm;
            memset(&tm, 0, sizeof(tm));
            tm.tm_year = yy - 1900;
            tm.tm_mon = mm - 1;
            tm.tm_mday = dd;
            time_t exp_t = mktime(&tm);
            long long diff = (long long)exp_t - (long long)time(NULL);
            if (diff > 0) days = (int)((diff + 86399) / 86400);
        }
        settings_set_torbox_info(licensed, plan_name, days);
        log_line("torbox: plan=%d (%s) is_subscribed=%d licensed=%d days=%d", plan, plan_name, sub, licensed, days);
    }
    if (!ok && (status == 401 || status == 403)) snprintf(err, errn, "TorBox did not accept this key");
    free(out);
    log_line("torbox: key %s (HTTP %d)", ok ? "accepted" : "not accepted", status);
    return ok;
}

int tb_is_not_cached(const char *json)
{
    const char *obj = object_of(json);
    char code[64] = "";
    return obj && json_str(obj, "error", code, sizeof(code)) && !strcmp(code, "DOWNLOAD_NOT_CACHED");
}

static int probe_ready_link(int web, int torrent_id, int file_id, const char *key, int *not_cached, char *err, size_t errn)
{
    char *ans = malloc(SMALL_MAX);
    char *link = malloc(HTTP_URL_MAX);
    char *path = malloc(512);
    int status = 0, answered = 0, ok = 0;
    *not_cached = 0;
    if (!ans || !link || !path) {
        free(ans);
        free(link);
        free(path);
        snprintf(err, errn, "out of memory");
        return 0;
    }
    snprintf(path, 512, "%s?%s=%d&file_id=%d&token=%s", web ? "/webdl/requestdl" : "/torrents/requestdl",
             web ? "web_id" : "torrent_id", torrent_id, file_id, key);
    answered = call("GET", path, NULL, NULL, NULL, 0, ans, SMALL_MAX, &status, err, errn);
    memset(path, 0, 512);
    ok = answered && tb_parse_link(ans, status, link, HTTP_URL_MAX, err, errn);
    if (!ok) *not_cached = !answered || status == 429 || status >= 500 || tb_is_not_cached(ans);
    memset(link, 0, HTTP_URL_MAX);
    free(ans);
    free(link);
    free(path);
    return ok;
}

int tb_file_link(const char *url, char *out, size_t n, char *err, size_t errn)
{
    char prefix[256], web[256], key[SETTINGS_KEY_MAX];
    char *path = malloc(HTTP_URL_MAX);
    char *ans = malloc(SMALL_MAX);
    int status = 0, ok = 0;
    snprintf(prefix, sizeof(prefix), "%s/torrents/requestdl?", api_base());
    snprintf(web, sizeof(web), "%s/webdl/requestdl?", api_base());
    if (strncmp(url, prefix, strlen(prefix)) && strncmp(url, web, strlen(web))) {
        free(path);
        free(ans);
        return 0;
    }
    if (!settings_torbox_key(key, sizeof(key))) {
        free(path);
        free(ans);
        snprintf(err, errn, "there is no TorBox key: save it again on the page");
        return -1;
    }
    if (!path || !ans) {
        free(path);
        free(ans);
        memset(key, 0, sizeof(key));
        snprintf(err, errn, "out of memory");
        return -1;
    }
    /* The key goes in the query here: that is how TorBox takes it for file links */
    snprintf(path, HTTP_URL_MAX, "%s&token=%s", url + strlen(api_base()), key);
    for (int tries = 0; tries < 4; tries++) {
        int answered = call("GET", path, NULL, NULL, NULL, 0, ans, SMALL_MAX, &status, err, errn);
        ok = answered && tb_parse_link(ans, status, out, n, err, errn);
        if (ok || !answered || !tb_is_not_cached(ans) || tries == 3) break;
        log_line("torbox: file link not cached yet, retrying (%d/3)", tries + 1);
        for (int k = 0; k < 40 && g_running; k++) sleep_ms(100);
        if (!g_running) break;
    }
    memset(path, 0, HTTP_URL_MAX);
    free(path);
    free(ans);
    memset(key, 0, sizeof(key));
    if (ok) {
        char h[128] = "";
        host_of(out, h, sizeof(h));
        log_line("torbox: a file link was given (%s)", h[0] ? h : "cdn");
    }
    return ok ? 1 : -1;
}

static int tb_region_from_host(const char *host, char *out, size_t n)
{
    out[0] = 0;
    if (!host || !host[0]) return 0;
    const char *m = strstr(host, ".tb-cdn.");
    if (!m || m == host) return 0;
    const char *s = m;
    while (s > host && s[-1] != '.') s--;
    size_t len = (size_t)(m - s);
    if (len == 0 || len >= n) return 0;
    for (size_t i = 0; i < len; i++) out[i] = (char)tolower((unsigned char)s[i]);
    out[len] = 0;
    return 1;
}

static int region_in_csv(const char *csv, const char *reg)
{
    if (!csv || !csv[0] || !reg || !reg[0]) return 0;
    size_t rlen = strlen(reg);
    for (const char *p = csv; *p;) {
        size_t len = strcspn(p, ",");
        if (len == rlen && !strncasecmp(p, reg, len)) return 1;
        p += len + (p[len] == ',' ? 1 : 0);
    }
    return 0;
}

static int region_safe(const char *reg)
{
    size_t len = reg ? strlen(reg) : 0;
    if (len == 0 || len >= 16) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)reg[i];
        if (!isalnum(c) && c != '-' && c != '_') return 0;
    }
    return 1;
}

static int tb_apply_cdn_region(const char *key, const char *region, char *err, size_t errn)
{
    if (!region || (strcasecmp(region, "auto") != 0 && !region_safe(region))) {
        if (err && errn) snprintf(err, errn, "invalid CDN region");
        return 0;
    }
    char *ans = malloc(SMALL_MAX);
    if (!ans) {
        if (err && errn) snprintf(err, errn, "out of memory");
        return 0;
    }
    char body[64];
    int status = 0;
    const char *data = NULL;
    int blen = snprintf(body, sizeof(body), "{\"cdn_selection\":\"%s\"}", region);
    int ok = blen > 0 && (size_t)blen < sizeof(body) &&
             call("PUT", "/user/settings/editsettings", key, "application/json", body, (size_t)blen,
                  ans, SMALL_MAX, &status, err, errn) &&
             tb_parse_answer(ans, status, &data, err, errn);
    if (!ok && err && errn && !err[0]) snprintf(err, errn, "TorBox refused CDN switch");
    free(ans);
    return ok;
}

#define TB_ST_MAX 16
#define TB_ST_PROBE_MAX 8
#define TB_ST_BYTES (4 * 1024 * 1024)
#define TB_ST_MS    1500

typedef struct {
    char region[16];
    char name[48];
    char url[256];
    long long ping_ms;
    double mbps;
    int ok;
} tb_st_res_t;

static pthread_mutex_t g_st_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_st_running, g_st_done, g_st_done_cnt, g_st_total_cnt, g_st_nres;
static char g_st_current[16], g_st_applied[16], g_st_error[160];
static tb_st_res_t g_st_res[TB_ST_MAX];

int tb_set_cdn(const char *region, char *err, size_t errn)
{
    char key[SETTINGS_KEY_MAX], order[256] = "";
    char norm[16] = "";
    if (!region || !region[0]) {
        if (err && errn) snprintf(err, errn, "region is required");
        return 0;
    }
    if (!strcasecmp(region, "auto")) snprintf(norm, sizeof(norm), "auto");
    else if (region_safe(region)) snprintf(norm, sizeof(norm), "%s", region);
    else {
        if (err && errn) snprintf(err, errn, "invalid CDN region");
        return 0;
    }
    if (!settings_torbox_key(key, sizeof(key))) {
        if (err && errn) snprintf(err, errn, "no TorBox key saved");
        return 0;
    }
    int ok = tb_apply_cdn_region(key, norm, err, errn);
    memset(key, 0, sizeof(key));
    if (ok) {
        settings_tb_cdn_order(order, sizeof(order));
        settings_set_tb_cdn_order(order, norm);
        pthread_mutex_lock(&g_st_lock);
        snprintf(g_st_applied, sizeof(g_st_applied), "%s", norm);
        pthread_mutex_unlock(&g_st_lock);
        log_line("torbox: CDN switched to %s", norm);
    }
    return ok;
}

static int tb_st_cmp(const void *a, const void *b)
{
    const tb_st_res_t *ra = (const tb_st_res_t *)a;
    const tb_st_res_t *rb = (const tb_st_res_t *)b;
    if (ra->ok != rb->ok) return rb->ok - ra->ok;
    if (rb->mbps > ra->mbps) return 1;
    if (rb->mbps < ra->mbps) return -1;
    if (ra->ping_ms < rb->ping_ms) return -1;
    if (ra->ping_ms > rb->ping_ms) return 1;
    return 0;
}

static void *tb_speedtest_thread(void *arg)
{
    (void)arg;
    char key[SETTINGS_KEY_MAX] = "", err[160] = "";
    char *ans = malloc(SMALL_MAX);
    unsigned char *buf = malloc(65536);
    tb_st_res_t *cands = calloc(TB_ST_MAX, sizeof(*cands));
    if (!ans || !buf || !cands) {
        pthread_mutex_lock(&g_st_lock);
        snprintf(g_st_error, sizeof(g_st_error), "out of memory");
        g_st_running = 0;
        g_st_done = 1;
        pthread_mutex_unlock(&g_st_lock);
        free(ans);
        free(buf);
        free(cands);
        return NULL;
    }
    if (!settings_torbox_key(key, sizeof(key))) {
        pthread_mutex_lock(&g_st_lock);
        snprintf(g_st_error, sizeof(g_st_error), "no TorBox key saved");
        g_st_running = 0;
        g_st_done = 1;
        pthread_mutex_unlock(&g_st_lock);
        free(ans);
        free(buf);
        free(cands);
        return NULL;
    }

    int status = 0, nc = 0;
    const char *data = NULL, *item = NULL;
    if (!call("GET", "/speedtest?test_length=short", NULL, NULL, NULL, 0, ans, SMALL_MAX, &status, err, sizeof(err)) ||
        !tb_parse_answer(ans, status, &data, err, sizeof(err)) || !data || *data != '[') {
        pthread_mutex_lock(&g_st_lock);
        snprintf(g_st_error, sizeof(g_st_error), "%s", err[0] ? err : "speedtest list unavailable");
        g_st_running = 0;
        g_st_done = 1;
        pthread_mutex_unlock(&g_st_lock);
        memset(key, 0, sizeof(key));
        free(ans);
        free(buf);
        free(cands);
        return NULL;
    }

    for (const char *p = data; nc < TB_ST_PROBE_MAX && (p = json_next(p, &item)) != NULL;) {
        char reg[16] = "", name[48] = "", url[256] = "";
        if (*item != '{') continue;
        if (!json_str(item, "region", reg, sizeof(reg)) || !region_safe(reg)) continue;
        if (!json_str(item, "url", url, sizeof(url)) || strncasecmp(url, "https://", 8) != 0) continue;
        json_str(item, "name", name, sizeof(name));
        snprintf(cands[nc].region, sizeof(cands[nc].region), "%s", reg);
        snprintf(cands[nc].name, sizeof(cands[nc].name), "%s", name[0] ? name : reg);
        snprintf(cands[nc].url, sizeof(cands[nc].url), "%s", url);
        nc++;
    }

    pthread_mutex_lock(&g_st_lock);
    g_st_total_cnt = nc;
    g_st_done_cnt = 0;
    g_st_nres = 0;
    pthread_mutex_unlock(&g_st_lock);

    for (int i = 0; i < nc; i++) {
        pthread_mutex_lock(&g_st_lock);
        snprintf(g_st_current, sizeof(g_st_current), "%s", cands[i].region);
        pthread_mutex_unlock(&g_st_lock);

        http_info_t info;
        memset(&info, 0, sizeof(info));
        long long t0 = now_ms(), first_ms = -1, total_bytes = 0;
        http_conn_t *c = http_get(cands[i].url, 0, TB_ST_BYTES - 1, 1, NULL, NULL, &info, NULL, 0);
        if (c) {
            while (total_bytes < TB_ST_BYTES) {
                if (now_ms() - t0 >= TB_ST_MS) break;
                int r = http_read(c, buf, 65536);
                if (r <= 0) break;
                if (first_ms < 0) first_ms = now_ms() - t0;
                total_bytes += r;
            }
            http_close(c);
        }
        long long elapsed = now_ms() - t0;
        if (elapsed <= 0) elapsed = 1;
        cands[i].ping_ms = first_ms >= 0 ? first_ms : elapsed;
        cands[i].ok = (total_bytes >= 65536);
        cands[i].mbps = cands[i].ok ? ((double)total_bytes * 8.0) / ((double)elapsed * 1000.0) : 0.0;
        log_line("torbox: speedtest %s (%s): %s %.1f Mbps, %lld ms (%lld bytes)",
                 cands[i].region, cands[i].name, cands[i].ok ? "ok" : "fail",
                 cands[i].mbps, cands[i].ping_ms, total_bytes);

        pthread_mutex_lock(&g_st_lock);
        g_st_done_cnt = i + 1;
        g_st_res[i] = cands[i];
        g_st_nres = i + 1;
        pthread_mutex_unlock(&g_st_lock);
    }

    qsort(cands, (size_t)nc, sizeof(*cands), tb_st_cmp);

    char order[256] = "", applied[16] = "";
    for (int i = 0; i < nc; i++) {
        if (!cands[i].ok) continue;
        size_t cur = strlen(order), rl = strlen(cands[i].region);
        if (cur + rl + 2 >= sizeof(order)) break;
        if (cur > 0) order[cur++] = ',';
        memcpy(order + cur, cands[i].region, rl + 1);
    }

    if (nc > 0 && cands[0].ok) {
        char serr[160] = "";
        if (tb_apply_cdn_region(key, cands[0].region, serr, sizeof(serr))) {
            snprintf(applied, sizeof(applied), "%s", cands[0].region);
            settings_set_tb_cdn_order(order, applied);
            log_line("torbox: speedtest applied #%s (%.1f Mbps, %lld ms), order=[%s]",
                     applied, cands[0].mbps, cands[0].ping_ms, order);
        } else {
            settings_set_tb_cdn_order(order, NULL);
            log_line("torbox: speedtest ranked [%s], apply failed: %s", order, serr);
        }
    }

    pthread_mutex_lock(&g_st_lock);
    memcpy(g_st_res, cands, (size_t)nc * sizeof(*cands));
    g_st_nres = nc;
    snprintf(g_st_applied, sizeof(g_st_applied), "%s", applied);
    g_st_current[0] = 0;
    if (nc == 0 || !cands[0].ok) snprintf(g_st_error, sizeof(g_st_error), "no healthy TorBox CDN region responded");
    g_st_running = 0;
    g_st_done = 1;
    pthread_mutex_unlock(&g_st_lock);

    memset(key, 0, sizeof(key));
    free(ans);
    free(buf);
    free(cands);
    return NULL;
}

int tb_speedtest_start(char *err, size_t errn)
{
    char key[SETTINGS_KEY_MAX];
    if (!settings_torbox_key(key, sizeof(key))) {
        if (err && errn) snprintf(err, errn, "no TorBox key saved");
        return 0;
    }
    memset(key, 0, sizeof(key));

    pthread_mutex_lock(&g_st_lock);
    if (g_st_running) {
        pthread_mutex_unlock(&g_st_lock);
        return 1;
    }
    g_st_running = 1;
    g_st_done = 0;
    g_st_done_cnt = 0;
    g_st_total_cnt = 0;
    g_st_nres = 0;
    g_st_current[0] = 0;
    g_st_applied[0] = 0;
    g_st_error[0] = 0;
    pthread_mutex_unlock(&g_st_lock);

    pthread_t th;
    if (!thread_start(&th, tb_speedtest_thread, NULL, "tb-speed")) {
        pthread_mutex_lock(&g_st_lock);
        g_st_running = 0;
        snprintf(g_st_error, sizeof(g_st_error), "failed to start speedtest thread");
        pthread_mutex_unlock(&g_st_lock);
        if (err && errn) snprintf(err, errn, "failed to start speedtest thread");
        return 0;
    }
    pthread_detach(th);
    return 1;
}

void tb_speedtest_json(jb_t *b)
{
    char active[16] = "", order[256] = "";
    settings_tb_cdn_order(order, sizeof(order));
    /* active is exposed via settings_json too, include here for instant modal sync */
    pthread_mutex_lock(&g_st_lock);
    snprintf(active, sizeof(active), "%s", g_st_applied);
    jb_printf(b, "{\"ok\":true,\"running\":%s,\"done\":%s,\"done_cnt\":%d,\"total_cnt\":%d,\"current\":",
              g_st_running ? "true" : "false", g_st_done ? "true" : "false",
              g_st_done_cnt, g_st_total_cnt);
    jb_str(b, g_st_current);
    jb_printf(b, ",\"applied\":");
    jb_str(b, active);
    jb_printf(b, ",\"order\":");
    jb_str(b, order);
    jb_printf(b, ",\"error\":");
    jb_str(b, g_st_error);
    jb_printf(b, ",\"results\":[");
    for (int i = 0; i < g_st_nres; i++) {
        if (i) jb_printf(b, ",");
        jb_printf(b, "{\"region\":");
        jb_str(b, g_st_res[i].region);
        jb_printf(b, ",\"name\":");
        jb_str(b, g_st_res[i].name);
        jb_printf(b, ",\"mbps\":%.1f,\"ping_ms\":%lld,\"ok\":%s}",
                  g_st_res[i].mbps, g_st_res[i].ping_ms, g_st_res[i].ok ? "true" : "false");
    }
    jb_printf(b, "]}");
    pthread_mutex_unlock(&g_st_lock);
}

int tb_failover_cdn(const char *failed_host, const char *skip_regions, char *chosen_region, size_t rn,
                    char *err, size_t errn)
{
    typedef struct {
        char region[16];
        char url[256];
    } cand_t;
    char key[SETTINGS_KEY_MAX], failed_reg[16] = "", saved_order[256] = "";
    char *ans = malloc(SMALL_MAX);
    unsigned char *probe_buf = malloc(65536);
    cand_t *cands = calloc(6, sizeof(*cands));
    int ok = 0;
    chosen_region[0] = 0;
    if (!ans || !probe_buf || !cands) {
        free(ans);
        free(probe_buf);
        free(cands);
        snprintf(err, errn, "out of memory");
        return 0;
    }
    if (!settings_torbox_key(key, sizeof(key))) {
        free(ans);
        free(probe_buf);
        free(cands);
        snprintf(err, errn, "no TorBox key saved");
        return 0;
    }
    tb_region_from_host(failed_host, failed_reg, sizeof(failed_reg));

    /* Prefer user's ranked CDN order (#1 -> #2 -> #3 -> #4 -> #5) from TorBox Speedtest */
    settings_tb_cdn_order(saved_order, sizeof(saved_order));
    if (saved_order[0]) {
        const char *p = saved_order;
        while (*p) {
            while (*p == ',' || *p == ' ') p++;
            if (!*p) break;
            char reg[16] = "";
            size_t rl = 0;
            while (*p && *p != ',' && *p != ' ' && rl + 1 < sizeof(reg)) reg[rl++] = *p++;
            reg[rl] = 0;
            if (!region_safe(reg)) continue;
            if (failed_reg[0] && !strcasecmp(reg, failed_reg)) continue;
            if (region_in_csv(skip_regions, reg)) continue;
            char serr[160] = "";
            if (tb_apply_cdn_region(key, reg, serr, sizeof(serr))) {
                settings_set_tb_cdn_order(saved_order, reg);
                snprintf(chosen_region, rn, "%s", reg);
                log_line("torbox: CDN ranked failover %s -> %s",
                         failed_reg[0] ? failed_reg : "auto", chosen_region);
                ok = 1;
                goto done;
            }
        }
    }

    int status = 0;
    const char *data = NULL, *item = NULL;
    if (!call("GET", "/speedtest", NULL, NULL, NULL, 0, ans, SMALL_MAX, &status, err, errn) ||
        !tb_parse_answer(ans, status, &data, err, errn) || !data || *data != '[') {
        if (!err[0]) snprintf(err, errn, "speedtest list unavailable");
        goto done;
    }

    int nc = 0;
    for (const char *p = data; nc < 6 && (p = json_next(p, &item)) != NULL;) {
        char reg[16] = "", url[256] = "";
        if (*item != '{') continue;
        if (!json_str(item, "region", reg, sizeof(reg)) || !region_safe(reg)) continue;
        if (failed_reg[0] && !strcasecmp(reg, failed_reg)) continue;
        if (region_in_csv(skip_regions, reg)) continue;
        if (!json_str(item, "url", url, sizeof(url)) || strncasecmp(url, "https://", 8) != 0) continue;
        snprintf(cands[nc].region, sizeof(cands[nc].region), "%s", reg);
        snprintf(cands[nc].url, sizeof(cands[nc].url), "%s", url);
        nc++;
    }

    int best_idx = -1, probed = 0;
    long long best_ms = 0;
    for (int i = 0; i < nc && probed < 4; i++) {
        http_info_t info;
        long long t0 = now_ms();
        http_conn_t *c = http_get(cands[i].url, 0, 65535, 1, NULL, NULL, &info, NULL, 0);
        int got = 0;
        if (c) {
            while (got < 65536) {
                int r = http_read(c, probe_buf + got, (size_t)(65536 - got));
                if (r <= 0) break;
                got += r;
            }
            http_close(c);
        }
        long long dt = now_ms() - t0;
        probed++;
        if (got >= 32768) {
            log_line("torbox: CDN probe %s ok (%lld ms)", cands[i].region, dt);
            if (best_idx < 0 || dt < best_ms) {
                best_idx = i;
                best_ms = dt;
            }
            if (best_ms <= 250 && probed >= 2) break;
        } else {
            log_line("torbox: CDN probe %s failed (%lld ms: %s)", cands[i].region, dt,
                     info.error[0] ? info.error : "short read");
        }
    }
    if (best_idx < 0) {
        snprintf(err, errn, "no healthy TorBox CDN region responded");
        goto done;
    }

    if (tb_apply_cdn_region(key, cands[best_idx].region, err, errn)) {
        snprintf(chosen_region, rn, "%s", cands[best_idx].region);
        settings_set_tb_cdn_order(saved_order, chosen_region);
        log_line("torbox: CDN failover switched %s -> %s (%lld ms)",
                 failed_reg[0] ? failed_reg : "auto", chosen_region, best_ms);
        ok = 1;
    }

done:
    memset(key, 0, sizeof(key));
    free(ans);
    free(probe_buf);
    free(cands);
    return ok;
}

/* ---------- the list ---------- */

static job_t *find(int id)
{
    for (int i = 0; i < MAX_JOBS; i++)
        if (g_job[i].used && g_job[i].id == id) return &g_job[i];
    return NULL;
}

static void save_locked(void)
{
    jb_t b;
    char tmp[sizeof(g_file) + 8];
    jb_init(&b);
    jb_printf(&b, "{\"next_id\":%d,\"jobs\":[", g_next_id);
    int first = 1;
    for (int i = 0; i < MAX_JOBS; i++) {
        const job_t *j = &g_job[i];
        if (!j->used) continue;
        /* The files are asked for again after a restart */
        int st = j->state == J_CHOOSE ? J_WAITING : j->state;
        jb_printf(&b, "%s{\"id\":%d,\"torrent_id\":%d,\"conns\":%d,\"stream_mode\":%d,\"managed\":%d,\"held_back\":%d,\"verdict\":%d,\"state\":\"%s\",\"hash\":",
                  first ? "" : ",", j->id, j->torrent_id, j->conns, j->stream_mode, j->managed, j->held_back, j->verdict, k_state[st]);
        jb_str(&b, j->hash);
        jb_printf(&b, ",\"name\":");
        jb_str(&b, j->name);
        jb_printf(&b, ",\"dir\":");
        jb_str(&b, j->dir);
        jb_printf(&b, ",\"web\":%d,\"link\":", j->web);
        jb_str(&b, j->state == J_ADDING ? j->link : "");
        jb_printf(&b, ",\"error\":");
        jb_str(&b, j->error);
        jb_printf(&b, "}");
        first = 0;
    }
    jb_printf(&b, "]}\n");
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_file);
    FILE *f = b.failed ? NULL : fopen(tmp, "wb");
    int ok = f && fwrite(b.buf, 1, b.len, f) == b.len;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, g_file) != 0) log_line("torbox: list not saved (%s)", strerror(errno));
    jb_free(&b);
}

static void load(void)
{
    FILE *f = fopen(g_file, "rb");
    char *s = f ? calloc(1, ANSWER_MAX) : NULL;
    int n = 0;
    if (s && fread(s, 1, ANSWER_MAX - 1, f) > 0) {
        const char *p = json_get(s, "jobs"), *item;
        g_next_id = (int)json_num(s, "next_id", 1);
        while (p && n < MAX_JOBS && (p = json_next(p, &item)) != NULL) {
            job_t *j = &g_job[n];
            char st[16] = "";
            memset(j, 0, sizeof(*j));
            j->id = (int)json_num(item, "id", 0);
            j->torrent_id = (int)json_num(item, "torrent_id", 0);
            j->conns = (int)json_num(item, "conns", TB_CONNS);
            j->stream_mode = (int)json_num(item, "stream_mode", -1);
            j->managed = json_bool(item, "managed", 0);
            j->held_back = json_bool(item, "held_back", 0);
            j->verdict = (int)json_num(item, "verdict", TB_NEXT);
            json_str(item, "hash", j->hash, sizeof(j->hash));
            json_str(item, "name", j->name, sizeof(j->name));
            json_str(item, "dir", j->dir, sizeof(j->dir));
            if (!json_str(item, "link", j->link, sizeof(j->link))) json_str(item, "magnet", j->link, sizeof(j->link));
            j->web = json_bool(item, "web", 0);
            json_str(item, "error", j->error, sizeof(j->error));
            json_str(item, "state", st, sizeof(st));
            j->state = J_FAILED;
            for (int k = 0; k < 4; k++)
                if (!strcmp(st, k_state[k])) j->state = k;
            if (j->id <= 0 || !j->dir[0] || (j->state == J_ADDING && !j->link[0])) continue;
            j->used = 1;
            if (j->id >= g_next_id) g_next_id = j->id + 1;
            n++;
        }
    }
    free(s);
    if (f) fclose(f);
    log_line("torbox: %d link(s) in the list", n);
}

static void fail_locked(job_t *j, const char *msg)
{
    j->state = J_FAILED;
    j->need_password = 0;
    snprintf(j->error, sizeof(j->error), "%s", msg);
    j->link[0] = 0;
    memset(j->password, 0, sizeof(j->password));
    log_line("torbox %d: failed: %s", j->id, msg);
    save_locked();
}

/* Each file a download of its own. Returns how many were added; err says why one was not. */
static int add_files(int id, int web, const char *dir, int conns, int stream_mode, int torrent_id, const tb_file_t *files, const int *ids, int n,
                     int seeds, int peers, const char *orig_link, int managed, char *err, size_t errn)
{
    char url[512], name[256];
    int added = 0;
    int last_dl = 0, used_stream = 0;
    int want_stream = (stream_mode < 0) ? settings_pkg_stream_install() : (stream_mode > 0);
    for (int i = 0; i < n; i++) {
        const tb_file_t *f = NULL;
        for (int k = 0; k < TB_MAX_FILES && !f; k++)
            if (files[k].name[0] && files[k].id == ids[i]) f = &files[k];
        if (!f) continue;
        if (web) snprintf(url, sizeof(url), "%s/webdl/requestdl?web_id=%d&file_id=%d", api_base(), torrent_id, f->id);
        else snprintf(url, sizeof(url), "%s/torrents/requestdl?torrent_id=%d&file_id=%d", api_base(), torrent_id, f->id);
        fs_clean_name(f->name, name, sizeof(name));
        if (n == 1 && want_stream && stream_is_pkg_name(name) && !stream_is_active()) {
            char serr[192] = "";
            if (stream_start(url, dir, name, f->size, conns == DL_CONNS_AUTO ? 0 : conns, serr, sizeof(serr))) {
                if (!web) stream_set_torrent_meta(1, seeds, peers);
                log_line("torbox %d: started direct streaming install for %s", id, name);
                used_stream = 1;
                added++;
                continue;
            }
            log_line("torbox %d: stream start failed (%s), falling back to disk download", id, serr);
        }
        int dl_id = dl_add_sized(url, dir, name, f->size, conns == DL_CONNS_AUTO ? DL_CONNS_AUTO : (conns > 0 ? conns : TB_CONNS), 1, NULL, err, errn);
        if (dl_id > 0) {
            dl_set_origin(dl_id, (web && orig_link && orig_link[0]) ? orig_link : "", "torbox");
            if (managed) dl_set_managed(dl_id, 1);
            last_dl = dl_id;
            added++;
        }
    }
    if (added > 0 && id > 0) record_handoff(id, last_dl, used_stream);
    log_line("torbox %d: %d of %d file(s) added to the downloads", id, added, n);
    return added;
}

/* ---------- following them ---------- */

static void step_add(int id, const char *key)
{
    static char body[MAGNET_MAX + 1024], ans[SMALL_MAX], hash[64];
    char pw[256] = "", err[192] = "", orig[MAGNET_MAX] = "", dir[FS_PATH_MAX] = "";
    int status = 0, torrent_id = 0, len = 0, web = 0, no_switch = 0, conns = 0, managed = 0, held_back = 0;
    pthread_mutex_lock(&g_lock);
    job_t *j = find(id);
    if (j) {
        web = j->web;
        no_switch = j->no_switch;
        conns = j->conns;
        managed = j->managed;
        held_back = j->held_back;
        snprintf(dir, sizeof(dir), "%s", j->dir);
        snprintf(orig, sizeof(orig), "%s", j->orig_link);
        snprintf(pw, sizeof(pw), "%s", j->password);
        if (!held_back) memset(j->password, 0, sizeof(j->password));
        if (web && pw[0]) {
            len = snprintf(body, sizeof(body),
                           "--" BOUNDARY "\r\nContent-Disposition: form-data; name=\"link\"\r\n\r\n%s\r\n"
                           "--" BOUNDARY "\r\nContent-Disposition: form-data; name=\"password\"\r\n\r\n%s\r\n"
                           "--" BOUNDARY "--\r\n",
                           j->link, pw);
        } else {
            len = snprintf(body, sizeof(body),
                           "--" BOUNDARY "\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n%s\r\n--" BOUNDARY "--\r\n",
                           web ? "link" : "magnet", j->link);
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (!j) {
        memset(pw, 0, sizeof(pw));
        return;
    }
    int answered = call("POST", web ? "/webdl/createwebdownload" : "/torrents/createtorrent", key, "multipart/form-data; boundary=" BOUNDARY, body, (size_t)len, ans,
                        sizeof(ans), &status, err, sizeof(err));
    int ok = answered && tb_parse_created(ans, status, &torrent_id, hash, sizeof(hash), err, sizeof(err));
    memset(body, 0, sizeof(body));
    int verdict = ok ? TB_NEXT : tb_verdict(answered ? ans : NULL, answered ? status : 0);

    int should_switch = (!ok && answered && web && !no_switch && !held_back && orig[0] && settings_rd_licensed() &&
                         (has_ci(err, "unsupported") || has_ci(err, "disabled") || has_ci(err, "offline") ||
                          has_ci(err, "not supported") || has_ci(err, "hoster")));
    if (should_switch) {
        char sw_err[192] = "";
        int rid = rd_add_switched(orig, dir, conns, pw, sw_err, sizeof(sw_err));
        memset(pw, 0, sizeof(pw));
        if (rid > 0) {
            if (managed) rd_set_managed(rid, 1);
            pthread_mutex_lock(&g_lock);
            j = find(id);
            if (j) {
                memset(j->password, 0, sizeof(j->password));
                j->link[0] = 0;
                j->orig_link[0] = 0;
                j->used = 0;
                save_locked();
            }
            pthread_mutex_unlock(&g_lock);
            log_line("torbox %d: hoster unavailable on TorBox (%s), auto-switched to Real-Debrid %d", id, err, rid);
            return;
        }
    }
    memset(pw, 0, sizeof(pw));
    pthread_mutex_lock(&g_lock);
    j = find(id);
    if (j && ok) {
        j->state = J_WAITING;
        j->need_password = 0;
        j->torrent_id = torrent_id;
        snprintf(j->hash, sizeof(j->hash), "%s", hash);
        j->link[0] = 0;
        j->error[0] = 0;
        j->not_found = 0;
        j->limited = 0;
        memset(j->password, 0, sizeof(j->password));
        /* Give TorBox a brief moment to index the newly created download before first mylist query */
        j->next = now_ms() + 1500;
        log_line("torbox %d: TorBox took it (%s %d%s)", id, web ? "web download" : "torrent", torrent_id, torrent_id ? "" : ", queued");
        save_locked();
    } else if (j && held_back && (verdict == TB_WAIT || (verdict == TB_RETRY && ++j->tries < MAX_TRIES))) {
        j->limited = 1;
        j->next = now_ms() + (answered && verdict == TB_WAIT ? LIMIT_MS : RETRY_MS);
        snprintf(j->error, sizeof(j->error), "%s", answered ? err : "No connection to TorBox. Trying again");
    } else if (j && !answered && ++j->tries < MAX_TRIES) {
        j->next = now_ms() + RETRY_MS;
    } else if (j && web && has_ci(err, "password")) {
        j->state = J_FAILED;
        j->need_password = 1;
        snprintf(j->error, sizeof(j->error), "%s", err);
        log_line("torbox %d: password needed", id);
        save_locked();
    } else if (j) {
        j->verdict = verdict;
        fail_locked(j, err);
    }
    pthread_mutex_unlock(&g_lock);
}

/* A torrent TorBox queued has no id yet: it is looked for by its hash in the list */
static const char *by_hash(const char *ans, const char *hash)
{
    const char *p = object_of(ans), *item;
    char h[64];
    p = p ? json_get(p, "data") : NULL;
    if (p && *p != '[') p = NULL;
    while (p && (p = json_next(p, &item)) != NULL)
        if (*item == '{' && json_str(item, "hash", h, sizeof(h)) && !strcasecmp(h, hash)) return item;
    return NULL;
}

static void step_follow(int id, const char *key)
{
    static char ans[ANSWER_MAX], path[128], hash[64];
    static tb_torrent_t t;
    static tb_file_t files[TB_MAX_FILES];
    static int ids[TB_MAX_FILES];
    char err[192] = "", dir[FS_PATH_MAX];
    const char *data = NULL, *obj;
    int status = 0, torrent_id, conns = 0, stream_mode = -1, web, job_seeds = 0, job_peers = 0;
    pthread_mutex_lock(&g_lock);
    job_t *j = find(id);
    torrent_id = j ? j->torrent_id : 0;
    web = j && j->web;
    snprintf(hash, sizeof(hash), "%s", j ? j->hash : "");
    pthread_mutex_unlock(&g_lock);
    if (!j) return;
    const char *list = web ? "/webdl/mylist" : "/torrents/mylist";
    if (torrent_id > 0) snprintf(path, sizeof(path), "%s?id=%d&bypass_cache=true", list, torrent_id);
    else snprintf(path, sizeof(path), "%s?bypass_cache=true&files=false", list);
    int answered = call("GET", path, key, NULL, NULL, 0, ans, sizeof(ans), &status, err, sizeof(err));
    int ok = answered && tb_parse_answer(ans, status, &data, err, sizeof(err));
    obj = !ok ? NULL : torrent_id > 0 ? data : by_hash(ans, hash);
    int got = obj && tb_parse_torrent(obj, &t);
    int ready = got && t.finished && t.present && t.nfile > 0;
    int probe_ok = 0, not_cached = 0;
    char probe_err[192] = "";
    if (ready) probe_ok = probe_ready_link(web, t.id, t.file[0].id, key, &not_cached, probe_err, sizeof(probe_err));
    /* A site TorBox could not get the file from */
    int broken = got && !t.finished && (!strncasecmp(t.state, "failed", 6) || !strncasecmp(t.state, "error", 5));

    pthread_mutex_lock(&g_lock);
    j = find(id);
    int one = 0;
    char notify_name[256] = "";
    if (!j || j->state != J_WAITING) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    j->next = now_ms() + (answered ? POLL_MS : RETRY_MS);
    if (ok && torrent_id > 0 && !got) {
        if (++j->not_found <= 3) {
            j->next = now_ms() + 2000;
            log_line("torbox %d: item %d not listed yet, retrying (%d/3)", id, torrent_id, j->not_found);
        } else {
            fail_locked(j, web ? "the download is no longer in the TorBox account" : "the torrent is no longer in the TorBox account");
        }
    } else if (broken) {
        snprintf(err, sizeof(err), "TorBox could not download it%s%s", t.error[0] ? ": " : "", t.error);
        fail_locked(j, err);
    } else if (!ok && status == 404) {
        if (++j->not_found <= 3) {
            j->next = now_ms() + 2000;
            log_line("torbox %d: HTTP 404 while polling %d, retrying (%d/3)", id, torrent_id, j->not_found);
        } else {
            fail_locked(j, web ? "the download is no longer in the TorBox account" : "the torrent is no longer in the TorBox account");
        }
    } else if (!ok && answered && status != 429 && status < 500 && !(j->held_back && tb_verdict(ans, status) == TB_WAIT)) {
        j->verdict = tb_verdict(ans, status);
        fail_locked(j, err);
    } else if (!ok) {
        snprintf(j->error, sizeof(j->error), "%s", err);  /* shown while it tries again */
    } else if (got) {
        j->not_found = 0;
        j->torrent_id = t.id;
        if (t.name[0]) snprintf(j->name, sizeof(j->name), "%s", t.name);
        snprintf(j->tb_state, sizeof(j->tb_state), "%s", t.state);
        j->progress = t.progress;
        j->size = t.size;
        j->speed = t.speed;
        if (t.seeds > 0 || j->seeds == 0) j->seeds = t.seeds;
        if (t.peers > 0 || j->peers == 0) j->peers = t.peers;
        j->error[0] = 0;
        int processing = !ready && (t.progress >= 0.999 || has_ci(t.state, "process") || has_ci(t.state, "upload") ||
                                    has_ci(t.state, "check") || has_ci(t.state, "compress") || has_ci(t.state, "extract"));
        if (ready && probe_ok) {
            j->finalizing = 0;
            j->wait_cache = 0;
            memcpy(j->file, t.file, sizeof(j->file));
            j->nfile = t.nfile;
            j->state = J_CHOOSE;
            log_line("torbox %d: ready in TorBox, %d file(s)", id, t.nfile);
        } else if (ready && not_cached && ++j->wait_cache <= 24) {
            j->finalizing = 1;
            j->progress = 1.0;
            j->next = now_ms() + POLL_MS;
            if (j->wait_cache == 1)
                log_line("torbox %d: 100%% in TorBox, waiting for download link to become cached", id);
        } else if (ready) {
            fail_locked(j, probe_err[0] ? probe_err : "TorBox did not release the download link");
        } else if (processing) {
            j->finalizing = 1;
            if (!j->notified_proc) {
                j->notified_proc = 1;
                snprintf(notify_name, sizeof(notify_name), "%s", j->name[0] ? j->name : "file");
                log_line("torbox %d: processing on TorBox (%s)", id, t.state);
            }
        } else {
            j->finalizing = 0;
        }
        if (!torrent_id) save_locked();
    }
    char orig_link[MAGNET_MAX] = "";
    int managed = 0;
    one = j->state == J_CHOOSE && j->nfile == 1 && !j->held_back;
    if (one) {
        memcpy(files, j->file, sizeof(files));
        ids[0] = j->file[0].id;
        snprintf(dir, sizeof(dir), "%s", j->dir);
        snprintf(orig_link, sizeof(orig_link), "%s", j->orig_link);
        torrent_id = j->torrent_id;
        conns = j->conns;
        stream_mode = j->stream_mode;
        managed = j->managed;
        job_seeds = j->seeds;
        job_peers = j->peers;
    }
    pthread_mutex_unlock(&g_lock);

    if (notify_name[0]) notify_ps5(ui_text(UI_TB_PROCESSING), notify_name);

    /* One file: no question */
    if (!one) return;
    int added = add_files(id, web, dir, conns, stream_mode, torrent_id, files, ids, 1, job_seeds, job_peers, orig_link, managed, err, sizeof(err));
    pthread_mutex_lock(&g_lock);
    j = find(id);
    if (j && added) {
        memset(j->orig_link, 0, sizeof(j->orig_link));
        j->used = 0;
        save_locked();
    } else if (j) {
        fail_locked(j, err);
    }
    pthread_mutex_unlock(&g_lock);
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
        log_line("torbox: device link expired");
        return;
    }
    snprintf(device_code, sizeof(device_code), "%s", g_auth.device_code);
    interval = g_auth.interval > 0 ? g_auth.interval : 5;
    pthread_mutex_unlock(&g_lock);

    char *ans = malloc(SMALL_MAX);
    if (!ans) {
        pthread_mutex_lock(&g_lock);
        if (g_auth.state == A_WAITING) g_auth.next = now_ms() + interval * 1000LL;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    jb_t req;
    jb_init(&req);
    jb_printf(&req, "{\"device_code\":");
    jb_str(&req, device_code);
    jb_printf(&req, "}");
    memset(device_code, 0, sizeof(device_code));

    int status = 0, pending = 0;
    char token[SETTINGS_KEY_MAX] = "";
    int answered = !req.failed && call("POST", "/user/auth/device/token", NULL, "application/json", req.buf, req.len, ans, SMALL_MAX,
                                       &status, err, sizeof(err));
    jb_free(&req);
    int ok = answered && tb_parse_device_token(ans, status, token, sizeof(token), &pending, err, sizeof(err));
    free(ans);

    if (ok) {
        char kerr[192] = "";
        settings_set_torbox_key(token);
        settings_set_torbox_default(1);
        tb_check_key(token, kerr, sizeof(kerr));
        memset(token, 0, sizeof(token));
    }
    pthread_mutex_lock(&g_lock);
    if (g_auth.state != A_WAITING) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    if (ok) {
        memset(g_auth.device_code, 0, sizeof(g_auth.device_code));
        g_auth.state = A_DONE;
        g_auth.ended = now_ms();
        g_auth.error[0] = 0;
        log_line("torbox: connected via device link");
    } else if (pending || !answered || status == 429 || status >= 500) {
        g_auth.next = now_ms() + interval * 1000LL;
    } else {
        memset(g_auth.device_code, 0, sizeof(g_auth.device_code));
        g_auth.state = A_FAILED;
        g_auth.ended = now_ms();
        snprintf(g_auth.error, sizeof(g_auth.error), "%s", err[0] ? err : "TorBox refused the device code");
        log_line("torbox: device link failed: %s", g_auth.error);
    }
    pthread_mutex_unlock(&g_lock);
}

static void *worker(void *arg)
{
    char key[SETTINGS_KEY_MAX];
    int license_checked = 0;
    (void)arg;
    while (g_running) {
        if (!license_checked) {
            if (settings_torbox_key(key, sizeof(key))) {
                char kerr[192] = "";
                tb_check_key(key, kerr, sizeof(kerr));
                memset(key, 0, sizeof(key));
            }
            license_checked = 1;
        }
        int id = 0, state = 0, do_auth = 0;
        long long now = now_ms();
        pthread_mutex_lock(&g_lock);
        if (g_auth.state == A_WAITING && g_auth.next <= now) do_auth = 1;
        for (int i = 0; !do_auth && i < MAX_JOBS && !id; i++) {
            job_t *j = &g_job[i];
            if (j->used && (j->state == J_ADDING || j->state == J_WAITING) && j->next <= now) {
                id = j->id;
                state = j->state;
            }
        }
        if (id && !settings_torbox_key(key, sizeof(key))) {
            find(id)->verdict = TB_STOP;
            fail_locked(find(id), "there is no TorBox key: save it on the page and send the link again");
            id = 0;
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
        if (state == J_ADDING) step_add(id, key);
        else step_follow(id, key);
        memset(key, 0, sizeof(key));
    }
    return NULL;
}

/* ---------- API ---------- */

int tb_auth_start(char *err, size_t errn)
{
    char *ans = malloc(SMALL_MAX);
    if (!ans) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    tb_device_t dev;
    int status = 0;
    int ok = call("GET", "/user/auth/device/start?app=Relay%20PS5", NULL, NULL, NULL, 0, ans, SMALL_MAX, &status, err, errn) &&
             tb_parse_device_start(ans, status, &dev, err, errn);
    free(ans);
    if (!ok) return 0;
    long long now = now_ms();
    pthread_mutex_lock(&g_lock);
    memset(&g_auth, 0, sizeof(g_auth));
    g_auth.state = A_WAITING;
    g_auth.interval = dev.interval;
    snprintf(g_auth.device_code, sizeof(g_auth.device_code), "%s", dev.device_code);
    snprintf(g_auth.code, sizeof(g_auth.code), "%s", dev.code);
    snprintf(g_auth.url, sizeof(g_auth.url), "%s", dev.url);
    snprintf(g_auth.friendly, sizeof(g_auth.friendly), "%s", dev.friendly);
    g_auth.next = now + dev.interval * 1000LL;
    g_auth.until = now + dev.expires_in * 1000LL;
    pthread_mutex_unlock(&g_lock);
    memset(&dev, 0, sizeof(dev));
    log_line("torbox: device link started");
    return 1;
}

void tb_auth_cancel(void)
{
    pthread_mutex_lock(&g_lock);
    memset(&g_auth, 0, sizeof(g_auth));
    pthread_mutex_unlock(&g_lock);
}

void tb_auth_json(jb_t *b)
{
    long long now = now_ms();
    pthread_mutex_lock(&g_lock);
    int expired_end = (g_auth.state == A_DONE || g_auth.state == A_FAILED) && (now - g_auth.ended > 15000);
    if (g_auth.state == A_IDLE || expired_end) {
        jb_printf(b, "\"torbox_auth\":null");
    } else {
        long long left = g_auth.state == A_WAITING ? (g_auth.until - now) / 1000 : 0;
        jb_printf(b, "\"torbox_auth\":{\"state\":\"%s\",\"code\":", k_auth_state[g_auth.state]);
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

int tb_init(const char *state_dir)
{
    pthread_mutex_lock(&g_lock);
    memset(g_job, 0, sizeof(g_job));
    memset(&g_auth, 0, sizeof(g_auth));
    snprintf(g_file, sizeof(g_file), "%s/torbox.json", state_dir);
    load();
    pthread_mutex_unlock(&g_lock);
    g_running = 1;
    if (!thread_start(&g_thread, worker, NULL, "torbox")) {
        g_running = 0;
        return 0;
    }
    return 1;
}

void tb_stop(void)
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

static int tb_add_internal(const char *link, const char *dir, int conns, const char *password, int no_switch, int stream_mode, int managed, int held_back, char *err, size_t errn)
{
    char resolved[FS_PATH_MAX], key[SETTINGS_KEY_MAX];
    struct stat st;
    if (!settings_torbox_key(key, sizeof(key))) {
        snprintf(err, errn, "TorBox needs your key: save it in the TorBox box");
        return 0;
    }
    memset(key, 0, sizeof(key));
    int web = link && !strncasecmp(link, "magnet:", 7) ? 0 : 1;
    if (!link || (!web && !tb_magnet_ok(link))) {
        snprintf(err, errn, "this magnet link is not complete");
        return 0;
    }
    if (web && !tb_web_link_ok(link)) {
        snprintf(err, errn, "the link must start with http:// or https://");
        return 0;
    }
    if (!fs_resolve(dir, resolved, sizeof(resolved)) || stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode)) {
        snprintf(err, errn, "the folder is outside the allowed drives");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    job_t *j = NULL;
    for (int i = 0; i < MAX_JOBS && !j; i++)
        if (!g_job[i].used) j = &g_job[i];
    if (!j) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "there are already %d links waiting for TorBox", MAX_JOBS);
        return 0;
    }
    memset(j, 0, sizeof(*j));
    j->used = 1;
    j->id = g_next_id++;
    j->state = J_ADDING;
    j->conns = conns == DL_CONNS_AUTO ? DL_CONNS_AUTO : (conns > 0 && conns <= DL_MAX_CONNS ? conns : TB_CONNS);
    j->stream_mode = stream_mode;
    j->managed = managed ? 1 : 0;
    j->held_back = held_back;
    j->web = web;
    j->no_switch = no_switch ? 1 : 0;
    snprintf(j->dir, sizeof(j->dir), "%s", resolved);
    if (web) {
        snprintf(j->orig_link, sizeof(j->orig_link), "%s", link);
        tb_normalize_web_link(link, j->link, sizeof(j->link));
        if (strcmp(link, j->link) != 0) log_line("torbox %d: normalized mirror host for TorBox", j->id);
        if (password && password[0] && strlen(password) < sizeof(j->password))
            snprintf(j->password, sizeof(j->password), "%s", password);
        if (!http_url_name(j->link, j->name, sizeof(j->name))) host_of(j->link, j->name, sizeof(j->name));
    } else {
        snprintf(j->link, sizeof(j->link), "%s", link);
        tb_magnet_name(link, j->name, sizeof(j->name));
    }
    int id = j->id;
    save_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("torbox %d: %s added, to %s", id, web ? "a site's link" : "a magnet link", resolved);
    return id;
}

int tb_add_held_back(const char *link, const char *dir, const char *password, char *err, size_t errn)
{
    if (link && !strncasecmp(link, "magnet:", 7)) {
        snprintf(err, errn, "the link must start with http:// or https://");
        return 0;
    }
    return tb_add_internal(link, dir, DL_CONNS_AUTO, password, 1, -1, 0, 1, err, errn);
}

int tb_look(int id, tb_look_t *out)
{
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&g_lock);
    const job_t *j = find(id);
    if (j) {
        out->ready = j->state == J_CHOOSE;
        out->failed = j->state == J_FAILED;
        out->verdict = j->verdict;
        out->queued = j->limited || has_ci(j->tb_state, "queue") || j->finalizing;
        out->progress = out->ready ? 1 : j->progress;
        out->size = j->size;
        out->speed = out->ready ? 0 : j->speed;
        if (out->ready) {
            memcpy(out->file, j->file, sizeof(out->file));
            out->nfile = j->nfile;
        }
        snprintf(out->name, sizeof(out->name), "%s", j->name);
        snprintf(out->error, sizeof(out->error), "%s", j->error);
    }
    pthread_mutex_unlock(&g_lock);
    return j != NULL;
}

int tb_add(const char *link, const char *dir, int conns, const char *password, char *err, size_t errn)
{
    return tb_add_internal(link, dir, conns, password, 0, -1, 0, 0, err, errn);
}

int tb_add_mode(const char *link, const char *dir, int conns, const char *password, int stream_mode, char *err, size_t errn)
{
    return tb_add_internal(link, dir, conns, password, 0, stream_mode, 0, 0, err, errn);
}

int tb_add_managed(const char *link, const char *dir, int conns, const char *password, int stream_mode, char *err, size_t errn)
{
    return tb_add_internal(link, dir, conns, password, 0, stream_mode, 1, 0, err, errn);
}

void tb_set_managed(int id, int managed)
{
    pthread_mutex_lock(&g_lock);
    job_t *j = find(id);
    if (j) {
        j->managed = managed ? 1 : 0;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
}

int tb_add_switched(const char *link, const char *dir, int conns, const char *password, char *err, size_t errn)
{
    return tb_add_internal(link, dir, conns, password, 1, -1, 0, 0, err, errn);
}

int tb_add_torrent_file(const char *name, const unsigned char *data, size_t len, const char *dir, int conns,
                        int stream_mode, char *err, size_t errn)
{
    char key[SETTINGS_KEY_MAX], resolved[FS_PATH_MAX], clean[256] = "upload.torrent", hash[64] = "";
    struct stat st;
    if (!settings_torbox_key(key, sizeof(key))) {
        snprintf(err, errn, "TorBox needs your key: save it in the TorBox box");
        return 0;
    }
    if (!data || len <= 20 || len > 1536 * 1024 || data[0] != 'd') {
        memset(key, 0, sizeof(key));
        snprintf(err, errn, "invalid .torrent file");
        return 0;
    }
    if (!fs_resolve(dir, resolved, sizeof(resolved)) || stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode)) {
        memset(key, 0, sizeof(key));
        snprintf(err, errn, "the folder is outside the allowed drives");
        return 0;
    }
    if (name && name[0]) {
        fs_clean_name(name, clean, sizeof(clean));
        for (char *p = clean; *p; p++)
            if (*p == '"' || *p == '\r' || *p == '\n') *p = '_';
        if (!clean[0]) snprintf(clean, sizeof(clean), "upload.torrent");
    }

    char head[512];
    const char *tail = "\r\n--" BOUNDARY "--\r\n";
    int hlen = snprintf(head, sizeof(head),
                        "--" BOUNDARY "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"%s\"\r\n"
                        "Content-Type: application/x-bittorrent\r\n\r\n", clean);
    size_t tlen = strlen(tail);
    if (hlen <= 0 || (size_t)hlen >= sizeof(head)) {
        memset(key, 0, sizeof(key));
        snprintf(err, errn, "invalid .torrent filename");
        return 0;
    }
    size_t mp_len = (size_t)hlen + len + tlen;
    char *mp = malloc(mp_len);
    char *ans = malloc(SMALL_MAX);
    if (!mp || !ans) {
        free(mp);
        free(ans);
        memset(key, 0, sizeof(key));
        snprintf(err, errn, "out of memory");
        return 0;
    }
    memcpy(mp, head, (size_t)hlen);
    memcpy(mp + hlen, data, len);
    memcpy(mp + hlen + len, tail, tlen);

    int status = 0, torrent_id = 0;
    int answered = call("POST", "/torrents/createtorrent", key, "multipart/form-data; boundary=" BOUNDARY,
                        mp, mp_len, ans, SMALL_MAX, &status, err, errn);
    int ok = answered && tb_parse_created(ans, status, &torrent_id, hash, sizeof(hash), err, errn);
    free(mp);
    free(ans);
    memset(key, 0, sizeof(key));
    if (!ok) return 0;

    pthread_mutex_lock(&g_lock);
    job_t *j = NULL;
    for (int i = 0; i < MAX_JOBS && !j; i++)
        if (!g_job[i].used) j = &g_job[i];
    if (!j) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "there are already %d links waiting for TorBox", MAX_JOBS);
        return 0;
    }
    memset(j, 0, sizeof(*j));
    j->used = 1;
    j->id = g_next_id++;
    j->state = J_WAITING;
    j->stream_mode = stream_mode;
    j->torrent_id = torrent_id;
    j->conns = conns == DL_CONNS_AUTO ? DL_CONNS_AUTO : (conns > 0 && conns <= DL_MAX_CONNS ? conns : TB_CONNS);
    j->web = 0;
    snprintf(j->hash, sizeof(j->hash), "%s", hash);
    snprintf(j->dir, sizeof(j->dir), "%s", resolved);
    snprintf(j->name, sizeof(j->name), "%s", clean);
    size_t nlen = strlen(j->name);
    if (nlen > 8 && !strcasecmp(j->name + nlen - 8, ".torrent")) j->name[nlen - 8] = 0;
    j->next = now_ms();
    int id = j->id;
    save_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("torbox %d: .torrent uploaded (torrent %d%s)", id, torrent_id, torrent_id ? "" : ", queued");
    return id;
}

int tb_pick(int id, const int *ids, int n, char *err, size_t errn)
{
    static tb_file_t files[TB_MAX_FILES];
    char dir[FS_PATH_MAX], orig_link[MAGNET_MAX] = "";
    int torrent_id = 0, conns = 0, stream_mode = -1, web = 0, job_seeds = 0, job_peers = 0, managed = 0;
    pthread_mutex_lock(&g_lock);
    job_t *j = find(id);
    int ok = j && j->state == J_CHOOSE;
    if (ok) {
        memcpy(files, j->file, sizeof(files));
        snprintf(dir, sizeof(dir), "%s", j->dir);
        snprintf(orig_link, sizeof(orig_link), "%s", j->orig_link);
        torrent_id = j->torrent_id;
        conns = j->conns;
        stream_mode = j->stream_mode;
        managed = j->managed;
        web = j->web;
        job_seeds = j->seeds;
        job_peers = j->peers;
    }
    pthread_mutex_unlock(&g_lock);
    if (!ok) {
        snprintf(err, errn, "this download is not waiting for a choice");
        return 0;
    }
    if (n <= 0) {
        snprintf(err, errn, "no file was chosen");
        return 0;
    }
    int added = add_files(id, web, dir, conns, stream_mode, torrent_id, files, ids, n, job_seeds, job_peers, orig_link, managed, err, errn);
    pthread_mutex_lock(&g_lock);
    j = find(id);
    if (j && added) {
        memset(j->orig_link, 0, sizeof(j->orig_link));
        j->used = 0;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    return added > 0;
}

int tb_retry_password(int id, const char *password, char *err, size_t errn)
{
    if (!password || !password[0] || strlen(password) >= sizeof(g_job[0].password)) {
        snprintf(err, errn, "password is required");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    job_t *j = find(id);
    int ok = j && j->web && j->state == J_FAILED && j->need_password && j->link[0];
    if (ok) {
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
    if (ok) log_line("torbox %d: retrying with a password", id);
    return ok;
}

int tb_fallback_direct(int id, char *err, size_t errn)
{
    char *url = malloc(MAGNET_MAX);
    char dir[FS_PATH_MAX];
    int conns = 0;
    if (!url) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    job_t *j = find(id);
    int ok = j && j->web && j->state == J_FAILED && j->orig_link[0];
    if (ok) {
        snprintf(url, MAGNET_MAX, "%s", j->orig_link);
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
    int dl_id = dl_add(url, dir, NULL, conns == DL_CONNS_AUTO ? DL_CONNS_AUTO : (conns > 0 ? conns : TB_CONNS), 1, NULL, err, errn);
    memset(url, 0, MAGNET_MAX);
    free(url);
    if (!dl_id) return 0;
    pthread_mutex_lock(&g_lock);
    j = find(id);
    if (j) {
        memset(j->password, 0, sizeof(j->password));
        j->link[0] = 0;
        j->orig_link[0] = 0;
        j->used = 0;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    log_line("torbox %d: moved to direct download %d", id, dl_id);
    return 1;
}

int tb_switch_realdebrid(int id, char *err, size_t errn)
{
    char *url = malloc(MAGNET_MAX);
    char dir[FS_PATH_MAX];
    int conns = 0;
    if (!url) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    job_t *j = find(id);
    int ok = j && j->web && j->state == J_FAILED && j->orig_link[0];
    if (ok) {
        snprintf(url, MAGNET_MAX, "%s", j->orig_link);
        snprintf(dir, sizeof(dir), "%s", j->dir);
        conns = j->conns;
    } else {
        snprintf(err, errn, "this link cannot be moved to Real-Debrid");
    }
    pthread_mutex_unlock(&g_lock);
    if (!ok) {
        free(url);
        return 0;
    }
    int rid = rd_add_switched(url, dir, conns, NULL, err, errn);
    memset(url, 0, MAGNET_MAX);
    free(url);
    if (!rid) return 0;
    pthread_mutex_lock(&g_lock);
    j = find(id);
    if (j) {
        memset(j->password, 0, sizeof(j->password));
        j->link[0] = 0;
        j->orig_link[0] = 0;
        j->used = 0;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    log_line("torbox %d: switched to Real-Debrid job %d", id, rid);
    return 1;
}

int tb_remove(int id)
{
    pthread_mutex_lock(&g_lock);
    job_t *j = find(id);
    if (j) {
        memset(j->password, 0, sizeof(j->password));
        j->link[0] = 0;
        j->orig_link[0] = 0;
        j->used = 0;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    if (j) log_line("torbox %d: removed from the list", id);
    return j != NULL;
}

int tb_is_active(void)
{
    int active = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_JOBS && !active; i++) active = g_job[i].used && (g_job[i].state == J_ADDING || g_job[i].state == J_WAITING || (g_job[i].held_back && g_job[i].state == J_CHOOSE));
    pthread_mutex_unlock(&g_lock);
    return active;
}

void tb_json(jb_t *b)
{
    char rd_chk[8];
    int has_rd = settings_rd_token(rd_chk, sizeof(rd_chk));
    pthread_mutex_lock(&g_lock);
    jb_printf(b, "\"torbox\":[");
    int first = 1;
    for (int i = 0; i < MAX_JOBS; i++) {
        const job_t *j = &g_job[i];
        if (!j->used || j->held_back) continue;
        char host[96] = "";
        if (j->web) host_of(j->orig_link[0] ? j->orig_link : j->link, host, sizeof(host));
        jb_printf(b, "%s{\"id\":%d,\"name\":", first ? "" : ",", j->id);
        jb_str(b, j->name);
        jb_printf(b, ",\"state\":\"%s\",\"progress\":%.3f,\"size\":%lld,\"speed\":%lld,\"web\":%s,\"seeds\":%d,\"peers\":%d,\"host\":",
                  k_state[j->state], j->progress, j->size, j->speed,
                  j->web ? "true" : "false", j->seeds, j->peers);
        jb_str(b, host);
        jb_printf(b, ",\"finalizing\":%s,\"managed\":%s,\"need_password\":%s,\"can_direct\":%s,\"can_switch_rd\":%s,\"tb_state\":",
                  j->finalizing ? "true" : "false",
                  j->managed ? "true" : "false",
                  j->need_password ? "true" : "false",
                  (j->web && j->state == J_FAILED && j->orig_link[0]) ? "true" : "false",
                  (has_rd && j->web && j->state == J_FAILED && j->orig_link[0]) ? "true" : "false");
        jb_str(b, j->tb_state);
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

#define LIB_MAX_ITEMS 64

static int append_library_kind(jb_t *b, const char *kind, const char *path, const char *key,
                               char *ans, tb_torrent_t *t, int *count, int *first, char *err, size_t errn)
{
    int status = 0;
    const char *data = NULL, *item = NULL;
    if (!call("GET", path, key, NULL, NULL, 0, ans, ANSWER_MAX, &status, err, errn)) return 0;
    if (!tb_parse_answer(ans, status, &data, err, errn)) return 0;
    if (!data || *data != '[') return 1;
    for (const char *p = data; *count < LIB_MAX_ITEMS && (p = json_next(p, &item)) != NULL;) {
        if (*item != '{' || !tb_parse_torrent(item, t) || t->id <= 0 || !t->name[0]) continue;
        int ready = t->finished && t->present && t->nfile > 0;
        jb_printf(b, "%s{\"id\":%d,\"kind\":\"%s\",\"name\":", *first ? "" : ",", t->id, kind);
        jb_str(b, t->name);
        jb_printf(b, ",\"state\":");
        jb_str(b, t->state);
        jb_printf(b, ",\"size\":%lld,\"progress\":%.3f,\"seeds\":%d,\"peers\":%d,\"ready\":%s,\"files\":[",
                  t->size, t->progress, t->seeds, t->peers, ready ? "true" : "false");
        for (int k = 0; k < t->nfile; k++) {
            jb_printf(b, "%s{\"id\":%d,\"size\":%lld,\"name\":", k ? "," : "", t->file[k].id, t->file[k].size);
            jb_str(b, t->file[k].name);
            jb_printf(b, "}");
        }
        jb_printf(b, "]}");
        *first = 0;
        (*count)++;
    }
    return 1;
}

/* Listings hold a few dozen links; this many is far past any of them. */
#define HELD_MAX 400
#define HELD_ANSWER_MAX (2 * 1024 * 1024)

static void held_file(const char *file, jb_t *b, int first)
{
    char name[256] = "";
    if (!json_str(file, "short_name", name, sizeof(name)) || !name[0]) json_str(file, "name", name, sizeof(name));
    const char *slash = strrchr(name, '/');
    jb_printf(b, "%s{\"name\":", first ? "" : ",");
    jb_str(b, slash ? slash + 1 : name);
    jb_printf(b, ",\"size\":%lld}", json_num(file, "size", 0));
}

void tb_parse_held(const char *data, const char *urls, jb_t *b)
{
    char hash[33], *url = malloc(MAGNET_MAX);
    const char *p = urls, *item;
    int found = 0, n = 0;
    jb_printf(b, "{\"ok\":true,\"held\":[");
    while (url && data && *data == '{' && p && n++ < HELD_MAX && (p = json_next(p, &item)) != NULL) {
        if (!json_str_at(item, url, MAGNET_MAX)) continue;
        md5_hex(url, strlen(url), hash);
        const char *row = json_get(data, hash);
        if (!row || *row != '{') continue;
        const char *files = json_get(row, "files"), *file;
        int first = 1;
        jb_printf(b, "%s{\"url\":", found++ ? "," : "");
        jb_str(b, url);
        jb_printf(b, ",\"files\":[");
        if (files && *files != '[') files = NULL;
        while (files && (files = json_next(files, &file)) != NULL) {
            if (*file != '{') continue;
            held_file(file, b, first);
            first = 0;
        }
        /* A link with one file is described by itself */
        if (first && json_get(row, "name")) held_file(row, b, 1);
        jb_printf(b, "]}");
    }
    jb_printf(b, "]}");
    free(url);
}

int tb_held_json(const char *body, jb_t *b, char *err, size_t errn)
{
    char key[SETTINGS_KEY_MAX], hash[33];
    const char *urls = json_get(body, "urls"), *p = urls, *item, *data = NULL;
    int n = 0, status = 0, ok = 0;
    jb_t ask;
    if (!urls || *urls != '[') {
        snprintf(err, errn, "urls is required");
        return 0;
    }
    if (!settings_torbox_key(key, sizeof(key))) {
        snprintf(err, errn, "TorBox needs your key: save it in the TorBox box");
        return 0;
    }
    char *ans = malloc(HELD_ANSWER_MAX), *url = malloc(MAGNET_MAX);
    jb_init(&ask);
    jb_printf(&ask, "{\"hashes\":[");
    while (url && n < HELD_MAX && (p = json_next(p, &item)) != NULL) {
        if (!json_str_at(item, url, MAGNET_MAX) || !tb_web_link_ok(url)) continue;
        md5_hex(url, strlen(url), hash);
        jb_printf(&ask, "%s\"%s\"", n++ ? "," : "", hash);
    }
    jb_printf(&ask, "]}");
    if (!ans || !url || ask.failed) snprintf(err, errn, "out of memory");
    else if (!n) ok = 1;
    else ok = call("POST", "/webdl/checkcached?format=object&list_files=true", key, "application/json", ask.buf, ask.len,
                   ans, HELD_ANSWER_MAX, &status, err, errn) && tb_parse_answer(ans, status, &data, err, errn);
    if (ok) tb_parse_held(data, urls, b);
    memset(key, 0, sizeof(key));
    jb_free(&ask);
    free(ans);
    free(url);
    return ok;
}

int tb_library_json(jb_t *b, char *err, size_t errn)
{
    char key[SETTINGS_KEY_MAX], err1[192] = "", err2[192] = "";
    if (!settings_torbox_key(key, sizeof(key))) {
        snprintf(err, errn, "TorBox needs your key: save it in the TorBox box");
        return 0;
    }
    char *ans = malloc(ANSWER_MAX);
    tb_torrent_t *t = calloc(1, sizeof(*t));
    if (!ans || !t) {
        free(ans);
        free(t);
        memset(key, 0, sizeof(key));
        snprintf(err, errn, "out of memory");
        return 0;
    }
    int count = 0, first = 1;
    jb_printf(b, "{\"ok\":true,\"items\":[");
    int ok1 = append_library_kind(b, "webdl", "/webdl/mylist?bypass_cache=true", key, ans, t, &count, &first, err1, sizeof(err1));
    int ok2 = append_library_kind(b, "torrent", "/torrents/mylist?bypass_cache=true", key, ans, t, &count, &first, err2, sizeof(err2));
    jb_printf(b, "]}");
    free(ans);
    free(t);
    memset(key, 0, sizeof(key));
    if (!ok1 && !ok2) {
        snprintf(err, errn, "%s", err1[0] ? err1 : err2[0] ? err2 : "TorBox did not answer");
        return 0;
    }
    if (b->failed) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    log_line("torbox: library listed %d item(s)", count);
    return 1;
}

int tb_library_download(const char *kind, int item_id, const int *file_ids, int nfiles, const char *dir, int conns,
                        int stream_mode, char *err, size_t errn)
{
    char key[SETTINGS_KEY_MAX], resolved[FS_PATH_MAX], path[128];
    struct stat st;
    int web = kind && !strcmp(kind, "webdl") ? 1 : kind && !strcmp(kind, "torrent") ? 0 : -1;
    if (web < 0 || item_id <= 0) {
        snprintf(err, errn, "kind and id are required");
        return 0;
    }
    if (!settings_torbox_key(key, sizeof(key))) {
        snprintf(err, errn, "TorBox needs your key: save it in the TorBox box");
        return 0;
    }
    if (!fs_resolve(dir, resolved, sizeof(resolved)) || stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode)) {
        memset(key, 0, sizeof(key));
        snprintf(err, errn, "the folder is outside the allowed drives");
        return 0;
    }
    char *ans = malloc(ANSWER_MAX);
    tb_torrent_t *t = calloc(1, sizeof(*t));
    int *pick_ids = malloc(sizeof(int) * TB_MAX_FILES);
    if (!ans || !t || !pick_ids) {
        free(ans);
        free(t);
        free(pick_ids);
        memset(key, 0, sizeof(key));
        snprintf(err, errn, "out of memory");
        return 0;
    }
    int status = 0, added = 0;
    const char *data = NULL, *obj = NULL;
    snprintf(path, sizeof(path), "%s?id=%d&bypass_cache=true", web ? "/webdl/mylist" : "/torrents/mylist", item_id);
    int ok = call("GET", path, key, NULL, NULL, 0, ans, ANSWER_MAX, &status, err, errn) &&
             tb_parse_answer(ans, status, &data, err, errn);
    if (ok) {
        if (data && *data == '[') json_next(data, &obj);
        else obj = data;
        if (!obj || !tb_parse_torrent(obj, t)) {
            snprintf(err, errn, "the torrent is no longer in the TorBox account");
            ok = 0;
        } else if (!(t->finished && t->present && t->nfile > 0)) {
            snprintf(err, errn, "this item is not ready in TorBox yet");
            ok = 0;
        }
    }
    if (ok) {
        int npick = 0;
        if (nfiles > 0 && file_ids) {
            for (int i = 0; i < nfiles && npick < TB_MAX_FILES; i++) pick_ids[npick++] = file_ids[i];
        } else {
            for (int i = 0; i < t->nfile && npick < TB_MAX_FILES; i++) pick_ids[npick++] = t->file[i].id;
        }
        added = add_files(0, web, resolved, conns, stream_mode, t->id, t->file, pick_ids, npick, t->seeds, t->peers, NULL, 0, err, errn);
        if (!added && !err[0]) snprintf(err, errn, "no matching file was found");
    }
    free(ans);
    free(t);
    free(pick_ids);
    memset(key, 0, sizeof(key));
    return added;
}

int tb_library_delete(const char *kind, int item_id, char *err, size_t errn)
{
    char key[SETTINGS_KEY_MAX], req[128];
    int web = kind && !strcmp(kind, "webdl") ? 1 : kind && !strcmp(kind, "torrent") ? 0 : -1;
    if (web < 0 || item_id <= 0) {
        snprintf(err, errn, "kind and id are required");
        return 0;
    }
    if (!settings_torbox_key(key, sizeof(key))) {
        snprintf(err, errn, "TorBox needs your key: save it in the TorBox box");
        return 0;
    }
    const char *path = web ? "/webdl/controlwebdownload" : "/torrents/controltorrent";
    int rlen = web ? snprintf(req, sizeof(req), "{\"webdl_id\":%d,\"operation\":\"delete\"}", item_id)
                   : snprintf(req, sizeof(req), "{\"torrent_id\":%d,\"operation\":\"delete\"}", item_id);
    char *ans = malloc(SMALL_MAX);
    if (!ans) {
        memset(key, 0, sizeof(key));
        snprintf(err, errn, "out of memory");
        return 0;
    }
    int status = 0;
    const char *data = NULL;
    int ok = rlen > 0 && (size_t)rlen < sizeof(req) &&
             call("POST", path, key, "application/json", req, (size_t)rlen, ans, SMALL_MAX, &status, err, errn) &&
             tb_parse_answer(ans, status, &data, err, errn);
    free(ans);
    memset(key, 0, sizeof(key));
    if (ok) log_line("torbox: deleted library %s %d", kind, item_id);
    return ok;
}

/* ---------- live hoster status cache ---------- */
#define TB_H_UP_MAX   384
#define TB_H_DOWN_MAX 192
#define TB_H_TTL_MS   (30LL * 60 * 1000)

static pthread_mutex_t g_hlock = PTHREAD_MUTEX_INITIALIZER;
static char g_h_up[TB_H_UP_MAX][64], g_h_down[TB_H_DOWN_MAX][64];
static int g_h_nup, g_h_ndown;
static long long g_h_fetched;

static void tb_h_add_uniq(char list[][64], int *count, int max, const char *dom)
{
    char low[64];
    size_t len = dom ? strlen(dom) : 0;
    if (!len || len >= sizeof(low)) return;
    for (size_t i = 0; i < len; i++) low[i] = (char)tolower((unsigned char)dom[i]);
    low[len] = 0;
    if (!strncmp(low, "www.", 4)) memmove(low, low + 4, strlen(low + 4) + 1);
    for (int i = 0; i < *count; i++)
        if (!strcmp(list[i], low)) return;
    if (*count < max) snprintf(list[(*count)++], 64, "%s", low);
}

static void tb_h_add_with_mirrors(char list[][64], int *count, int max, const char *dom)
{
    tb_h_add_uniq(list, count, max, dom);
    if (!strcasecmp(dom, "vikingfile.com")) {
        static const char *const m[] = { "vik1ngf1le.online", "vik1ngfile.online", "vik1ngf1le.site",
                                         "vik1ngfile.site", "vikingf1le.us.to", "vik1ngf1le.us.to" };
        for (size_t i = 0; i < sizeof(m) / sizeof(m[0]); i++) tb_h_add_uniq(list, count, max, m[i]);
    } else if (!strcasecmp(dom, "1fichier.com")) {
        static const char *const m[] = { "alterupload.com", "desfichiers.com", "desfichiers.net",
                                         "dfichiers.com", "megadl.fr", "dl4free.com" };
        for (size_t i = 0; i < sizeof(m) / sizeof(m[0]); i++) tb_h_add_uniq(list, count, max, m[i]);
    } else if (!strcasecmp(dom, "pixeldrain.com")) {
        tb_h_add_uniq(list, count, max, "pixeldrain.dev");
        tb_h_add_uniq(list, count, max, "pixeldrain.net");
    } else if (!strcasecmp(dom, "buzzheavier.com")) {
        tb_h_add_uniq(list, count, max, "bzzhr.to");
        tb_h_add_uniq(list, count, max, "bzzhr.co");
    }
}

void tb_hosters_json(jb_t *b, int force_refresh)
{
    char key[SETTINGS_KEY_MAX];
    if (!settings_torbox_key(key, sizeof(key))) {
        jb_printf(b, "{\"live\":false,\"up\":[],\"down\":[]}");
        return;
    }
    pthread_mutex_lock(&g_hlock);
    long long now = now_ms();
    int stale = force_refresh || !g_h_fetched || (now - g_h_fetched > TB_H_TTL_MS);
    if (stale) {
        char *ans = malloc(ANSWER_MAX);
        if (ans) {
            int status = 0;
            char err[192] = "";
            const char *data = NULL, *item = NULL;
            if (call("GET", "/webdl/hosters", key, NULL, NULL, 0, ans, ANSWER_MAX, &status, err, sizeof(err)) &&
                tb_parse_answer(ans, status, &data, err, sizeof(err)) && data && *data == '[') {
                g_h_nup = 0;
                g_h_ndown = 0;
                for (const char *p = data; (p = json_next(p, &item)) != NULL;) {
                    if (*item != '{') continue;
                    int up = json_bool(item, "status", 0);
                    const char *dp = json_get(item, "domains"), *ditem = NULL;
                    if (!dp || *dp != '[') continue;
                    while ((dp = json_next(dp, &ditem)) != NULL) {
                        char dom[64] = "";
                        if (!json_str_at(ditem, dom, sizeof(dom)) || !dom[0]) continue;
                        if (up) tb_h_add_with_mirrors(g_h_up, &g_h_nup, TB_H_UP_MAX, dom);
                        else tb_h_add_with_mirrors(g_h_down, &g_h_ndown, TB_H_DOWN_MAX, dom);
                    }
                }
                g_h_fetched = now;
                log_line("torbox: hosters refreshed (%d up, %d down)", g_h_nup, g_h_ndown);
            }
            free(ans);
        }
    }
    memset(key, 0, sizeof(key));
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

int tb_resolve_direct(const char *link, const char *password, char *out_url, size_t un, long long *out_size,
                      char *err, size_t errn)
{
    char key[SETTINGS_KEY_MAX];
    if (!link || !link[0]) {
        snprintf(err, errn, "empty link");
        return 0;
    }
    if (!settings_torbox_key(key, sizeof(key))) {
        snprintf(err, errn, "TorBox is not connected");
        return 0;
    }
    char *norm = malloc(MAGNET_MAX);
    char *body = malloc(MAGNET_MAX + 1024);
    char *ans = malloc(ANSWER_MAX);
    tb_torrent_t *t = calloc(1, sizeof(*t));
    if (!norm || !body || !ans || !t) {
        free(norm); free(body); free(ans); free(t);
        memset(key, 0, sizeof(key));
        snprintf(err, errn, "out of memory");
        return 0;
    }
    tb_normalize_web_link(link, norm, MAGNET_MAX);
    int len = 0;
    if (password && password[0]) {
        len = snprintf(body, MAGNET_MAX + 1024,
                       "--" BOUNDARY "\r\nContent-Disposition: form-data; name=\"link\"\r\n\r\n%s\r\n"
                       "--" BOUNDARY "\r\nContent-Disposition: form-data; name=\"password\"\r\n\r\n%s\r\n"
                       "--" BOUNDARY "--\r\n",
                       norm, password);
    } else {
        len = snprintf(body, MAGNET_MAX + 1024,
                       "--" BOUNDARY "\r\nContent-Disposition: form-data; name=\"link\"\r\n\r\n%s\r\n"
                       "--" BOUNDARY "--\r\n",
                       norm);
    }
    int status = 0, web_id = 0, ok = 0;
    char hash[64] = "";
    int answered = call("POST", "/webdl/createwebdownload", key,
                        "multipart/form-data; boundary=" BOUNDARY, body, (size_t)len,
                        ans, ANSWER_MAX, &status, err, errn);
    if (answered && tb_parse_created(ans, status, &web_id, hash, sizeof(hash), err, errn) && web_id > 0) {
        char path[256];
        snprintf(path, sizeof(path), "/webdl/mylist?id=%d&bypass_cache=true", web_id);
        for (int tries = 0; tries < 6; tries++) {
            const char *data = NULL, *obj = NULL;
            if (call("GET", path, key, NULL, NULL, 0, ans, ANSWER_MAX, &status, err, errn) &&
                tb_parse_answer(ans, status, &data, err, errn)) {
                if (data && *data == '[') json_next(data, &obj);
                else obj = data;
                if (obj && tb_parse_torrent(obj, t) && t->finished && t->present && t->nfile > 0) {
                    char req_path[512];
                    snprintf(req_path, sizeof(req_path), "/webdl/requestdl?web_id=%d&file_id=%d&token=%s",
                             t->id, t->file[0].id, key);
                    if (call("GET", req_path, NULL, NULL, NULL, 0, ans, ANSWER_MAX, &status, err, errn) &&
                        tb_parse_link(ans, status, out_url, un, err, errn)) {
                        if (out_size) *out_size = t->file[0].size > 0 ? t->file[0].size : t->size;
                        ok = 1;
                    }
                    memset(req_path, 0, sizeof(req_path));
                    break;
                }
            }
            sleep_ms(1500);
        }
        if (!ok && !err[0]) snprintf(err, errn, "TorBox has not finished caching this link yet");
    }
    memset(body, 0, MAGNET_MAX + 1024);
    memset(key, 0, sizeof(key));
    free(norm); free(body); free(ans); free(t);
    return ok;
}

int tb_get_status(int id, char *state_out, size_t sn, int *dl_id_out, int *stream_out, char *err_out, size_t en)
{
    if (dl_id_out) *dl_id_out = 0;
    if (stream_out) *stream_out = 0;
    if (err_out && en) err_out[0] = 0;
    if (id <= 0) return 0;
    pthread_mutex_lock(&g_lock);
    job_t *j = find(id);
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
