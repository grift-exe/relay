/* The catalogs, from a stand-in site and, when given a folder, from real files. */
#define CATALOG_SITE "http://site"
#include "http.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static const char *t_folder;
static int t_down;
static char *t_text(const char *url, size_t *len)
{
    char path[512];
    const char *body = NULL;
    if (strstr(url, "/api/catalogs")) body = t_folder ? "{\"catalogs\":[{\"slug\":\"dlps\",\"name\":\"One\"},{\"slug\":\"padrino-store\",\"name\":\"Two\"}]}"
        : "{\"catalogs\":[{\"slug\":\"a\",\"name\":\"First\"},{\"slug\":\"../x\",\"name\":\"Bad\"},{\"slug\":\"b\",\"name\":\"Second\"}]}";
    else if (!t_folder && strstr(url, "/a.json")) body = "{\"packages\":[{\"title\":\"Night \\\"Ferry\\\"\",\"titleId\":\"PPSA00001\",\"posterUrl\":\"https://pegasus-dl.dev/api/posters/abc\",\"description\":\"} ] tricky\","
        "\"psn\":{\"releaseDate\":\"2026-01-02T00:00\",\"genres\":[\"ACTION\",\"RPG\"],\"rating\":{\"score\":4.25,\"votes\":120}},\"sizeBytes\":5000000000,\"downloadLinks\":[{\"name\":\"x\",\"url\":\"https://h/1\"}]},"
        "{\"title\":\"No links\",\"downloadLinks\":[]},{\"title\":\"Undertow\",\"titleId\":\"bad\",\"posterUrl\":\"javascript:1\",\"downloadLinks\":[{\"url\":\"https://h/2\"}]}]}";
    else if (!t_folder && strstr(url, "/b.json") && !t_down) body = "[{\"title\":\"Hollow Coast\",\"downloadLinks\":[{\"url\":\"https://h/3\"}]}]";
    if (body) { *len = strlen(body); return strdup(body); }
    if (!t_folder) return NULL;
    snprintf(path, sizeof(path), "%s/%s", t_folder, strrchr(url, '/') + 1);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); *len = (size_t)ftell(f); rewind(f);
    char *b = malloc(*len + 1);
    *len = fread(b, 1, *len, f); fclose(f);
    return b;
}
typedef struct { char *b; size_t n, at; } t_conn;
static http_conn_t *t_get(const char *u, long long a, long long b, int i, const http_opts_t *o, const char *s, http_info_t *info, char *f, size_t fn)
{
    (void)a; (void)b; (void)o; (void)s; (void)f; (void)fn; (void)i;
    t_conn *c = calloc(1, sizeof(*c));
    c->b = t_text(u, &c->n);
    if (!c->b) { free(c); snprintf(info->error, sizeof(info->error), "away"); return NULL; }
    info->status = 200; info->length = strstr(u, "/b.json") ? -1 : (long long)c->n;
    return (http_conn_t *)c;
}
static int t_read(http_conn_t *h, void *buf, size_t n)
{
    t_conn *c = (t_conn *)h;
    if (n > c->n - c->at) n = c->n - c->at;
    if (n > 60000) n = 60000;
    memcpy(buf, c->b + c->at, n); c->at += n;
    return (int)n;
}
static void t_close(http_conn_t *h) { free(((t_conn *)h)->b); free(h); }
#define http_get t_get
#define http_read t_read
#define http_close t_close
#include "../src/catalog.c"

static int g_checks, g_failures;
static void check(int ok, const char *what) { g_checks++; if (!ok) { g_failures++; printf("FAIL: %s\n", what); } }
static void settle(void) { for (int i = 0; i < 600; i++) { pthread_mutex_lock(&g_lock); int b = g_cat.busy; pthread_mutex_unlock(&g_lock); if (!b) return; sleep_ms(50); } }

int main(int argc, char **argv)
{
    char dir[] = "/tmp/relay_catalog_XXXXXX", cmd[128];
    size_t len = 0;
    if (!mkdtemp(dir)) return 2;
    t_folder = argc > 1 ? argv[1] : NULL;
    check(catalog_init(dir) && !catalog_index(&len), "starts empty");
    catalog_refresh(0); settle();
    char *x = catalog_index(&len);
    check(x != NULL, "makes an index");
    if (t_folder && x) {
        long long rows = 0; for (char *p = x; *p; p++) rows += *p == '\n';
        printf("%lld games, %zu KB\n", rows - 1, len / 1024);
        FILE *f = argc > 2 ? fopen(argv[2], "wb") : NULL; if (f) { fwrite(x, 1, len, f); fclose(f); }
    } else if (x) {
        check(strstr(x, "\"sources\":[\"First\",\"Second\"]") && !strstr(x, "Bad"), "takes only plain names");
        check(strstr(x, "\"Night \\\"Ferry\\\"\",\"PPSA00001\",\"abc\",\"\",4.25,120,\"2026-01-02\",\"ACTION\",5000000000,\"\"]") != NULL, "one line has what the page shows");
        check(!strstr(x, "No links") && strstr(x, "\"Undertow\",\"\",\"\""), "skips what cannot be had, and odd values");
        long long at = atoll(strstr(x, "[0,") + 3); size_t n = 0;
        char *item = catalog_item(0, at, &n);
        check(item && strstr(item, "tricky") && item[n - 1] == '}' && !strstr(item, "Undertow"), "gives one whole listing"); free(item);
        check(!catalog_item(0, at + 3, &n) && !catalog_item(5, 0, &n) && !catalog_item(-1, 0, &n) && !catalog_item(0, 1LL << 40, &n), "and nothing else");
        free(x); t_down = 1; catalog_refresh(1); settle();
        x = catalog_index(&len);
        check(x && strstr(x, "Hollow Coast") && !g_cat.error[0], "a site that is away keeps its games");
        long long before = g_cat.tried; catalog_refresh(0); check(g_cat.tried == before && !g_cat.busy, "does not ask again while fresh");
    }
    free(x); catalog_stop();
    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir); if (system(cmd)) {}
    printf("test_catalog: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
