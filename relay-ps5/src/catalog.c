#include "catalog.h"
#include "fs.h"
#include "http.h"
#include "log.h"
#include "util.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_SOURCES 12
#define CATALOG_MAX (48LL * 1024 * 1024)
#define ITEM_MAX    (512 * 1024)
#define FRESH_S     (6 * 3600)
#define RETRY_S     60
#define POSTERS     "https://pegasus-dl.dev/api/posters/"

#ifndef CATALOG_SITE
#define CATALOG_SITE "https://pegasus-dl.dev"
#endif

typedef struct { char slug[48], name[64]; } source_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    char dir[FS_PATH_MAX];
    int busy, stop, started, done, total;
    pthread_t th;
    long long updated, tried;
    char error[160];
} g_cat;

static int slug_ok(const char *s)
{
    size_t n = strlen(s);
    return n > 0 && n < 48 && strspn(s, "abcdefghijklmnopqrstuvwxyz0123456789-") == n;
}

static void path_of(char *out, size_t n, const char *name) { snprintf(out, n, "%s/%s", g_cat.dir, name); }

static char *read_file(const char *path, long long max, size_t *len)
{
    FILE *f = fopen(path, "rb");
    struct stat st;
    char *buf = NULL;
    if (f && fstat(fileno(f), &st) == 0 && st.st_size > 0 && st.st_size <= max && (buf = malloc((size_t)st.st_size + 1)) != NULL) {
        *len = fread(buf, 1, (size_t)st.st_size, f);
        buf[*len] = 0;
        if (*len != (size_t)st.st_size) {
            free(buf);
            buf = NULL;
        }
    }
    if (f) fclose(f);
    return buf;
}

static int write_file(const char *path, const void *data, size_t len)
{
    char tmp[FS_PATH_MAX + 80];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    int ok = f && fwrite(data, 1, len, f) == len;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return 0;
    }
    return 1;
}

static int stopping(void)
{
    pthread_mutex_lock(&g_lock);
    int s = g_cat.stop;
    pthread_mutex_unlock(&g_lock);
    return s;
}

/* The whole answer, to be freed, or NULL with err set. */
static char *fetch(const char *url, long long max, size_t *len, char *err, size_t errn)
{
    http_info_t info;
    memset(&info, 0, sizeof(info));
    http_conn_t *c = http_get(url, -1, -1, 0, NULL, NULL, &info, NULL, 0);
    if (!c) {
        snprintf(err, errn, "%s", info.error[0] ? info.error : "the catalog site did not answer");
        return NULL;
    }
    size_t cap = info.length > 0 && info.length <= max ? (size_t)info.length + 1 : 1024 * 1024, n = 0;
    char *buf = malloc(cap);
    int got = 0;
    while (buf && !stopping()) {
        if (n + 1 >= cap) {
            if (info.length > 0 && (long long)n == info.length) break;
            if ((long long)cap >= max) break;
            char *more = realloc(buf, cap * 2);
            if (!more) break;
            buf = more;
            cap *= 2;
        }
        got = http_read(c, buf + n, cap - 1 - n);
        if (got <= 0) break;
        n += (size_t)got;
    }
    http_close(c);
    if (!buf || got < 0 || info.status != 200 || (info.length >= 0 && (long long)n != info.length) || stopping()) {
        snprintf(err, errn, "a catalog arrived incomplete");
        free(buf);
        return NULL;
    }
    buf[n] = 0;
    *len = n;
    return buf;
}

/* Past the closing bracket of the object or array that opens at p, or NULL when it is cut off. */
static const char *after(const char *p)
{
    int depth = 0;
    for (; *p; p++) {
        if (*p == '"') {
            for (p++; *p && *p != '"'; p++)
                if (*p == '\\' && p[1]) p++;
            if (!*p) return NULL;
        } else if (*p == '{' || *p == '[') {
            depth++;
        } else if ((*p == '}' || *p == ']') && --depth == 0) {
            return p + 1;
        }
    }
    return NULL;
}

static double number(const char *obj, const char *key)
{
    const char *p = obj ? json_get(obj, key) : NULL;
    double v = p ? strtod(p, NULL) : 0;
    return v > 0 && v < 1e15 ? v : 0;
}

static const char *object(const char *obj, const char *key)
{
    const char *p = json_get(obj, key);
    return p && *p == '{' ? p : NULL;
}

static int is_id(const char *s)
{
    return (!strncmp(s, "PPSA", 4) || !strncmp(s, "CUSA", 4)) && strlen(s) == 9 && strspn(s + 4, "0123456789") == 5;
}

/* Adds the index lines of one catalog. Returns how many. */
static int index_source(int source, char *text, jb_t *b, int first)
{
    const char *p = strchr("[{", text[strspn(text, " \t\r\n\xef\xbb\xbf")]) ? text + strspn(text, " \t\r\n\xef\xbb\xbf") : NULL;
    static const char *const keys[] = { "packages", "downloads", "games" };
    int n = 0;
    if (!p) return 0;
    if (*p == '{') {
        const char *list = NULL;
        for (int i = 0; i < 3 && !list; i++) {
            list = json_get(p, keys[i]);
            if (list && *list != '[') list = NULL;
        }
        p = list;
    }
    if (!p || *p != '[') return 0;
    const char *item;
    while ((p = json_next(p, &item)) != NULL) {
        if (*item != '{') continue;
        const char *end = after(item);
        if (!end) break;
        /* Looked at on its own, so a missing key does not search the rest of the file. */
        char *cut = text + (end - text), kept = *cut;
        *cut = 0;
        char title[256] = "", id[16] = "", poster[320] = "", version[32] = "", release[16] = "", genre[40] = "", added[16] = "";
        const char *psn = object(item, "psn"), *rating = psn ? object(psn, "rating") : NULL, *genres = psn ? json_get(psn, "genres") : NULL, *g;
        json_str(item, "title", title, sizeof(title));
        const char *links = json_get(item, "downloadLinks"), *link;
        if (title[0] && links && *links == '[' && json_next(links, &link)) {
            json_str(item, "titleId", id, sizeof(id));
            json_str(item, "posterUrl", poster, sizeof(poster));
            json_str(item, "version", version, sizeof(version));
            json_str(item, "createdAt", added, sizeof(added));
            if (psn) json_str(psn, "releaseDate", release, sizeof(release));
            if (genres && *genres == '[' && json_next(genres, &g)) json_str_at(g, genre, sizeof(genre));
            const char *short_poster = !strncmp(poster, POSTERS, sizeof(POSTERS) - 1) ? poster + sizeof(POSTERS) - 1 : !strncmp(poster, "https://", 8) ? poster : "";
            release[10] = added[10] = 0;
            jb_printf(b, "%s[%d,%lld,", first && !n ? "" : ",", source, (long long)(item - text));
            jb_str(b, title);
            jb_printf(b, ",");
            jb_str(b, is_id(id) ? id : "");
            jb_printf(b, ",");
            jb_str(b, short_poster);
            jb_printf(b, ",");
            jb_str(b, version);
            jb_printf(b, ",%.2f,%.0f,", number(rating, "score"), number(rating, "votes"));
            jb_str(b, release);
            jb_printf(b, ",");
            jb_str(b, genre);
            jb_printf(b, ",%.0f,", number(item, "sizeBytes"));
            jb_str(b, added);
            jb_printf(b, "]\n");
            n++;
        }
        *cut = kept;
    }
    return n;
}

static void finish(const char *error)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_cat.error, sizeof(g_cat.error), "%s", error);
    if (!error[0]) g_cat.updated = (long long)time(NULL);
    g_cat.busy = 0;
    pthread_mutex_unlock(&g_lock);
    if (error[0]) log_line("catalog: %s", error);
}

static void *refresh_thread(void *arg)
{
    char url[256], path[FS_PATH_MAX + 64], err[160] = "", last[160] = "";
    source_t src[MAX_SOURCES];
    int count = 0, games = 0, failed = 0;
    size_t len;
    (void)arg;
    snprintf(url, sizeof(url), "%s/api/catalogs", CATALOG_SITE);
    char *text = fetch(url, 1024 * 1024, &len, err, sizeof(err));
    const char *p = text && *text == '{' ? json_get(text, "catalogs") : NULL, *item;
    while (p && *p && count < MAX_SOURCES && (p = json_next(p, &item)) != NULL) {
        source_t *s = &src[count];
        if (*item == '{' && json_str(item, "slug", s->slug, sizeof(s->slug)) && slug_ok(s->slug)) {
            if (!json_str(item, "name", s->name, sizeof(s->name)) || !s->name[0]) snprintf(s->name, sizeof(s->name), "%s", s->slug);
            count++;
        }
    }
    free(text);
    if (!count) {
        finish(err[0] ? err : "the catalog list could not be read");
        return NULL;
    }
    pthread_mutex_lock(&g_lock);
    g_cat.total = count;
    pthread_mutex_unlock(&g_lock);

    jb_t b;
    jb_init(&b);
    jb_printf(&b, "{\"sources\":[");
    for (int i = 0; i < count; i++) {
        if (i) jb_printf(&b, ",");
        jb_str(&b, src[i].name);
    }
    jb_printf(&b, "],\"files\":[");
    for (int i = 0; i < count; i++) {
        if (i) jb_printf(&b, ",");
        jb_str(&b, src[i].slug);
    }
    jb_printf(&b, "],\"games\":[\n");
    for (int i = 0; i < count && !stopping(); i++) {
        char name[64];
        snprintf(name, sizeof(name), "%s.json", src[i].slug);
        path_of(path, sizeof(path), name);
        snprintf(url, sizeof(url), "%s/catalogs/%s.json", CATALOG_SITE, src[i].slug);
        text = fetch(url, CATALOG_MAX, &len, err, sizeof(err));
        if (text && !write_file(path, text, len)) {
            snprintf(err, sizeof(err), "a catalog could not be saved. Check the free space");
            free(text);
            text = NULL;
        }
        /* One site being away keeps what it listed last time. */
        if (!text) {
            failed++;
            snprintf(last, sizeof(last), "%s", err);
            text = read_file(path, CATALOG_MAX, &len);
        }
        if (text) games += index_source(i, text, &b, games == 0);
        free(text);
        pthread_mutex_lock(&g_lock);
        g_cat.done = i + 1;
        pthread_mutex_unlock(&g_lock);
    }
    jb_printf(&b, "]}");
    path_of(path, sizeof(path), "index.json");
    int ok = !stopping() && games > 0 && !b.failed && write_file(path, b.buf, b.len);
    log_line("catalog: %d games from %d catalogs, %d not reached, index %zu KB", games, count, failed, b.len / 1024);
    jb_free(&b);
    finish(ok && failed < count ? "" : last[0] ? last : "the catalogs could not be read");
    return NULL;
}

int catalog_init(const char *state_dir)
{
    char path[FS_PATH_MAX + 64];
    struct stat st;
    snprintf(g_cat.dir, sizeof(g_cat.dir), "%s/catalog", state_dir);
    mkdir(g_cat.dir, 0755);
    path_of(path, sizeof(path), "index.json");
    if (stat(path, &st) == 0) g_cat.updated = (long long)st.st_mtime;
    return stat(g_cat.dir, &st) == 0 && S_ISDIR(st.st_mode);
}

void catalog_refresh(int force)
{
    pthread_mutex_lock(&g_lock);
    long long now = (long long)time(NULL);
    int due = force || (now - g_cat.updated > FRESH_S && now - g_cat.tried > RETRY_S);
    if (!g_cat.busy && !g_cat.stop && due) {
        if (g_cat.started) pthread_join(g_cat.th, NULL);
        g_cat.busy = 1;
        g_cat.done = g_cat.total = 0;
        g_cat.tried = now;
        g_cat.error[0] = 0;
        g_cat.started = thread_start(&g_cat.th, refresh_thread, NULL, "catalog");
        if (!g_cat.started) g_cat.busy = 0;
    }
    pthread_mutex_unlock(&g_lock);
}

void catalog_status(jb_t *b)
{
    pthread_mutex_lock(&g_lock);
    jb_printf(b, "{\"ok\":true,\"busy\":%s,\"done\":%d,\"total\":%d,\"updated\":%lld,\"error\":", g_cat.busy ? "true" : "false", g_cat.done, g_cat.total, g_cat.updated);
    jb_str(b, g_cat.error);
    jb_printf(b, "}");
    pthread_mutex_unlock(&g_lock);
}

char *catalog_index(size_t *len)
{
    char path[FS_PATH_MAX + 64];
    path_of(path, sizeof(path), "index.json");
    return read_file(path, CATALOG_MAX, len);
}

char *catalog_item(int source, long long offset, size_t *len)
{
    char path[FS_PATH_MAX + 64], head[4096], slug[48] = "", name[64];
    const char *p, *item;
    path_of(path, sizeof(path), "index.json");
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t n = fread(head, 1, sizeof(head) - 1, f);
    fclose(f);
    head[n] = 0;
    p = strstr(head, "\"files\":[");
    if (p) p += 8;
    for (int i = 0; p && i <= source && (p = json_next(p, &item)) != NULL; i++)
        if (i == source) json_str_at(item, slug, sizeof(slug));
    if (source < 0 || offset < 0 || !slug_ok(slug)) return NULL;
    snprintf(name, sizeof(name), "%s.json", slug);
    path_of(path, sizeof(path), name);
    char *buf = malloc(ITEM_MAX + 1);
    f = buf ? fopen(path, "rb") : NULL;
    const char *end = NULL;
    if (f && fseeko(f, (off_t)offset, SEEK_SET) == 0) {
        n = fread(buf, 1, ITEM_MAX, f);
        buf[n] = 0;
        if (buf[0] == '{') end = after(buf);
    }
    if (f) fclose(f);
    if (!end) {
        free(buf);
        return NULL;
    }
    *len = (size_t)(end - buf);
    buf[*len] = 0;
    return buf;
}

void catalog_stop(void)
{
    pthread_mutex_lock(&g_lock);
    g_cat.stop = 1;
    int join = g_cat.started;
    g_cat.started = 0;
    pthread_t th = g_cat.th;
    pthread_mutex_unlock(&g_lock);
    if (join) pthread_join(th, NULL);
}
