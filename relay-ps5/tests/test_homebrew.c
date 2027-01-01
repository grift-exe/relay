/* The homebrew catalog, from a stand-in site signed with a key made here. Given a folder with the real manifest.json,
 * manifest.sig and index.json, also whether the keys built in take those. */
#include "after.h"
#include "dl.h"
#include "http.h"
#include "library.h"
#include "pkg.h"
#include "platform.h"
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char t_manifest[2048], t_index[512], t_app[1024], t_url[256], t_name[128], t_to[1024], t_path[1024], t_sum[80];
static unsigned char t_sig[64];
static size_t t_signed = 64;
static int t_down, t_gets, t_kind, t_running, t_dls, t_busy, t_expected;
static long long t_size;
static char t_had[256], t_title[16] = "PPSA00042";
typedef struct { const char *b; size_t n, at; } t_conn;
static http_conn_t *t_get(const char *u, long long a, long long b, int i, const http_opts_t *o, const char *s, http_info_t *info, char *f, size_t fn)
{
    (void)a; (void)b; (void)i; (void)o; (void)s; (void)f; (void)fn;
    t_conn *c = calloc(1, sizeof(*c));
    t_gets++;
    info->status = t_down ? 503 : 200;
    if (strstr(u, "manifest.json")) { c->b = t_manifest; c->n = strlen(t_manifest); }
    else if (strstr(u, "manifest.sig")) { c->b = (const char *)t_sig; c->n = t_signed; }
    else if (strstr(u, "index.json")) { c->b = t_index; c->n = strlen(t_index); }
    else if (strstr(u, "apps/PPSA00042.json")) { c->b = t_app; c->n = strlen(t_app); }
    else { c->b = "<html>"; c->n = 6; info->status = 404; }
    info->length = strstr(u, "index") ? -1 : (long long)c->n;
    return (http_conn_t *)c;
}
static int t_read(http_conn_t *h, void *buf, size_t n)
{
    t_conn *c = (t_conn *)h;
    if (n > c->n - c->at) n = c->n - c->at;
    memcpy(buf, c->b + c->at, n); c->at += n;
    return (int)n;
}
static void t_close(http_conn_t *h) { free(h); }
#define http_get t_get
#define http_read t_read
#define http_close t_close
#include "../src/homebrew.c"

int dl_add_sized(const char *url, const char *dir, const char *name, long long size, int c, int insecure, const http_opts_t *o, char *e, size_t en)
{
    (void)c; (void)o; (void)e; (void)en; (void)dir;
    snprintf(t_url, sizeof(t_url), "%s", url); snprintf(t_name, sizeof(t_name), "%s", name); t_size = insecure ? -1 : size;
    return ++t_dls;
}
int dl_get_status(int id, char *s, size_t sn, char *p, size_t pn, char *e, size_t en) { (void)id; (void)e; (void)en; snprintf(s, sn, "queued"); snprintf(p, pn, "%s", t_path); return 1; }
int dl_busy_path(const char *p) { (void)p; return t_busy; }
int after_expect(const char *p, const char *to, const char *id, const char *sum) { (void)id; snprintf(t_path, sizeof(t_path), "%s", p); snprintf(t_to, sizeof(t_to), "%s", to); snprintf(t_sum, sizeof(t_sum), "%s", sum); return 1; }
int after_expected(const char *to, char *p, size_t n) { if (!t_expected || strcmp(to, t_to)) return 0; snprintf(p, n, "%s", t_path); return 1; }
int after_active(void) { return 0; }
int platform_title_running(const char *id) { (void)id; return t_running; }
lib_kind_t library_look(const char *id, char *p, size_t n, long long *s) { (void)id; *s = -1; snprintf(p, n, "%s", t_had); return (lib_kind_t)t_kind; }
int pkg_read_dir(const char *d, pkg_info_t *i) { (void)d; memset(i, 0, sizeof(*i)); snprintf(i->title_id, sizeof(i->title_id), "%s", t_title); return 1; }

static int g_checks, g_failures;
static void check(int ok, const char *what) { g_checks++; if (!ok) { g_failures++; printf("FAIL: %s   (%s / %s)\n", what, g_hb.error, g_hb.job_error); } }
static void settle(void) { for (int i = 0; i < 200 && homebrew_busy(); i++) sleep_ms(50); }

static EVP_PKEY *t_key;
static void sign(int sequence)
{
    unsigned char a[32], b[32]; unsigned n; char ha[65], hb[65]; size_t len = 64;
    EVP_Digest(t_index, strlen(t_index), a, &n, EVP_sha256(), NULL); EVP_Digest(t_app, strlen(t_app), b, &n, EVP_sha256(), NULL);
    for (int i = 0; i < 32; i++) { snprintf(ha + 2 * i, 3, "%02x", a[i]); snprintf(hb + 2 * i, 3, "%02x", b[i]); }
    snprintf(t_manifest, sizeof(t_manifest), "{\"commit\":\"x\",\"files\":{\"apps/PPSA00042.json\":\"%s\",\"index.json\":\"%s\"},\"schema\":3,\"sequence\":%d}", hb, ha, sequence);
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    if (EVP_DigestSignInit(c, NULL, NULL, NULL, t_key) != 1 || EVP_DigestSign(c, t_sig, &len, (unsigned char *)t_manifest, strlen(t_manifest)) != 1) printf("FAIL: signing\n");
    EVP_MD_CTX_free(c);
}
static void app(const char *more)
{
    snprintf(t_app, sizeof(t_app), "{\"schema\":3,\"id\":\"PPSA00042\",\"titleid\":\"PPSA00042\",\"name\":\"Tide: Player\",\"artifact_url\":\"https://github.com/a/b/releases/download/1/x.zip\","
        "\"sha256\":\"%064d\",\"size\":5000,%s}", 7, more);
}
static const char *shown(void) { static char s[600]; jb_t b; jb_init(&b); homebrew_status(&b); snprintf(s, sizeof(s), "%s", b.buf); jb_free(&b); return s; }
static int install(void) { char e[200] = ""; int ok = homebrew_install("PPSA00042", "/tmp", e, sizeof(e)); settle(); return ok && g_hb.job == J_ADDED; }

int main(int argc, char **argv)
{
    char dir[] = "/tmp/relay_homebrew_XXXXXX", cmd[128], err[200] = "";
    const char *root = "/tmp";
    size_t len = 0, n = 32;
    const char *good = "\"status\":\"available\",\"format\":\"zip\",\"conflicts_with\":[]";
    if (!mkdtemp(dir)) return 2;
    fs_set_roots(&root, 1);
    if (argc > 1) {
        char *f[3]; size_t l[3]; const char *names[] = { "manifest.json", "manifest.sig", "index.json" };
        snprintf(g_hb.dir, sizeof(g_hb.dir), "%s", argv[1]);
        for (int i = 0; i < 3; i++) f[i] = read_file(names[i], &l[i]);
        check(f[0] && f[1] && f[2] && signed_by_them(f[0], l[0], f[1], l[1]) && listed(f[0], "index.json", f[2], l[2]), "the real catalog's signature and list");
        if (f[0]) { f[0][20] ^= 1; check(!signed_by_them(f[0], l[0], f[1], l[1]), "and not with one letter changed"); }
        for (int i = 0; i < 3; i++) free(f[i]);
    }
    t_key = EVP_PKEY_Q_keygen(NULL, NULL, "ED25519");
    EVP_PKEY_get_raw_public_key(t_key, g_keys[1], &n);   /* the spare one: either may sign */
    check(homebrew_init(dir) && !homebrew_index(&len), "starts empty");
    snprintf(t_index, sizeof(t_index), "{\"apps\":[{\"id\":\"PPSA00042\"}]}"); app(good); sign(5);
    homebrew_refresh(0); settle();
    char *x = homebrew_index(&len);
    check(x && !strcmp(x, t_index) && strstr(shown(), "\"error\":\"\",\"job\":null"), "takes a signed list"); free(x);
    int before = t_gets; homebrew_refresh(0); settle(); check(t_gets == before, "does not ask again while fresh");

    snprintf(t_index, sizeof(t_index), "{\"apps\":[{\"id\":\"PPSA66666\"}]}"); homebrew_refresh(1); settle();
    x = homebrew_index(&len); check(x && strstr(x, "00042") && strstr(shown(), "signature"), "refuses a list that was not signed"); free(x);
    sign(6); t_sig[3] ^= 1; homebrew_refresh(1); settle(); x = homebrew_index(&len); check(x && strstr(x, "00042"), "and a wrong signature"); free(x);
    t_sig[3] ^= 1; t_signed = 63; homebrew_refresh(1); settle(); x = homebrew_index(&len); check(x && strstr(x, "00042"), "and half of one"); free(x); t_signed = 64;
    sign(4); homebrew_refresh(1); settle(); x = homebrew_index(&len); check(x && strstr(x, "00042") && strstr(shown(), "older"), "and an older list"); free(x);
    t_down = 1; homebrew_refresh(1); settle(); x = homebrew_index(&len); check(x && strstr(shown(), "did not answer"), "a site that is away keeps the list"); free(x); t_down = 0;
    sign(6); homebrew_refresh(1); settle(); x = homebrew_index(&len); check(x && strstr(x, "66666") && !g_hb.error[0], "a newer signed one is taken"); free(x);

    check(install() && t_dls == 1 && t_size == 5000 && strstr(t_url, "x.zip"), "queues the app from its author");
    check(!strcmp(t_name, "Tide_ Player PPSA00042.zip") && strlen(t_sum) == 64 && t_sum[63] == '7', "under its name, with its checksum");
    check(strstr(t_to, "/PPSA00042") && strstr(t_path, t_name), "to a folder called by its ID");
    t_expected = t_busy = 1; check(!install() && strstr(g_hb.job_error, "already on its way"), "not twice"); t_busy = 0;
    check(install() && t_dls == 2, "but again when the first was removed"); t_expected = 0;
    app("\"status\":\"available\",\"format\":\"zip\",\"x\":1"); check(!install() && strstr(g_hb.job_error, "signed catalog"), "nothing the signature does not cover");
    sign(7); check(install() && t_dls == 3, "a newer listing fetches the newer list first");
    app("\"status\":\"coming_soon\",\"format\":\"zip\""); sign(8); check(!install(), "not one without a release");
    app("\"status\":\"available\",\"format\":\"ffpkg\""); sign(9); check(!install(), "nor an image");
    app(good); char *at = strstr(t_app, "https:"); memcpy(at, "http:/", 6); sign(10); check(!install(), "nor over a plain link");
    app(good); memcpy(strstr(t_app, "titleid\":\"") + 10, "../../etc", 9); sign(11); check(!install(), "nor with an odd ID");
    app(good); memcpy(strstr(t_app, "titleid\":\"") + 10, SELF, 9); sign(12); check(!install(), "nor over Relay itself");
    app(good); sign(13); t_running = 1; check(!install() && strstr(g_hb.job_error, "Close"), "nor while it runs"); t_running = 0;
    t_kind = LIB_FOLDER; snprintf(t_had, sizeof(t_had), "%s/elsewhere", dir); snprintf(cmd, sizeof(cmd), "mkdir %s/elsewhere", dir); if (system(cmd)) {}
    check(install() && strstr(t_to, "/elsewhere") && strstr(t_path, dir), "an update goes to where the app is");
    snprintf(t_title, sizeof(t_title), "PPSA00043"); check(!install(), "but not over another app"); snprintf(t_title, sizeof(t_title), "PPSA00042");
    t_kind = LIB_IMAGE; check(!install() && strstr(g_hb.job_error, "another way"), "nor over an image"); t_kind = LIB_FOLDER;
    app("\"status\":\"available\",\"format\":\"zip\",\"conflicts_with\":[\"PPSA00042-other\"]"); sign(14); check(!install() && strstr(g_hb.job_error, "same ID"), "nor when two apps share the ID");
    t_kind = LIB_NONE; check(install(), "such a one is fine when neither is here");
    check(!homebrew_install("../../x/y/z", "/tmp", err, sizeof(err)) && !homebrew_install("x", "/tmp", err, sizeof(err)), "takes only IDs");
    homebrew_stop(); check(!homebrew_install("PPSA00042", "/tmp", err, sizeof(err)), "nothing after the stop");
    EVP_PKEY_free(t_key);
    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir); if (system(cmd)) {}
    printf("test_homebrew: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
