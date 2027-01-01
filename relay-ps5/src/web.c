#include "web.h"
#include "catch.h"
#include "dl.h"
#include "easysetup.h"
#include "exhistory.h"
#include "extract.h"
#include "fs.h"
#include "history.h"
#include "saved.h"
#include "homebrew.h"
#include "http.h"
#include "json.h"
#include "library.h"
#include "log.h"
#include "pkg.h"
#include "platform.h"
#include "precheck.h"
#include "rest.h"
#include "settings.h"
#include "stream.h"
#include "grab.h"
#include "torbox.h"
#include "updates.h"
#include "torrent.h"
#include "after.h"
#include "alldebrid.h"
#include "catalog.h"
#include "realdebrid.h"
#include "ui_text.h"
#include "util.h"
#include "version.h"
#include "web_index.h"  /* generated from web/index.html by tools/embed_web.py */
#include "web_start.h"  /* generated from web/start.html */
/* The themes' art, generated from web/art/ */
#include "art_app_png.h"
#include "art_archivo_ttf.h"
#include "art_manifest_json.h"
#include "art_mark_png.h"
#include "art_mono_ttf.h"
#include "art_runners_jpg.h"

#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define LOG_TAIL  32768
#define HEAD_MAX  16384
#define BODY_MAX  (2 * 1024 * 1024)
#define MAX_PATHS 256

static struct {
    int fd, port;
    pthread_t thread;
    volatile int running, exit_asked;
    long long started;
    char log_path[200];
    long long phone;            /* when a phone last asked for the state */
} g_web = { .fd = -1 };

static void write_all(int fd, const void *buf, size_t len)
{
    const char *p = buf;
    while (len > 0) {
        ssize_t w = write(fd, p, len);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return;
        p += w;
        len -= (size_t)w;
    }
}

/* Answers the browser may keep: the tile's start page and its AppCache manifest. A no-store answer
 * can stop WebKit caching them (BlueBird, after HearBridge). extra is more header lines, or NULL. */
static void respond_cacheable(int fd, const char *type, const char *extra, const void *body, size_t len)
{
    char hdr[320];
    int n = snprintf(hdr, sizeof(hdr), "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %zu\r\n%sConnection: close\r\n\r\n",
                     type, len, extra ? extra : "");
    write_all(fd, hdr, (size_t)n);
    write_all(fd, body, len);
}

/* The start page's manifest. Its comment changes with the page, so WebKit refreshes its copy. */
static void send_manifest(int fd)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < HTML_START_LEN; i++) h = (h ^ (uint8_t)HTML_START[i]) * 16777619u;
    char m[200];
    int n = snprintf(m, sizeof(m), "CACHE MANIFEST\n# Relay PS5 %s build %d start page %08x\n\nCACHE:\n/start\n\nNETWORK:\n*\n",
                     RELAY_PS5_VERSION, RELAY_PS5_BUILD, (unsigned)h);
    respond_cacheable(fd, "text/cache-manifest", NULL, m, (size_t)n);
}

static void respond(int fd, int code, const char *type, const char *extra, const void *body, size_t len);

/* The page's font and pictures. Served as files: as data URIs in CSS, art never showed on the PS5 (PS5, 18 Dec). */
static void send_art(int fd, const char *name)
{
    static const struct {
        const char *name, *data;
        size_t len;
    } art[] = {
        { "app.png", ART_app, ART_APP_LEN },
        { "archivo.ttf", ART_archivo, ART_ARCHIVO_LEN },
        { "manifest.json", ART_manifest, ART_MANIFEST_LEN },
        { "mark.png", ART_mark, ART_MARK_LEN },
        { "mono.ttf", ART_mono, ART_MONO_LEN },
        { "runners.jpg", ART_runners, ART_RUNNERS_LEN },
    };
    for (size_t i = 0; i < sizeof(art) / sizeof(art[0]); i++)
        if (!strcmp(name, art[i].name)) {
            log_line("web: art %s asked", name);
            respond_cacheable(fd, strstr(name, ".png") ? "image/png" : strstr(name, ".ttf") ? "font/ttf" : strstr(name, ".json") ? "application/manifest+json" : "image/jpeg", "Cache-Control: max-age=86400\r\n",
                              art[i].data, art[i].len);
            return;
        }
    respond(fd, 404, "text/plain", NULL, "not found", 9);
}

static void respond(int fd, int code, const char *type, const char *extra, const void *body, size_t len)
{
    char hdr[512];
    const char *text = code == 200 ? "OK" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : code == 409 ? "Conflict" : "Bad Request";
    int n = snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\n"
                     "%sConnection: close\r\n\r\n",
                     code, text, type, len, extra ? extra : "");
    write_all(fd, hdr, (size_t)n);
    if (len) write_all(fd, body, len);
}

static void respond_json(int fd, int code, jb_t *b)
{
    if (b->failed) respond(fd, 500, "text/plain", NULL, "out of memory", 13);
    else respond(fd, code, "application/json", NULL, b->buf, b->len);
}

/* {"ok":true} or {"ok":false,"error":"..."} */
static void respond_result(int fd, int ok, const char *err)
{
    jb_t b;
    jb_init(&b);
    if (ok) {
        jb_printf(&b, "{\"ok\":true}");
    } else {
        jb_printf(&b, "{\"ok\":false,\"error\":");
        jb_str(&b, err && err[0] ? err : "not possible now");
        jb_printf(&b, "}");
    }
    respond_json(fd, ok ? 200 : 409, &b);
    jb_free(&b);
}

/* The value of key in a query string, URL-decoded */
static int query_get(const char *query, const char *key, char *out, size_t cap)
{
    size_t klen = strlen(key);
    for (const char *p = query; p && *p;) {
        if (!strncmp(p, key, klen) && p[klen] == '=') {
            p += klen + 1;
            size_t o = 0;
            while (*p && *p != '&' && o + 1 < cap) {
                if (*p == '%' && p[1] && p[2]) {
                    char hex[3] = { p[1], p[2], 0 };
                    out[o++] = (char)strtol(hex, NULL, 16);
                    p += 3;
                } else {
                    out[o++] = *p == '+' ? ' ' : *p;
                    p++;
                }
            }
            out[o] = 0;
            return 1;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return 0;
}

#define PHONE_MS 6000

static void send_state(int fd, const char *head)
{
    char agent[256];
    if (http_header(head, strlen(head), "User-Agent", agent, sizeof(agent)) &&
        (strstr(agent, "iPhone") || strstr(agent, "Android") || strstr(agent, "Mobile")))
        g_web.phone = now_ms();
    jb_t b;
    char ip[64] = "", address[96] = "", firmware[16];
    platform_firmware(firmware, sizeof(firmware));
    if (local_ipv4(ip, sizeof(ip))) snprintf(address, sizeof(address), "http://%s:%d", ip, g_web.port);
    jb_init(&b);
    jb_printf(&b, "{\"version\":\"%s\",\"build\":%d,\"platform\":\"%s\",\"firmware\":\"%s\",\"lang\":\"%s\",\"uptime\":%lld,\"roots_loaded\":%d,\"phone\":%s,\"address\":",
              RELAY_PS5_VERSION, RELAY_PS5_BUILD, platform_target(), firmware, ui_lang_code(), (now_ms() - g_web.started) / 1000, http_roots_loaded(),
              g_web.phone && now_ms() - g_web.phone < PHONE_MS ? "true" : "false");
    jb_str(&b, address);
    jb_printf(&b, ",");
    dl_state_json(&b);
    jb_printf(&b, ",");
    settings_json(&b);
    jb_printf(&b, ",");
    fs_job_json(&b);
    jb_printf(&b, ",");
    catch_json(&b);
    jb_printf(&b, ",");
    tb_json(&b);
    jb_printf(&b, ",");
    grab_json(&b);
    jb_printf(&b, ",");
    tb_auth_json(&b);
    jb_printf(&b, ",");
    rd_json(&b);
    jb_printf(&b, ",");
    rd_auth_json(&b);
    jb_printf(&b, ",");
    rd_info_json(&b);
    jb_printf(&b, ",");
    ad_json(&b);
    jb_printf(&b, ",");
    ad_auth_json(&b);
    jb_printf(&b, ",");
    tor_state_json(&b);
    jb_printf(&b, ",");
    stream_json(&b);
    jb_printf(&b, ",");
    easysetup_json(&b);
    jb_printf(&b, ",");
    after_json(&b);
    jb_printf(&b, ",");
    library_json(&b);
    jb_printf(&b, ",");
    rest_json(&b);
    jb_printf(&b, ",\"pkg_active\":%s,\"support\":%s}", pkg_is_active() ? "true" : "false",
              settings_support_due(history_done_count(), (long long)time(NULL)) ? "true" : "false");
    respond_json(fd, 200, &b);
    jb_free(&b);
}

static void send_log(int fd, const char *query)
{
    static char buf[LOG_TAIL];
    char since_s[24];
    struct stat st;
    long size = stat(g_web.log_path, &st) == 0 ? (long)st.st_size : 0;
    long from = size > LOG_TAIL ? size - LOG_TAIL : 0;
    if (query_get(query, "since", since_s, sizeof(since_s))) {
        long since = atol(since_s);
        /* An older offset reads on from there, so the report can take more than the last 32 KB */
        if (since >= 0 && since <= size) from = since;
    }
    size_t got = 0;
    FILE *f = fopen(g_web.log_path, "rb");
    if (f) {
        fseek(f, from, SEEK_SET);
        got = fread(buf, 1, sizeof(buf), f);
        fclose(f);
    }
    char extra[64];
    snprintf(extra, sizeof(extra), "X-Log-Offset: %ld\r\n", from + (long)got);
    respond(fd, 200, "text/plain; charset=utf-8", extra, buf, got);
}

/* GET, POST and DELETE /api/saved[/<id>[/done]]: links kept to download later */
static void api_saved(int fd, const char *method, const char *rest, const char *body)
{
    static char url[HTTP_URL_MAX], note[SAVED_NOTE_MAX + 1];
    char err[128] = "";
    const char *tail = strchr(rest, '/');
    int id = atoi(rest);
    int is_get = !strcmp(method, "GET"), is_post = !strcmp(method, "POST"), is_delete = !strcmp(method, "DELETE");
    int done = is_post && tail && !strcmp(tail, "/done");
    if (is_get && !rest[0]) {
        jb_t b;
        jb_init(&b);
        saved_json(&b);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (is_delete && rest[0] && !tail) {
        respond_result(fd, saved_remove(id), "no such link");
    } else if (done) {
        respond_result(fd, saved_mark_downloaded(id), "no such link");
    } else if (is_post && !tail) {
        if (!json_str(body, "url", url, sizeof(url))) {
            respond_result(fd, 0, "url is required");
            return;
        }
        if (!json_str(body, "note", note, sizeof(note))) note[0] = 0;
        if (rest[0]) {
            respond_result(fd, saved_edit(id, url, note, err, sizeof(err)), err);
            return;
        }
        int added = saved_add(url, note, err, sizeof(err));
        if (!added) {
            respond_result(fd, 0, err);
            return;
        }
        jb_t b;
        jb_init(&b);
        jb_printf(&b, "{\"ok\":true,\"id\":%d}", added);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else {
        respond(fd, 400, "text/plain", NULL, "bad request", 11);
    }
}

/* The strings of a JSON array of strings, copied into one block; returns how many */
static int string_list(const char *arr, char ***out)
{
    const char *p = arr, *item;
    int n = 0;
    char **list = calloc(MAX_PATHS, sizeof(char *));
    if (!list) return 0;
    while (p && n < MAX_PATHS && (p = json_next(p, &item)) != NULL) {
        list[n] = malloc(FS_PATH_MAX);
        if (!list[n] || !json_str_at(item, list[n], FS_PATH_MAX)) {
            free(list[n]);
            break;
        }
        n++;
    }
    *out = list;
    return n;
}

static void free_list(char **list, int n)
{
    for (int i = 0; i < n; i++) free(list[i]);
    free(list);
}

/* The headers given with a link. Returns 1 with *opts set (NULL when none was given), or 0 with err set. */
static int read_opts(const char *body, const http_opts_t **opts, char *err, size_t errn)
{
    static http_opts_t o;
    static char v[sizeof(o.cookie) + 1];
    static const struct { const char *key; char *to; size_t size; } f[] = {
        { "cookie", o.cookie, sizeof(o.cookie) }, { "auth", o.auth, sizeof(o.auth) },
        { "referer", o.referer, sizeof(o.referer) }, { "agent", o.agent, sizeof(o.agent) },
    };
    memset(&o, 0, sizeof(o));
    *opts = NULL;
    for (int i = 0; i < 4; i++) {
        json_str(body, f[i].key, v, sizeof(v));
        if (strlen(v) >= f[i].size) {
            snprintf(err, errn, "the %s is too long", f[i].key);
            return 0;
        }
        snprintf(f[i].to, f[i].size, "%s", v);
        if (v[0]) *opts = &o;
    }
    return 1;
}

static void api_downloads(int fd, const char *method, const char *rest, const char *body)
{
    /* static: one request at a time, and a link can be long */
    static char url[HTTP_URL_MAX];
    char err[192] = "", dir[FS_PATH_MAX], name[256];
    const http_opts_t *opts;
    if (!rest[0]) {
        if (strcmp(method, "POST") != 0) {
            respond(fd, 400, "text/plain", NULL, "use POST", 8);
            return;
        }
        if (!json_str(body, "url", url, sizeof(url)) || !json_str(body, "dir", dir, sizeof(dir))) {
            respond_result(fd, 0, "url and dir are required");
            return;
        }
        json_str(body, "name", name, sizeof(name));
        int id = !read_opts(body, &opts, err, sizeof(err)) ? 0 :
                 dl_add(url, dir, name, (int)json_num(body, "connections", 0), json_bool(body, "insecure", 1), opts, err, sizeof(err));
        if (!id) {
            jb_t b;
            jb_init(&b);
            jb_printf(&b, "{\"ok\":false,\"error\":");
            jb_str(&b, err);
            jb_printf(&b, "}");
            respond_json(fd, 400, &b);
            jb_free(&b);
            return;
        }
        jb_t b;
        jb_init(&b);
        jb_printf(&b, "{\"ok\":true,\"id\":%d}", id);
        respond_json(fd, 200, &b);
        jb_free(&b);
        return;
    }
    int id = atoi(rest);
    const char *action = strchr(rest, '/');
    if (!strcmp(method, "DELETE") && !action) {
        int ok = dl_remove(id);
        easysetup_cancel_if_owned(id, 0);
        respond_result(fd, ok, "no such download");
    } else if (strcmp(method, "POST") != 0 || !action) {
        respond(fd, 404, "text/plain", NULL, "not found", 9);
    } else if (!strcmp(action, "/pause")) {
        respond_result(fd, dl_pause(id), NULL);
    } else if (!strcmp(action, "/resume")) {
        respond_result(fd, dl_resume(id), NULL);
    } else if (!strcmp(action, "/retry")) {
        int insec = json_get(body, "insecure") ? json_bool(body, "insecure", 0) : -1;
        int ok = json_bool(body, "force", 0) ? dl_retry_force(id, insec) : dl_retry(id, insec);
        respond_result(fd, ok, NULL);
    } else if (!strcmp(action, "/url")) {
        int ok = json_str(body, "url", url, sizeof(url)) && read_opts(body, &opts, err, sizeof(err)) &&
                 dl_set_url(id, url, opts, 1, err, sizeof(err));
        respond_result(fd, ok, err[0] ? err : "url is required");
    } else if (!strcmp(action, "/switch-provider")) {
        char prov[16] = "", pw[256] = "";
        url[0] = 0;
        json_str(body, "provider", prov, sizeof(prov));
        json_str(body, "url", url, sizeof(url));
        json_str(body, "password", pw, sizeof(pw));
        int ok = dl_switch_provider(id, prov, url[0] ? url : NULL, pw[0] ? pw : NULL, err, sizeof(err));
        memset(pw, 0, sizeof(pw));
        respond_result(fd, ok, err[0] ? err : "could not switch provider");
    } else if (!strcmp(action, "/conns")) {
        int c = (int)json_num(body, "connections", 0);
        respond_result(fd, dl_set_conns(id, c), "download not found");
    } else {
        respond(fd, 404, "text/plain", NULL, "not found", 9);
    }
}

static void api_fs(int fd, const char *method, const char *rest, const char *query, const char *body)
{
    char err[192] = "", path[FS_PATH_MAX], name[256], to[FS_PATH_MAX], op[16];
    jb_t b;
    jb_init(&b);
    if (!strcmp(rest, "roots")) {
        fs_roots_json(&b);
        respond_json(fd, 200, &b);
    } else if (!strcmp(rest, "list")) {
        if (!query_get(query, "path", path, sizeof(path)) || !fs_list_json(path, &b, err, sizeof(err)))
            respond_result(fd, 0, err[0] ? err : "path is required");
        else
            respond_json(fd, 200, &b);
    } else if (strcmp(method, "POST") != 0) {
        respond(fd, 400, "text/plain", NULL, "use POST", 8);
    } else if (!strcmp(rest, "mkdir")) {
        respond_result(fd, json_str(body, "path", path, sizeof(path)) && fs_mkdir(path, err, sizeof(err)), err);
    } else if (!strcmp(rest, "rename")) {
        int ok = json_str(body, "path", path, sizeof(path)) && json_str(body, "name", name, sizeof(name)) &&
                 fs_rename(path, name, err, sizeof(err));
        respond_result(fd, ok, err);
    } else if (!strcmp(rest, "paste")) {
        char **list = NULL;
        int n = string_list(json_get(body, "from"), &list);
        int ok = json_str(body, "op", op, sizeof(op)) && json_str(body, "to", to, sizeof(to)) &&
                 (!strcmp(op, "copy") || !strcmp(op, "move")) &&
                 fs_paste(!strcmp(op, "move"), (const char *const *)list, n, to, err, sizeof(err));
        free_list(list, n);
        respond_result(fd, ok, err[0] ? err : "op, from and to are required");
    } else if (!strcmp(rest, "delete")) {
        char **list = NULL;
        int n = string_list(json_get(body, "paths"), &list);
        int ok = fs_delete((const char *const *)list, n, err, sizeof(err));
        free_list(list, n);
        respond_result(fd, ok, err);
    } else if (!strcmp(rest, "extract")) {
        char pw[256] = "";
        json_str(body, "password", pw, sizeof(pw));
        int ok = json_str(body, "path", path, sizeof(path)) && json_str(body, "to", to, sizeof(to)) &&
                 extract_start(path, to, pw, json_bool(body, "subfolder", 1), json_bool(body, "delete", 0), err, sizeof(err));
        memset(pw, 0, sizeof(pw));
        respond_result(fd, ok, err[0] ? err : "path and to are required");
    } else if (!strcmp(rest, "job/cancel")) {
        fs_job_cancel();
        respond_result(fd, 1, NULL);
    } else {
        respond(fd, 404, "text/plain", NULL, "not found", 9);
    }
    jb_free(&b);
}

/* The picture of a package or a game folder. The page names it with the file's size, so the browser keeps it a day. */
static void send_icon(int fd, const char *query)
{
    char path[FS_PATH_MAX], tid[32];
    size_t len = 0;
    unsigned char *png = NULL;
    if (query_get(query, "title_id", tid, sizeof(tid)) && tid[0]) png = pkg_title_icon(tid, &len);
    else if (query_get(query, "path", path, sizeof(path))) png = pkg_icon(path, &len);
    if (png) respond_cacheable(fd, "image/png", "Cache-Control: max-age=86400\r\n", png, len);
    else respond(fd, 404, "text/plain", NULL, "no picture", 10);
    free(png);
}

static void api_pkg(int fd, const char *method, const char *rest, const char *body)
{
    char err[192] = "", path[FS_PATH_MAX];
    if (!rest[0] && !strcmp(method, "GET")) {
        jb_t b;
        jb_init(&b);
        pkg_json(&b);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strcmp(method, "DELETE")) {
        respond_result(fd, pkg_remove(atoi(rest)), "the PS5 is installing it");
    } else if (strcmp(method, "POST") != 0) {
        respond(fd, 400, "text/plain", NULL, "use POST", 8);
    } else if (!strcmp(rest, "install")) {
        int skipped = 0;
        int ok = json_str(body, "path", path, sizeof(path)) &&
                 pkg_install_ex(path, json_bool(body, "delete_after", 0), json_bool(body, "skip_installed", 0), &skipped, err, sizeof(err));
        if (ok && skipped) {
            jb_t b;
            jb_init(&b);
            jb_printf(&b, "{\"ok\":true,\"skipped\":true}");
            respond_json(fd, 200, &b);
            jb_free(&b);
        } else {
            respond_result(fd, ok, err[0] ? err : "path is required");
        }
    } else if (!strcmp(rest, "check")) {
        jb_t b;
        jb_init(&b);
        if (json_str(body, "path", path, sizeof(path)) && pkg_check(path, &b, err, sizeof(err))) respond_json(fd, 200, &b);
        else respond_result(fd, 0, err[0] ? err : "path is required");
        jb_free(&b);
    } else if (!strcmp(rest, "scan")) {
        pkg_scan();
        respond_result(fd, 1, NULL);
    } else {
        respond(fd, 404, "text/plain", NULL, "not found", 9);
    }
}

static void api_catch(int fd, const char *rest, const char *body)
{
    char err[192] = "";
    if (!rest[0]) {
        respond_result(fd, catch_start((int)json_num(body, "download", 0), g_web.port, err, sizeof(err)), err);
    } else if (!strcmp(rest, "/pick")) {
        respond_result(fd, catch_pick((int)json_num(body, "file", -1), err, sizeof(err)), err);
    } else if (!strcmp(rest, "/cancel")) {
        catch_cancel();
        respond_result(fd, 1, NULL);
    } else {
        respond(fd, 404, "text/plain", NULL, "not found", 9);
    }
}

static int b64_val(unsigned char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int b64_decode_json_str(const char *json, const char *key, unsigned char **out, size_t *out_len)
{
    const char *p = json_get(json, key);
    *out = NULL;
    *out_len = 0;
    if (!p || *p != '"') return 0;
    p++;
    const char *end = strchr(p, '"');
    if (!end || end <= p) return 0;
    size_t slen = (size_t)(end - p);
    if (slen > BODY_MAX) return 0;
    unsigned char *buf = malloc((slen / 4 + 1) * 3 + 4);
    if (!buf) return 0;
    unsigned acc = 0, bits = 0;
    size_t o = 0;
    for (; p < end && *p != '='; p++) {
        int v = b64_val((unsigned char)*p);
        if (v < 0) continue;
        acc = (acc << 6) | (unsigned)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            buf[o++] = (unsigned char)((acc >> bits) & 0xFF);
        }
    }
    if (o == 0) {
        free(buf);
        return 0;
    }
    *out = buf;
    *out_len = o;
    return 1;
}

static void api_torbox(int fd, const char *method, const char *rest, const char *body)
{
    static char magnet[4096];
    char err[192] = "", dir[FS_PATH_MAX], key[256] = "";
    if (!rest[0] && !strcmp(method, "POST")) {
        char pw[256] = "";
        int ok = (json_str(body, "link", magnet, sizeof(magnet)) || json_str(body, "magnet", magnet, sizeof(magnet))) &&
                 json_str(body, "dir", dir, sizeof(dir));
        json_str(body, "password", pw, sizeof(pw));
        if (ok) after_password(pw);
        if (ok) stream_remember_last_link(magnet, pw);
        int sm = json_get(body, "stream") != NULL ? (json_bool(body, "stream", 1) ? 1 : 0) : -1;
        respond_result(fd, ok && tb_add_mode(magnet, dir, (int)json_num(body, "connections", 0), pw, sm, err, sizeof(err)), err[0] ? err : "link and dir are required");
        memset(magnet, 0, sizeof(magnet));
        memset(pw, 0, sizeof(pw));
    } else if (!strcmp(rest, "/torrent") && !strcmp(method, "POST")) {
        char name[256] = "upload.torrent";
        unsigned char *raw = NULL;
        size_t raw_len = 0;
        int ok = json_str(body, "dir", dir, sizeof(dir)) && b64_decode_json_str(body, "data", &raw, &raw_len);
        json_str(body, "name", name, sizeof(name));
        int sm = json_get(body, "stream") != NULL ? (json_bool(body, "stream", 1) ? 1 : 0) : -1;
        int id = ok ? tb_add_torrent_file(name, raw, raw_len, dir, (int)json_num(body, "connections", 0), sm, err, sizeof(err)) : 0;
        free(raw);
        respond_result(fd, id > 0, err[0] ? err : "name, data and dir are required");
    } else if (!strcmp(rest, "/key") && !strcmp(method, "POST")) {
        int ok = json_str(body, "key", key, sizeof(key));
        if (ok && !key[0]) {
            settings_set_torbox_key("");
        } else if (ok && (ok = tb_check_key(key, err, sizeof(err))) != 0) {
            settings_set_torbox_key(key);
            settings_set_torbox_default(1);
            tb_auth_cancel();
        }
        respond_result(fd, ok, err[0] ? err : "key is required");
        memset(key, 0, sizeof(key));
    } else if (!strcmp(rest, "/auth/start") && !strcmp(method, "POST")) {
        respond_result(fd, tb_auth_start(err, sizeof(err)), err);
    } else if (!strcmp(rest, "/auth/cancel") && !strcmp(method, "POST")) {
        tb_auth_cancel();
        respond_result(fd, 1, NULL);
    } else if (!strcmp(rest, "/default") && !strcmp(method, "POST")) {
        int ok = json_get(body, "on") != NULL;
        if (ok) settings_set_torbox_default(json_bool(body, "on", 0));
        respond_result(fd, ok, "on is required");
    } else if (!strcmp(rest, "/speedtest") && !strcmp(method, "POST")) {
        respond_result(fd, tb_speedtest_start(err, sizeof(err)), err);
    } else if (!strcmp(rest, "/speedtest") && !strcmp(method, "GET")) {
        jb_t b;
        jb_init(&b);
        tb_speedtest_json(&b);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strcmp(rest, "/cdn") && !strcmp(method, "POST")) {
        char reg[24] = "";
        int ok = json_str(body, "region", reg, sizeof(reg)) && tb_set_cdn(reg, err, sizeof(err));
        respond_result(fd, ok, err[0] ? err : "region is required");
    } else if (!strcmp(rest, "/held") && !strcmp(method, "POST")) {
        jb_t b;
        jb_init(&b);
        if (tb_held_json(body, &b, err, sizeof(err))) respond_json(fd, 200, &b);
        else respond_result(fd, 0, err);
        jb_free(&b);
    } else if (!strcmp(rest, "/library") && !strcmp(method, "GET")) {
        jb_t b;
        jb_init(&b);
        if (tb_library_json(&b, err, sizeof(err))) respond_json(fd, 200, &b);
        else respond_result(fd, 0, err);
        jb_free(&b);
    } else if (!strcmp(rest, "/library/download") && !strcmp(method, "POST")) {
        char kind[16] = "";
        static int ids[TB_MAX_FILES];
        int n = 0;
        const char *item, *p = json_get(body, "files");
        if (p && *p != '[') p = NULL;
        while (p && n < TB_MAX_FILES && (p = json_next(p, &item)) != NULL) ids[n++] = atoi(item);
        int ok = json_str(body, "kind", kind, sizeof(kind)) && json_str(body, "dir", dir, sizeof(dir));
        int sm = json_get(body, "stream") != NULL ? (json_bool(body, "stream", 1) ? 1 : 0) : -1;
        int added = ok ? tb_library_download(kind, (int)json_num(body, "id", 0), n > 0 ? ids : NULL, n, dir,
                                             (int)json_num(body, "connections", 0), sm, err, sizeof(err)) : 0;
        if (added > 0) {
            jb_t b;
            jb_init(&b);
            jb_printf(&b, "{\"ok\":true,\"added\":%d}", added);
            respond_json(fd, 200, &b);
            jb_free(&b);
        } else {
            respond_result(fd, 0, err[0] ? err : "kind, id and dir are required");
        }
    } else if (!strcmp(rest, "/library/delete") && !strcmp(method, "POST")) {
        char kind[16] = "";
        int ok = json_str(body, "kind", kind, sizeof(kind)) &&
                 tb_library_delete(kind, (int)json_num(body, "id", 0), err, sizeof(err));
        respond_result(fd, ok, err[0] ? err : "kind and id are required");
    } else if (!strcmp(rest, "/pick") && !strcmp(method, "POST")) {
        static int ids[TB_MAX_FILES];
        int n = 0;
        const char *item;
        const char *p = json_get(body, "files");
        if (p && *p != '[') p = NULL;
        while (p && n < TB_MAX_FILES && (p = json_next(p, &item)) != NULL) ids[n++] = atoi(item);
        respond_result(fd, tb_pick((int)json_num(body, "id", 0), ids, n, err, sizeof(err)), err);
    } else if (rest[0] == '/' && !strcmp(method, "POST")) {
        char *end = NULL, pw[256] = "";
        int id = (int)strtol(rest + 1, &end, 10);
        if (id > 0 && end && !strcmp(end, "/password")) {
            int ok = json_str(body, "password", pw, sizeof(pw)) && tb_retry_password(id, pw, err, sizeof(err));
            memset(pw, 0, sizeof(pw));
            respond_result(fd, ok, err[0] ? err : "password is required");
        } else if (id > 0 && end && !strcmp(end, "/direct")) {
            respond_result(fd, tb_fallback_direct(id, err, sizeof(err)), err);
        } else if (id > 0 && end && !strcmp(end, "/switch")) {
            respond_result(fd, tb_switch_realdebrid(id, err, sizeof(err)), err);
        } else {
            respond(fd, 404, "text/plain", NULL, "not found", 9);
        }
    } else if (rest[0] == '/' && !strcmp(method, "DELETE")) {
        respond_result(fd, tb_remove(atoi(rest + 1)), "no such link");
    } else {
        respond(fd, 404, "text/plain", NULL, "not found", 9);
    }
}

/* A game with every place that has it: POST starts one, POST /<id>/retry, DELETE /<id> */
static void api_get(int fd, const char *method, const char *rest, const char *body)
{
    char err[192] = "", *end = NULL;
    int id = rest[0] == '/' ? (int)strtol(rest + 1, &end, 10) : 0;
    if (!rest[0] && !strcmp(method, "POST")) respond_result(fd, body && grab_start(body, err, sizeof(err)) > 0, err[0] ? err : "routes are required");
    else if (id > 0 && !strcmp(end, "/retry") && !strcmp(method, "POST")) respond_result(fd, grab_retry(id), "no such game");
    else if (id > 0 && !*end && !strcmp(method, "DELETE")) respond_result(fd, grab_remove(id), "no such game");
    else respond(fd, 404, "text/plain", NULL, "not found", 9);
}

static void api_realdebrid(int fd, const char *method, const char *rest, const char *body)
{
    static char link[4096];
    char err[192] = "", dir[FS_PATH_MAX], key[SETTINGS_RD_TOKEN_MAX] = "";
    if (!rest[0] && !strcmp(method, "POST")) {
        char pw[256] = "";
        int ok = (json_str(body, "link", link, sizeof(link)) || json_str(body, "magnet", link, sizeof(link))) &&
                 json_str(body, "dir", dir, sizeof(dir));
        json_str(body, "password", pw, sizeof(pw));
        if (ok) after_password(pw);
        if (ok) stream_remember_last_link(link, pw);
        int sm = json_get(body, "stream") != NULL ? (json_bool(body, "stream", 1) ? 1 : 0) : -1;
        respond_result(fd, ok && rd_add_mode(link, dir, (int)json_num(body, "connections", 0), pw, sm, err, sizeof(err)),
                       err[0] ? err : "link and dir are required");
        memset(link, 0, sizeof(link));
        memset(pw, 0, sizeof(pw));
    } else if (!strcmp(rest, "/torrent") && !strcmp(method, "POST")) {
        char name[256] = "upload.torrent";
        unsigned char *raw = NULL;
        size_t raw_len = 0;
        int ok = json_str(body, "dir", dir, sizeof(dir)) && b64_decode_json_str(body, "data", &raw, &raw_len);
        json_str(body, "name", name, sizeof(name));
        int sm = json_get(body, "stream") != NULL ? (json_bool(body, "stream", 1) ? 1 : 0) : -1;
        int id = ok ? rd_add_torrent_file(name, raw, raw_len, dir, (int)json_num(body, "connections", 0), sm, err, sizeof(err)) : 0;
        free(raw);
        respond_result(fd, id > 0, err[0] ? err : "name, data and dir are required");
    } else if (!strcmp(rest, "/key") && !strcmp(method, "POST")) {
        int ok = json_str(body, "key", key, sizeof(key));
        if (ok && !key[0]) {
            settings_set_rd_token("");
        } else if (ok && (ok = rd_check_key(key, err, sizeof(err))) != 0) {
            settings_set_rd_token(key);
            settings_set_rd_default(1);
            rd_check_key(key, err, sizeof(err));
            rd_auth_cancel();
        }
        respond_result(fd, ok, err[0] ? err : "key is required");
        memset(key, 0, sizeof(key));
    } else if (!strcmp(rest, "/auth/start") && !strcmp(method, "POST")) {
        respond_result(fd, rd_auth_start(err, sizeof(err)), err);
    } else if (!strcmp(rest, "/auth/cancel") && !strcmp(method, "POST")) {
        rd_auth_cancel();
        respond_result(fd, 1, NULL);
    } else if (!strcmp(rest, "/default") && !strcmp(method, "POST")) {
        int ok = json_get(body, "on") != NULL;
        if (ok) settings_set_rd_default(json_bool(body, "on", 0));
        respond_result(fd, ok, "on is required");
    } else if (!strcmp(rest, "/library") && !strcmp(method, "GET")) {
        jb_t b;
        jb_init(&b);
        if (rd_library_json(&b, err, sizeof(err))) respond_json(fd, 200, &b);
        else respond_result(fd, 0, err);
        jb_free(&b);
    } else if (!strcmp(rest, "/library/download") && !strcmp(method, "POST")) {
        char kind[16] = "", item_id[64] = "";
        int ok = json_str(body, "kind", kind, sizeof(kind)) && json_str(body, "id", item_id, sizeof(item_id)) &&
                 json_str(body, "dir", dir, sizeof(dir));
        int sm = json_get(body, "stream") != NULL ? (json_bool(body, "stream", 1) ? 1 : 0) : -1;
        int added = ok ? rd_library_download(kind, item_id, dir, (int)json_num(body, "connections", 0), sm, err, sizeof(err)) : 0;
        if (added > 0) {
            jb_t b;
            jb_init(&b);
            jb_printf(&b, "{\"ok\":true,\"added\":%d}", added);
            respond_json(fd, 200, &b);
            jb_free(&b);
        } else {
            respond_result(fd, 0, err[0] ? err : "kind, id and dir are required");
        }
    } else if (!strcmp(rest, "/library/delete") && !strcmp(method, "POST")) {
        char kind[16] = "", item_id[64] = "";
        int ok = json_str(body, "kind", kind, sizeof(kind)) && json_str(body, "id", item_id, sizeof(item_id)) &&
                 rd_library_delete(kind, item_id, err, sizeof(err));
        respond_result(fd, ok, err[0] ? err : "kind and id are required");
    } else if (!strcmp(rest, "/pick") && !strcmp(method, "POST")) {
        static int ids[RD_MAX_FILES];
        int n = 0;
        const char *item;
        const char *p = json_get(body, "files");
        if (p && *p != '[') p = NULL;
        while (p && n < RD_MAX_FILES && (p = json_next(p, &item)) != NULL) ids[n++] = atoi(item);
        respond_result(fd, rd_pick((int)json_num(body, "id", 0), ids, n, err, sizeof(err)), err);
    } else if (rest[0] == '/' && !strcmp(method, "POST")) {
        char *end = NULL, pw[256] = "";
        int id = (int)strtol(rest + 1, &end, 10);
        if (id > 0 && end && !strcmp(end, "/password")) {
            int ok = json_str(body, "password", pw, sizeof(pw)) && rd_retry_password(id, pw, err, sizeof(err));
            memset(pw, 0, sizeof(pw));
            respond_result(fd, ok, err[0] ? err : "password is required");
        } else if (id > 0 && end && !strcmp(end, "/direct")) {
            respond_result(fd, rd_fallback_direct(id, err, sizeof(err)), err);
        } else if (id > 0 && end && !strcmp(end, "/switch")) {
            respond_result(fd, rd_switch_torbox(id, err, sizeof(err)), err);
        } else {
            respond(fd, 404, "text/plain", NULL, "not found", 9);
        }
    } else if (rest[0] == '/' && !strcmp(method, "DELETE")) {
        respond_result(fd, rd_remove(atoi(rest + 1)), "no such link");
    } else {
        respond(fd, 404, "text/plain", NULL, "not found", 9);
    }
}

static void api_alldebrid(int fd, const char *method, const char *rest, const char *body)
{
    static char link[4096];
    char err[192] = "", dir[FS_PATH_MAX], key[SETTINGS_KEY_MAX] = "";
    if (!rest[0] && !strcmp(method, "POST")) {
        char pw[256] = "";
        int ok = (json_str(body, "link", link, sizeof(link)) || json_str(body, "magnet", link, sizeof(link))) &&
                 json_str(body, "dir", dir, sizeof(dir));
        json_str(body, "password", pw, sizeof(pw));
        if (ok) after_password(pw);
        if (ok) stream_remember_last_link(link, pw);
        int sm = json_get(body, "stream") != NULL ? (json_bool(body, "stream", 1) ? 1 : 0) : -1;
        respond_result(fd, ok && ad_add_mode(link, dir, (int)json_num(body, "connections", 0), pw, sm, err, sizeof(err)),
                       err[0] ? err : "link and dir are required");
        memset(link, 0, sizeof(link));
        memset(pw, 0, sizeof(pw));
    } else if (!strcmp(rest, "/torrent") && !strcmp(method, "POST")) {
        char name[256] = "upload.torrent";
        unsigned char *raw = NULL;
        size_t raw_len = 0;
        int ok = json_str(body, "dir", dir, sizeof(dir)) && b64_decode_json_str(body, "data", &raw, &raw_len);
        json_str(body, "name", name, sizeof(name));
        int sm = json_get(body, "stream") != NULL ? (json_bool(body, "stream", 1) ? 1 : 0) : -1;
        int id = ok ? ad_add_torrent_file(name, raw, raw_len, dir, (int)json_num(body, "connections", 0), sm, err, sizeof(err)) : 0;
        free(raw);
        respond_result(fd, id > 0, err[0] ? err : "name, data and dir are required");
    } else if (!strcmp(rest, "/key") && !strcmp(method, "POST")) {
        int ok = json_str(body, "key", key, sizeof(key));
        if (ok && !key[0]) {
            settings_set_ad_key("");
        } else if (ok && (ok = ad_check_key(key, err, sizeof(err))) != 0) {
            settings_set_ad_key(key);
            settings_set_ad_default(1);
            ad_check_key(key, err, sizeof(err));
            ad_auth_cancel();
        }
        respond_result(fd, ok, err[0] ? err : "key is required");
        memset(key, 0, sizeof(key));
    } else if (!strcmp(rest, "/auth/start") && !strcmp(method, "POST")) {
        respond_result(fd, ad_auth_start(err, sizeof(err)), err);
    } else if (!strcmp(rest, "/auth/cancel") && !strcmp(method, "POST")) {
        ad_auth_cancel();
        respond_result(fd, 1, NULL);
    } else if (!strcmp(rest, "/default") && !strcmp(method, "POST")) {
        int ok = json_get(body, "on") != NULL;
        if (ok) settings_set_ad_default(json_bool(body, "on", 0));
        respond_result(fd, ok, "on is required");
    } else if (!strcmp(rest, "/library") && !strcmp(method, "GET")) {
        jb_t b;
        jb_init(&b);
        if (ad_library_json(&b, err, sizeof(err))) respond_json(fd, 200, &b);
        else respond_result(fd, 0, err);
        jb_free(&b);
    } else if (!strcmp(rest, "/library/download") && !strcmp(method, "POST")) {
        char kind[16] = "", item_id[1024] = "";
        int ok = json_str(body, "kind", kind, sizeof(kind)) && json_str(body, "id", item_id, sizeof(item_id)) &&
                 json_str(body, "dir", dir, sizeof(dir));
        int sm = json_get(body, "stream") != NULL ? (json_bool(body, "stream", 1) ? 1 : 0) : -1;
        int added = ok ? ad_library_download(kind, item_id, dir, (int)json_num(body, "connections", 0), sm, err, sizeof(err)) : 0;
        if (added > 0) {
            jb_t b;
            jb_init(&b);
            jb_printf(&b, "{\"ok\":true,\"added\":%d}", added);
            respond_json(fd, 200, &b);
            jb_free(&b);
        } else {
            respond_result(fd, 0, err[0] ? err : "kind, id and dir are required");
        }
    } else if (!strcmp(rest, "/library/delete") && !strcmp(method, "POST")) {
        char kind[16] = "", item_id[1024] = "";
        int ok = json_str(body, "kind", kind, sizeof(kind)) && json_str(body, "id", item_id, sizeof(item_id)) &&
                 ad_library_delete(kind, item_id, err, sizeof(err));
        respond_result(fd, ok, err[0] ? err : "kind and id are required");
    } else if (!strcmp(rest, "/pick") && !strcmp(method, "POST")) {
        static int ids[AD_MAX_FILES];
        int n = 0;
        const char *item;
        const char *p = json_get(body, "files");
        if (p && *p != '[') p = NULL;
        while (p && n < AD_MAX_FILES && (p = json_next(p, &item)) != NULL) ids[n++] = atoi(item);
        respond_result(fd, ad_pick((int)json_num(body, "id", 0), ids, n, err, sizeof(err)), err);
    } else if (rest[0] == '/' && !strcmp(method, "POST")) {
        char *end = NULL, pw[256] = "";
        int id = (int)strtol(rest + 1, &end, 10);
        if (id > 0 && end && !strcmp(end, "/password")) {
            int ok = json_str(body, "password", pw, sizeof(pw)) && ad_retry_password(id, pw, err, sizeof(err));
            memset(pw, 0, sizeof(pw));
            respond_result(fd, ok, err[0] ? err : "password is required");
        } else if (id > 0 && end && !strcmp(end, "/direct")) {
            respond_result(fd, ad_fallback_direct(id, err, sizeof(err)), err);
        } else {
            respond(fd, 404, "text/plain", NULL, "not found", 9);
        }
    } else if (rest[0] == '/' && !strcmp(method, "DELETE")) {
        respond_result(fd, ad_remove(atoi(rest + 1)), "no such link");
    } else {
        respond(fd, 404, "text/plain", NULL, "not found", 9);
    }
}

static int torrent_files(const char *body, int *ids)
{
    const char *item, *p = json_get(body, "files");
    int n = 0;
    if (!p || *p != '[') return -1;
    while (n < TOR_FILES_MAX && (p = json_next(p, &item)) != NULL) ids[n++] = atoi(item);
    return n;
}

static void api_torrents(int fd, const char *method, const char *rest, const char *query, const char *body, size_t len)
{
    static char link[8192];
    static int ids[TOR_FILES_MAX];
    char err[192] = "", dir[FS_PATH_MAX] = "", path[FS_PATH_MAX], what[16] = "", yes[8] = "";
    int id = atoi(rest), post = !strcmp(method, "POST"), added = -1, n;
    sscanf(rest, "%*d/%15s", what);
    if (post && !rest[0]) {
        if (json_str(body, "link", link, sizeof(link)) && json_str(body, "dir", dir, sizeof(dir))) added = tor_add_link(link, dir, err, sizeof(err));
        else added = 0;
        memset(link, 0, sizeof(link));
    } else if (post && !strcmp(rest, "file")) {
        query_get(query, "dir", dir, sizeof(dir));
        added = tor_add_data(body, len, dir, err, sizeof(err));
    } else if (post && !strcmp(rest, "open")) {
        added = json_str(body, "path", path, sizeof(path)) && json_str(body, "dir", dir, sizeof(dir)) ? tor_add_path(path, dir, err, sizeof(err)) : 0;
    } else if (post && !strcmp(rest, "settings")) {
        respond_result(fd, tor_settings(body), "not saved");
        return;
    }
    if (added >= 0) {
        jb_t b;
        jb_init(&b);
        jb_printf(&b, "{\"ok\":true,\"id\":%d}", added);
        if (added) respond_json(fd, 200, &b);
        else respond_result(fd, 0, err[0] ? err : "link and dir are required");
        jb_free(&b);
    } else if (id > 0 && !what[0] && !strcmp(method, "GET")) {
        jb_t b;
        jb_init(&b);
        if (tor_detail_json(id, &b)) respond_json(fd, 200, &b);
        else respond(fd, 404, "text/plain", NULL, "not found", 9);
        jb_free(&b);
    } else if (id > 0 && !what[0] && !strcmp(method, "DELETE")) {
        query_get(query, "files", yes, sizeof(yes));
        respond_result(fd, tor_remove(id, !strcmp(yes, "1")), "no such torrent");
    } else if (id > 0 && post && (!strcmp(what, "start") || !strcmp(what, "files"))) {
        json_str(body, "dir", dir, sizeof(dir));
        n = torrent_files(body, ids);
        int ok = n >= 0 && (what[0] == 's' ? tor_start(id, ids, n, dir, err, sizeof(err)) : tor_set_files(id, ids, n, err, sizeof(err)));
        respond_result(fd, ok, err[0] ? err : "files is required");
    } else if (id > 0 && post && !strcmp(what, "pause")) {
        respond_result(fd, tor_pause(id), NULL);
    } else if (id > 0 && post && !strcmp(what, "resume")) {
        respond_result(fd, tor_resume(id), NULL);
    } else if (id > 0 && post && !strcmp(what, "check")) {
        respond_result(fd, tor_check(id), NULL);
    } else if (id > 0 && post && !strcmp(what, "seed")) {
        respond_result(fd, tor_seed(id, json_bool(body, "on", 1), (int)json_num(body, "goal", TOR_GOAL_DEFAULT - 1)), NULL);
    } else {
        respond(fd, 404, "text/plain", NULL, "not found", 9);
    }
}

/* Reads the request: head, then a body of Content-Length bytes, *body_len of them. Returns the head length or 0. */
static size_t read_request(int fd, char *head, char **body, size_t *body_len)
{
    size_t n = 0;
    char *end = NULL;
    struct pollfd p = { fd, POLLIN, 0 };
    *body = NULL;
    while (n < HEAD_MAX - 1 && poll(&p, 1, 3000) > 0) {
        ssize_t r = read(fd, head + n, HEAD_MAX - 1 - n);
        if (r <= 0) break;
        n += (size_t)r;
        head[n] = 0;
        /* Reject TLS ClientHello immediately when a browser upgrades the URL to https:// */
        if ((unsigned char)head[0] == 0x16) return 0;
        if ((end = strstr(head, "\r\n\r\n")) != NULL) break;
    }
    if (!end) return 0;
    size_t head_len = (size_t)(end - head) + 4, have = n - head_len, len = 0;
    for (char *h = head; h < end; h = strstr(h, "\r\n") + 2)
        if (!strncasecmp(h, "Content-Length:", 15)) {
            len = (size_t)strtoul(h + 15, NULL, 10);
            break;
        }
    size_t most = !strncmp(head, "POST /api/torrents/file", 23) ? TOR_FILE_MAX + 1 : BODY_MAX;
    if (len > most) len = most;
    *body = malloc(len + 1);
    if (!*body) return 0;
    if (have > len) have = len;
    memcpy(*body, head + head_len, have);
    while (have < len && poll(&p, 1, 3000) > 0) {
        ssize_t r = read(fd, *body + have, len - have);
        if (r <= 0) break;
        have += (size_t)r;
    }
    (*body)[have] = 0;
    *body_len = have;
    head[head_len] = 0;
    return head_len;
}

/* The API can delete files, so only our own page may call it. A request another site's page makes
 * carries that site's Origin. The host must be an address or localhost, so that a name pointed at
 * the console (DNS rebinding) is not taken for our page. */
static int from_our_page(const char *head)
{
    char host[128], origin[160], ours[160];
    size_t len = strlen(head);
    if (!http_header(head, len, "Host", host, sizeof(host)) || !host[0]) return 0;
    if (host[strspn(host, "0123456789.:")] != 0 && strcmp(host, "localhost") != 0 &&
        strncmp(host, "localhost:", 10) != 0)
        return 0;
    if (!http_header(head, len, "Origin", origin, sizeof(origin))) return 1;
    snprintf(ours, sizeof(ours), "http://%s", host);
    return strcasecmp(origin, ours) == 0;
}

static void handle(int fd)
{
    static char head[HEAD_MAX];
    char *body = NULL;
    size_t body_len = 0;
    if (!read_request(fd, head, &body, &body_len)) {
        free(body);
        return;
    }
    char method[8], target[2048];
    if (sscanf(head, "%7s %2047s", method, target) != 2) {
        respond(fd, 400, "text/plain", NULL, "bad request", 11);
        free(body);
        return;
    }
    static char none[1];
    char *query = strchr(target, '?');
    if (query) *query++ = 0;
    else query = none;
    if (strcmp(method, "GET") != 0) log_line("web: %s %s", method, target);

    if (!strncmp(target, "/api/", 5) && !from_our_page(head)) {
        log_line("web: %s %s refused: not from our page", method, target);
        respond(fd, 403, "text/plain", NULL, "only the page itself may use the API", 36);
    } else if (!strcmp(target, "/") || !strcmp(target, "/index.html")) {
        respond(fd, 200, "text/html; charset=utf-8", NULL, HTML_INDEX, HTML_INDEX_LEN);
    } else if (!strcmp(target, "/start")) {
        respond_cacheable(fd, "text/html; charset=utf-8", NULL, HTML_START, HTML_START_LEN);
    } else if (!strncmp(target, "/art/", 5)) {
        send_art(fd, target + 5);
    } else if (!strcmp(target, "/relay.appcache")) {
        send_manifest(fd);
    } else if (!strcmp(target, "/ping")) {
        respond(fd, 200, "text/plain", "Access-Control-Allow-Origin: *\r\n", "relayps5-ok", 11);
    } else if (!strcmp(target, "/ping.gif")) {
        /* The start page also asks with an image: the console's browser lets some kinds through that it blocks for XHR */
        static const unsigned char gif[] = {
            0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x01, 0x00, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00,
            0xff, 0xff, 0xff, 0x21, 0xf9, 0x04, 0x01, 0x00, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00,
            0x01, 0x00, 0x01, 0x00, 0x00, 0x02, 0x02, 0x44, 0x01, 0x00, 0x3b };
        respond(fd, 200, "image/gif", NULL, gif, sizeof(gif));
    } else if (!strcmp(target, "/api/state")) {
        send_state(fd, head);
    } else if (!strcmp(target, "/api/log")) {
        send_log(fd, query);
    } else if (!strncmp(target, "/api/downloads", 14) && (target[14] == 0 || target[14] == '/')) {
        api_downloads(fd, method, target[14] ? target + 15 : "", body);
    } else if (!strcmp(target, "/api/history")) {
        jb_t b;
        jb_init(&b);
        history_json(&b);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strncmp(target, "/api/history/", 13) && !strcmp(method, "DELETE")) {
        int id = atoi(target + 13);
        int ok = history_remove(id);
        if (ok) dl_forget_done(id);
        respond_result(fd, ok, "no such record");
    } else if (!strncmp(target, "/api/saved", 10) && (target[10] == 0 || target[10] == '/')) {
        api_saved(fd, method, target[10] ? target + 11 : "", body);
    } else if (!strcmp(target, "/api/unpack") && !strcmp(method, "POST")) {
        char path[FS_PATH_MAX] = "", pw[256] = "", err[192] = "";
        json_str(body, "password", pw, sizeof(pw));
        int ok = json_str(body, "path", path, sizeof(path)) && after_unpack(path, pw, err, sizeof(err));
        memset(pw, 0, sizeof(pw));
        respond_result(fd, ok, err[0] ? err : "path is required");
    } else if (!strcmp(target, "/api/unpack") && !strcmp(method, "DELETE")) {
        after_clear();
        respond_result(fd, 1, NULL);
    } else if (!strcmp(target, "/api/extractions")) {
        jb_t b;
        jb_init(&b);
        exhist_json(&b);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strncmp(target, "/api/extractions/", 17) && !strcmp(method, "DELETE")) {
        respond_result(fd, exhist_remove(atoi(target + 17)), "no such record");
    } else if (!strcmp(target, "/api/pkg/icon") && !strcmp(method, "GET")) {
        send_icon(fd, query);
    } else if (!strcmp(target, "/api/pkg/installed") && !strcmp(method, "GET")) {
        jb_t b;
        jb_init(&b);
        pkg_installed_json(&b);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strncmp(target, "/api/library/", 13) && !strcmp(method, "GET")) {
        jb_t b;
        jb_init(&b);
        jb_printf(&b, "{\"ok\":true,\"size\":%lld}", library_size(target + 13));
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strncmp(target, "/api/library/", 13) && !strcmp(method, "DELETE")) {
        char err[192] = "";
        respond_result(fd, library_remove(target + 13, err, sizeof(err)), err);
    } else if (!strcmp(target, "/api/library") && !strcmp(method, "DELETE")) {
        library_clear();
        respond_result(fd, 1, NULL);
    } else if (!strcmp(target, "/api/updates") && !strcmp(method, "GET")) {
        jb_t b;
        jb_init(&b);
        updates_json(&b);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strcmp(target, "/api/updates/check") && !strcmp(method, "POST")) {
        char err[192] = "";
        respond_result(fd, updates_check(err, sizeof(err)), err);
    } else if (!strncmp(target, "/api/updates/", 13) && !strcmp(method, "POST")) {
        char err[192] = "";
        respond_result(fd, updates_start(target + 13, err, sizeof(err)), err);
    } else if (!strcmp(target, "/api/pkg/games") && !strcmp(method, "GET")) {
        char dir[FS_PATH_MAX] = "";
        jb_t b;
        jb_init(&b);
        query_get(query, "dir", dir, sizeof(dir));
        pkg_games_json(dir, &b);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strncmp(target, "/api/pkg", 8) && (target[8] == 0 || target[8] == '/')) {
        api_pkg(fd, method, target[8] ? target + 9 : "", body);
    } else if (!strcmp(target, "/api/payloads") && !strcmp(method, "GET")) {
        /* {"known":...,"names":[...]}: the payloads running now, which say what kinds of game can start */
        jb_t b;
        jb_init(&b);
        platform_payloads(&b);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strcmp(target, "/api/catalog") && !strcmp(method, "GET")) {
        jb_t b;
        catalog_refresh(0);
        jb_init(&b);
        catalog_status(&b);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strcmp(target, "/api/catalog/refresh") && !strcmp(method, "POST")) {
        catalog_refresh(1);
        respond_result(fd, 1, NULL);
    } else if ((!strcmp(target, "/api/catalog/index") || !strcmp(target, "/api/catalog/item")) && !strcmp(method, "GET")) {
        char s[16] = "", at[24] = "";
        size_t len = 0;
        query_get(query, "s", s, sizeof(s));
        query_get(query, "at", at, sizeof(at));
        char *text = !strcmp(target, "/api/catalog/index") ? catalog_index(&len) : catalog_item(s[0] ? atoi(s) : -1, at[0] ? atoll(at) : -1, &len);
        if (text) respond(fd, 200, "application/json", NULL, text, len);
        else respond_result(fd, 0, "the catalog has changed. Open Browse again");
        free(text);
    } else if (!strcmp(target, "/api/homebrew") && !strcmp(method, "GET")) {
        jb_t b;
        homebrew_refresh(0);
        jb_init(&b);
        homebrew_status(&b);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strcmp(target, "/api/homebrew/index") && !strcmp(method, "GET")) {
        size_t len = 0;
        char *text = homebrew_index(&len);
        if (text) respond(fd, 200, "application/json", NULL, text, len);
        else respond_result(fd, 0, "The homebrew list is not here yet");
        free(text);
    } else if (!strcmp(target, "/api/homebrew/refresh") && !strcmp(method, "POST")) {
        homebrew_refresh(1);
        respond_result(fd, 1, NULL);
    } else if (!strcmp(target, "/api/homebrew/install") && !strcmp(method, "POST")) {
        char id[80] = "", dir[FS_PATH_MAX] = "", err[192] = "";
        json_str(body, "id", id, sizeof(id));
        if (!json_str(body, "dir", dir, sizeof(dir)) || !dir[0]) snprintf(dir, sizeof(dir), "/data/homebrew");
        respond_result(fd, homebrew_install(id, dir, err, sizeof(err)), err);
    } else if (!strncmp(target, "/api/catch", 10) && !strcmp(method, "POST")) {
        api_catch(fd, target + 10, body);
    } else if (!strcmp(target, "/api/debrid/hosters") && !strcmp(method, "GET")) {
        char ref_s[8] = "";
        query_get(query, "refresh", ref_s, sizeof(ref_s));
        int force = ref_s[0] == '1';
        jb_t b;
        jb_init(&b);
        jb_printf(&b, "{\"ok\":true,\"torbox\":");
        tb_hosters_json(&b, force);
        jb_printf(&b, ",\"realdebrid\":");
        rd_hosters_json(&b, force);
        jb_printf(&b, ",\"alldebrid\":");
        ad_hosters_json(&b, force);
        jb_printf(&b, "}");
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strncmp(target, "/api/torbox", 11) && (target[11] == 0 || target[11] == '/')) {
        api_torbox(fd, method, target + 11, body);
    } else if (!strncmp(target, "/api/get", 8) && (target[8] == 0 || target[8] == '/')) {
        api_get(fd, method, target + 8, body);
    } else if (!strncmp(target, "/api/torrents", 13) && (target[13] == 0 || target[13] == '/')) {
        api_torrents(fd, method, target[13] ? target + 14 : "", query, body, body_len);
    } else if (!strncmp(target, "/api/realdebrid", 15) && (target[15] == 0 || target[15] == '/')) {
        api_realdebrid(fd, method, target + 15, body);
    } else if (!strncmp(target, "/api/alldebrid", 14) && (target[14] == 0 || target[14] == '/')) {
        api_alldebrid(fd, method, target + 14, body);
    } else if (!strncmp(target, "/api/fs/", 8)) {
        api_fs(fd, method, target + 8, query, body);
    } else if (!strcmp(target, "/api/stream") && !strcmp(method, "POST")) {
        static char surl[HTTP_URL_MAX];
        char sdir[FS_PATH_MAX], sname[256] = "", serr[192] = "";
        int ok = json_str(body, "url", surl, sizeof(surl)) && json_str(body, "dir", sdir, sizeof(sdir));
        const http_opts_t *sopts = NULL;
        json_str(body, "name", sname, sizeof(sname));
        if (ok && !read_opts(body, &sopts, serr, sizeof(serr))) ok = 0;
        respond_result(fd, ok && stream_start_opts(surl, sdir, sname, 0, (int)json_num(body, "connections", 0), sopts, serr, sizeof(serr)),
                       serr[0] ? serr : "url and dir are required");
    } else if (!strcmp(target, "/api/stream/cancel") && !strcmp(method, "POST")) {
        char serr[192] = "";
        int ok = stream_cancel(serr, sizeof(serr));
        if (ok) {
            easysetup_cancel_if_owned(0, 1);
            char cerr[64] = "";
            stream_clear(cerr, sizeof(cerr));
        }
        respond_result(fd, ok, serr);
    } else if (!strcmp(target, "/api/stream/pause") && !strcmp(method, "POST")) {
        char serr[192] = "";
        respond_result(fd, stream_pause(serr, sizeof(serr)), serr);
    } else if (!strcmp(target, "/api/stream/resume") && !strcmp(method, "POST")) {
        char serr[192] = "";
        respond_result(fd, stream_resume(serr, sizeof(serr)), serr);
    } else if (!strcmp(target, "/api/stream/retry") && !strcmp(method, "POST")) {
        char serr[192] = "";
        /* If Easy Setup paused on this failed stream, route retry through Easy Setup so no duplicate download starts */
        if (!stream_is_active() && easysetup_retry(serr, sizeof(serr))) {
            respond_result(fd, 1, NULL);
        } else {
            serr[0] = 0;
            respond_result(fd, stream_retry(serr, sizeof(serr)), serr);
        }
    } else if (!strcmp(target, "/api/stream/fallback") && !strcmp(method, "POST")) {
        char serr[192] = "";
        respond_result(fd, stream_fallback_disk(serr, sizeof(serr)), serr);
    } else if (!strcmp(target, "/api/stream/conns") && !strcmp(method, "POST")) {
        int conns = (int)json_num(body, "connections", 0);
        respond_result(fd, stream_set_conns(conns), "no active stream");
    } else if (!strcmp(target, "/api/stream/switch-provider") && !strcmp(method, "POST")) {
        static char sraw[HTTP_URL_MAX];
        char sprov[24] = "", spw[256] = "", serr[192] = "";
        sraw[0] = 0;
        json_str(body, "provider", sprov, sizeof(sprov));
        json_str(body, "url", sraw, sizeof(sraw));
        json_str(body, "password", spw, sizeof(spw));
        int ok = stream_switch_provider(sprov, sraw[0] ? sraw : NULL, spw[0] ? spw : NULL, serr, sizeof(serr));
        memset(spw, 0, sizeof(spw));
        respond_result(fd, ok, serr);
    } else if ((!strcmp(target, "/api/stream/clear") && !strcmp(method, "POST")) ||
               (!strcmp(target, "/api/stream") && !strcmp(method, "DELETE"))) {
        char serr[192] = "";
        respond_result(fd, stream_clear(serr, sizeof(serr)), serr);
    } else if (!strcmp(target, "/api/precheck") && !strcmp(method, "POST")) {
        jb_t b;
        jb_init(&b);
        precheck_batch_json(body, &b);
        respond_json(fd, 200, &b);
        jb_free(&b);
    } else if (!strcmp(target, "/api/easysetup") && !strcmp(method, "POST")) {
        char eerr[192] = "";
        respond_result(fd, easysetup_start(body, eerr, sizeof(eerr)), eerr);
    } else if (!strcmp(target, "/api/easysetup/retry") && !strcmp(method, "POST")) {
        char eerr[192] = "";
        respond_result(fd, easysetup_retry(eerr, sizeof(eerr)), eerr);
    } else if (!strcmp(target, "/api/easysetup/resume") && !strcmp(method, "POST")) {
        char eerr[192] = "";
        respond_result(fd, easysetup_resume(eerr, sizeof(eerr)), eerr);
    } else if (!strcmp(target, "/api/easysetup/replace") && !strcmp(method, "POST")) {
        static char eurl[HTTP_URL_MAX];
        char epw[256] = "", eerr[192] = "";
        eurl[0] = 0;
        int eidx = (int)json_num(body, "index", -1);
        json_str(body, "url", eurl, sizeof(eurl));
        json_str(body, "password", epw, sizeof(epw));
        int ok = easysetup_replace(eidx, eurl, epw, eerr, sizeof(eerr));
        memset(epw, 0, sizeof(epw));
        respond_result(fd, ok, eerr);
    } else if (!strcmp(target, "/api/easysetup/skip") && !strcmp(method, "POST")) {
        char eerr[192] = "";
        respond_result(fd, easysetup_skip(eerr, sizeof(eerr)), eerr);
    } else if (!strcmp(target, "/api/easysetup/provider") && !strcmp(method, "POST")) {
        char eprov[24] = "", eerr[192] = "";
        json_str(body, "provider", eprov, sizeof(eprov));
        respond_result(fd, easysetup_switch_provider(eprov, eerr, sizeof(eerr)), eerr);
    } else if (!strcmp(target, "/api/easysetup") && !strcmp(method, "DELETE")) {
        char eerr[192] = "";
        respond_result(fd, easysetup_clear(eerr, sizeof(eerr)), eerr);
    } else if (!strcmp(target, "/api/settings") && !strcmp(method, "POST")) {
        int has_limit = json_get(body, "limit") != NULL;
        int has_del = json_get(body, "pkg_auto_delete") != NULL;
        int has_inst = json_get(body, "pkg_auto_install") != NULL;
        int has_aex = json_get(body, "arc_auto_extract") != NULL;
        int has_adel = json_get(body, "arc_auto_delete") != NULL;
        int has_strm = json_get(body, "pkg_stream_install") != NULL;
        int has_cd_deb = json_get(body, "cd_debrid") != NULL;
        int has_cd_mode = json_get(body, "cd_mode") != NULL;
        int has_cd_tor = json_get(body, "cd_torrent") != NULL;
        int has_cd_act = json_get(body, "cd_action") != NULL;
        int has_hdays = json_get(body, "history_days") != NULL;
        if (has_limit) settings_set_limit(json_num(body, "limit", 0));
        if (has_del) settings_set_pkg_auto_delete(json_bool(body, "pkg_auto_delete", 0));
        if (has_inst) settings_set_pkg_auto_install(json_bool(body, "pkg_auto_install", 0));
        if (has_aex) settings_set_arc_auto_extract(json_bool(body, "arc_auto_extract", 0));
        if (has_adel) settings_set_arc_auto_delete(json_bool(body, "arc_auto_delete", 0));
        if (has_strm) settings_set_pkg_stream_install(json_bool(body, "pkg_stream_install", 0));
        if (has_cd_deb) settings_set_cd_debrid((int)json_num(body, "cd_debrid", 3));
        if (has_cd_mode) settings_set_cd_mode((int)json_num(body, "cd_mode", 5));
        if (has_cd_tor) settings_set_cd_torrent((int)json_num(body, "cd_torrent", 3));
        if (has_cd_act) settings_set_cd_action((int)json_num(body, "cd_action", 3));
        if (has_hdays) {
            int hd = (int)json_num(body, "history_days", 3);
            settings_set_history_days(hd);
            if (hd > 0) {
                history_prune(hd);
                exhist_prune(hd);
                pkg_prune(hd);
            }
        }
        respond_result(fd, has_limit || has_del || has_inst || has_aex || has_adel || has_strm || has_cd_deb || has_cd_mode || has_cd_tor || has_cd_act || has_hdays, "setting is required");
    } else if (!strcmp(target, "/api/rest") && !strcmp(method, "POST")) {
        char err[64] = "";
        respond_result(fd, rest_ask(json_bool(body, "on", 0), err, sizeof(err)), err);
    } else if (!strcmp(target, "/api/support") && !strcmp(method, "POST")) {
        char action[16] = "";
        json_str(body, "action", action, sizeof(action));
        int ok = !strcmp(action, "closed") || !strcmp(action, "opened");
        if (ok) settings_support_answered(!strcmp(action, "opened"), (long long)time(NULL));
        respond_result(fd, ok, "action must be closed or opened");
    } else if (!strcmp(target, "/api/favorites") && !strcmp(method, "POST")) {
        char path[FS_PATH_MAX], err[192] = "";
        int ok = json_str(body, "path", path, sizeof(path)) && settings_favorite(path, json_bool(body, "on", 1), err, sizeof(err));
        respond_result(fd, ok, err[0] ? err : "path is required");
    } else if (!strcmp(target, "/api/exit") && !strcmp(method, "POST")) {
        g_web.exit_asked = 1;
        respond_result(fd, 1, NULL);
    } else {
        respond(fd, 404, "text/plain", NULL, "not found", 9);
    }
    free(body);
}

static int open_listener(int quiet)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons((uint16_t)g_web.port);
    sin.sin_addr.s_addr = htonl(INADDR_ANY);
    int bound = 0;
    for (int tries = 0; tries < 20 && !bound; tries++) {
        bound = bind(fd, (struct sockaddr *)&sin, sizeof(sin)) == 0;
        if (!bound) usleep(250000);  /* a copy being replaced still holds the port */
    }
    if (!bound || listen(fd, 32) != 0) {
        if (!quiet) log_line("web: cannot listen on port %d (%s)", g_web.port, strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

static void *server(void *arg)
{
    (void)arg;
    while (g_web.running) {
        struct pollfd p = { g_web.fd, POLLIN, 0 };
        int r = poll(&p, 1, 500);
        if (r == 0) continue;
        int c = r > 0 ? accept(g_web.fd, NULL, NULL) : -1;
        if (c < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            /* Rest mode closes the payload's sockets: OmniPad's dashboard stayed refused after the
             * console woke until the socket was opened again (PS5, 27 Oct) */
            log_line("web: listening socket lost (%s), reopening", strerror(errno));
            close(g_web.fd);
            g_web.fd = -1;
            while (g_web.running && g_web.fd < 0) {
                sleep_ms(1000);
                g_web.fd = open_listener(1);
            }
            if (g_web.fd >= 0) log_line("web: listening again on port %d", g_web.port);
            continue;
        }
        struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
        setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        handle(c);
        close(c);
    }
    return NULL;
}

int web_init(int port, const char *log_path)
{
    g_web.port = port;
    snprintf(g_web.log_path, sizeof(g_web.log_path), "%s", log_path);
    g_web.fd = open_listener(0);
    if (g_web.fd < 0) return 0;
    g_web.started = now_ms();
    g_web.running = 1;
    if (!thread_start(&g_web.thread, server, NULL, "web")) {
        g_web.running = 0;
        close(g_web.fd);
        return 0;
    }
    log_line("web: page on port %d", port);
    return 1;
}

int web_exit_requested(void)
{
    return g_web.exit_asked;
}

void web_cleanup(void)
{
    if (!g_web.running) return;
    g_web.running = 0;
    pthread_join(g_web.thread, NULL);
    if (g_web.fd >= 0) close(g_web.fd);
    g_web.fd = -1;
}
