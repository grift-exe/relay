/* Updates of store games, against the stand-in for Sony's servers in sony.py and a stand-in for the PS5's installer: what is
 * offered, that a package in parts arrives whole, and that the installed game is never removed. */
#include "history.h"
#include "library.h"
#include "log.h"
#include "names.h"
#include "parts.h"
#include "pkg.h"
#include "platform.h"
#include "stream.h"
#include "tls.h"
#include "updates.h"
#include "util.h"

#include <arpa/inet.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define ID "PPSA00001"

static int g_checks, g_failures, g_runs, g_uninstalls, g_installs, g_bad, g_slow, g_refuse;
static char g_dir[200], g_uri[300], g_name[200], g_list[4000];
static unsigned char *g_whole, g_seen[34100000];
static long long g_size;
static volatile long long g_got;
static volatile int g_leave, g_fd = -1, g_whole_read;
static int g_skip, g_mute;
static void switch_version(const char *to);

static void check(int ok, const char *what) { g_checks++; if (!ok) { g_failures++; printf("FAIL: %s\n", what); } }

int platform_title_running(const char *id) { (void)id; return g_runs; }
void platform_firmware(char *out, size_t n) { snprintf(out, n, "14.42"); }
int platform_notify(const char *t) { (void)t; return 1; }
int pkg_uninstall(const char *id) { (void)id; g_uninstalls++; return 1; }
int pkg_uninstall_partial(const char *id) { (void)id; g_uninstalls++; return 1; }
int pkg_read_dir(const char *d, pkg_info_t *i) { (void)d; memset(i, 0, sizeof(*i)); return 0; }
int pkg_is_title_installed(const char *t, char *v, size_t n) { (void)t; (void)v; (void)n; return 0; }
int pkg_poll_url(const char *c, char *st, size_t n, long long *got, long long *total, unsigned *code)
{
    (void)c;
    /* What the PS5 says about an update (31 Dec): all there and playable from the first second on */
    *got = *total = g_whole_read ? g_size : g_size - 65536;
    *code = 0;
    snprintf(st, n, "playable");
    return 0;
}

/* The PS5 adds words of its own to every address (14.42, 31 Dec: without them known here, no update started) */
#define ADDS "?downloadId=000000de&product=0253&serverIpAddr=127.0.0.1&r=00000001"

/* bytes a-b of an address at the payload's own server; -1 when it does not answer as it should */
static long fetch(const char *url, long long a, long long b, unsigned char *out, long max)
{
    int port = 0;
    char path[200] = "", req[400], h[2048];
    if (sscanf(url, "http://127.0.0.1:%d%199s", &port, path) != 2) return -1;
    int fd = socket(AF_INET, SOCK_STREAM, 0), hl = 0;
    struct sockaddr_in to = {0};
    to.sin_family = AF_INET; to.sin_port = htons((uint16_t)port); to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    long n = -1;
    g_fd = fd;
    if (b >= 0) snprintf(req, sizeof(req), "GET %s" ADDS " HTTP/1.1\r\nHost: x\r\nRange: bytes=%lld-%lld\r\n\r\n", path, a, b);
    else snprintf(req, sizeof(req), "GET %s" ADDS " HTTP/1.1\r\nHost: x\r\n\r\n", path);
    if (connect(fd, (struct sockaddr *)&to, sizeof(to)) == 0 && write(fd, req, strlen(req)) > 0) {
        while (hl < 2047 && read(fd, h + hl, 1) == 1) { h[++hl] = 0; if (hl > 3 && !strcmp(h + hl - 4, "\r\n\r\n")) break; }
        if (strstr(h, b >= 0 ? " 206 " : " 200 ")) {
            ssize_t k;
            for (n = 0; n < max && (k = read(fd, out + n, (size_t)(max - n))) > 0; n += k) {}
        }
    }
    g_fd = -1;
    close(fd);
    return n;
}

/* The PS5's installer: the list first, then the checksums and each part in pieces, from where it was */
static void *installer(void *arg)
{
    static unsigned char buf[2 << 20];
    static char list[20000];
    char url[300];
    const char *p, *item;
    long n = fetch(g_uri, 0, -1, (unsigned char *)list, sizeof(list) - 1);
    (void)arg;
    list[n > 0 ? n : 0] = 0;
    if (n > 0 && n < (long)sizeof(g_list)) snprintf(g_list, sizeof(g_list), "%s", list);
    if (n <= 0 || json_num(list, "originalFileSize", 0) != g_size) { g_bad++; return NULL; }
    if (!json_str(list, "playgoChunkCrcUrl", url, sizeof(url)) || fetch(url, 0, -1, buf, sizeof(buf)) != 6168) g_bad++;
    if (g_mute) return NULL;
    /* A piece of the list or of the checksums, and a name that isn't there */
    if (fetch(g_uri, 2, 11, buf, sizeof(buf)) != 10 || memcmp(buf, list + 2, 10) || fetch(url, 6000, 6167, buf, sizeof(buf)) != 168) g_bad++;
    snprintf(url, sizeof(url), "%.*s/p99.pkg", (int)(strrchr(g_uri, '/') - g_uri), g_uri);
    if (fetch(url, 0, -1, buf, sizeof(buf)) != -1) g_bad++;
    for (p = json_get(list, "pieces"); (p = json_next(p, &item)) != NULL;) {
        long long at = json_num(item, "fileOffset", -1), size = json_num(item, "fileSize", -1);
        json_str(item, "url", url, sizeof(url));
        for (long long a = 0; a < size && !g_leave;) {
            /* It does not ask for every byte */
            if (g_skip && at + a >= 10 << 20 && at + a < 12 << 20) { a = (12 << 20) - at; g_got = at + a; continue; }
            if (at + a < g_got) { a = g_got - at < size ? g_got - at : size; continue; }    /* it has these */
            long long b = a + (long long)sizeof(buf) - 1 < size ? a + (long long)sizeof(buf) - 1 : size - 1;
            n = fetch(url, a, b, buf, sizeof(buf));
            if (n != b - a + 1) { if (!g_leave) sleep_ms(100); continue; }
            if (memcmp(buf, g_whole + at + a, (size_t)n)) g_bad++;
            memset(g_seen + at + a, 1, (size_t)n);
            a += n;
            g_got = at + a;
            if (g_slow) sleep_ms(g_slow);
        }
    }
    if (!g_leave && g_got >= g_size) { sleep_ms(300); g_whole_read = 1; switch_version("01.000.011"); }     /* only now */
    return NULL;
}
static pthread_t g_th;
static int g_thr;
/* It hangs up, also on a stream that keeps it waiting. */
static void *hang_up(void *arg) { (void)arg; while (g_leave) { int fd = g_fd; if (fd >= 0) shutdown(fd, SHUT_RDWR); sleep_ms(20); } return NULL; }
static void leave(void)
{
    pthread_t th;
    if (!g_thr) return;
    g_leave = 1;
    if (pthread_create(&th, NULL, hang_up, NULL) == 0) { pthread_join(g_th, NULL); g_leave = 0; pthread_join(th, NULL); }
    g_thr = g_leave = 0;
}
int pkg_install_url(const char *uri, const char *name, long long size, char *cid, size_t n, char *err, size_t errn)
{
    (void)size;
    if (g_refuse) { snprintf(err, errn, "installer refused URI"); g_installs++; return 0; }
    leave();
    snprintf(g_uri, sizeof(g_uri), "%s", uri);
    snprintf(g_name, sizeof(g_name), "%s", name);
    snprintf(cid, n, "UP0000-" ID "_00-TESTGAME00000000");
    g_installs++;
    g_thr = pthread_create(&g_th, NULL, installer, NULL) == 0;
    return 1;
}

static char *answer(void)
{
    static char out[8000];
    jb_t b;
    jb_init(&b); updates_json(&b);
    snprintf(out, sizeof(out), "%s", b.buf ? b.buf : "");
    jb_free(&b);
    return out;
}
static char *streams(void)
{
    static char out[8000];
    jb_t b;
    jb_init(&b); stream_json(&b);
    snprintf(out, sizeof(out), "%s", b.buf ? b.buf : "");
    jb_free(&b);
    return out;
}
static void settle(void) { for (int i = 0; i < 600 && updates_busy(); i++) sleep_ms(50); }
static int stream_becomes(const char *want, int secs)
{
    char st[20] = "", why[200] = "";
    for (int i = 0; i < secs * 20; i++) {
        stream_get_status(st, sizeof(st), why, sizeof(why));
        if (!strcmp(st, want)) return 1;
        if (!strcmp(st, "failed")) break;
        sleep_ms(50);
    }
    printf("  is %s, not %s: %s\n", st, want, why);
    return 0;
}
/* Starts one and says how that ended: "" when the install began. */
static const char *starts(const char *id)
{
    static char err[300];
    err[0] = 0;
    if (!updates_start(id, err, sizeof(err))) return err;
    settle();
    const char *e = strstr(answer(), "\"error\":\"");
    snprintf(err, sizeof(err), "%.*s", e ? (int)strcspn(e + 9, "\"") : 0, e ? e + 9 : "");
    return err;
}
static char *slurp(const char *name, long long *n)
{
    char p[300];
    snprintf(p, sizeof(p), "%s/%s", g_dir, name);
    FILE *f = fopen(p, "rb");
    char *b = calloc(1, 40000000);
    *n = f && b ? (long long)fread(b, 1, 39999999, f) : 0;
    if (f) fclose(f);
    return b;
}
static void put(const char *name, const char *text)
{
    char p[300];
    snprintf(p, sizeof(p), "%s/%s", g_dir, name);
    FILE *f = fopen(p, "wb");
    if (f) { fputs(text, f); fclose(f); }
}

/* The version the console shows: it changes when an update is in, not before */
static void switch_version(const char *to)
{
    long long n;
    char *param = slurp("user/appmeta/" ID "/param.json", &n), *v = strstr(param, "01.000.01");
    if (v) memcpy(v, to, 10);
    put("user/appmeta/" ID "/param.json", param);
    free(param);
}
/* The old version again, and nothing read yet */
static void afresh(int slow) { switch_version("01.000.010"); g_whole_read = 0; g_got = 0; g_slow = slow; }

#define PAGE "https://sgst.prod.dl.playstation.net/np/" ID ".xml"

/* How many bytes of an address came, -1 when it broke off and -2 when there was no answer. */
static long long fetched(int port, const char *path, unsigned char *out, size_t n, http_info_t *info)
{
    char url[200];
    long long got = 0;
    int r;
    snprintf(url, sizeof(url), "https://localhost:%d/%s", port, path);
    http_conn_t *c = http_get(url, -1, -1, 0, NULL, NULL, info, NULL, 0);
    if (!c) return -2;
    while ((r = http_read(c, out + got, got + 700 < (long long)n ? 700 : n - (size_t)got)) > 0) got += r;
    http_close(c);
    return r < 0 ? -1 : got;
}

/* Everyone who isn't Sony: Mozilla's roots, and the name has to be theirs */
static void others(const int *port, const char *pem)
{
    static unsigned char a[8192], b[8192];
    http_info_t info;
    tls_trust(NULL);
    check(fetched(port[2], "a11/chunk.crc", a, sizeof(a), &info) == -2 && info.cert_error && strstr(info.error, "not trusted"), "a site without a known root is refused");
    tls_trust(pem);
    check(fetched(port[2], "a11/chunk.crc", a, sizeof(a), &info) == 6168 && !info.cert_error, "one in order is not");
    check(fetched(port[1], "a11/chunk.crc", b, sizeof(b), &info) == -2 && info.cert_error, "a certificate for another site is refused");
    check(fetched(port[3], "a11/chunk.crc", b, sizeof(b), &info) == -2 && info.cert_error, "and one signed by a stranger");
    check(fetched(port[2], "pieces/whole", b, sizeof(b), &info) == 6168 && !memcmp(a, b, 6168), "an answer in pieces is put together");
    check(fetched(port[2], "pieces/cut", b, sizeof(b), &info) == -1, "one that stops early is no answer");
    check(fetched(port[2], "pieces/odd", b, sizeof(b), &info) == -1, "nor one with a size that is none");
}

static void secure(const int *port, const char *pem)
{
    char err[200], *t;
    names_pretend(port[0], port[1]);
    t = parts_text(PAGE, 100000, NULL, err, sizeof(err));
    check(!t && strstr(err, "not trusted"), "a server that Sony's root did not sign is refused"); free(t);
    tls_trust(pem);
    t = parts_text(PAGE, 100000, NULL, err, sizeof(err));
    check(t && strstr(t, "<app_tag"), "the right one is not"); free(t);
    names_pretend(port[0], port[2]);
    t = parts_text(PAGE, 100000, NULL, err, sizeof(err));
    check(!t && strstr(err, "not trusted"), "a certificate for another name is refused"); free(t);
    names_pretend(port[0], port[3]);
    t = parts_text(PAGE, 100000, NULL, err, sizeof(err));
    check(!t && strstr(err, "not trusted"), "one signed by a stranger is refused"); free(t);
    names_pretend(port[0], port[1]);
    t = parts_text(PAGE, 100, NULL, err, sizeof(err));
    check(!t, "a page that is too long is not read"); free(t);
    check(!parts_text("https://example.org/np/x.xml", 1000, NULL, err, sizeof(err)), "nothing is asked from anyone else");
}

static void lookups(void)
{
    static const char *const no[] = { "https://fus01.ps5.update.playstation.net/x", "http://playstation.net/", "https://sgst.prod.dl.playstation.net.example.org/",
        "https://sgst.prod.dl.playstation.net:444/", "https://a@sgst.prod.dl.playstation.net/", "ftp://gst.prod.dl.playstation.net/", "gst.prod.dl.playstation.net", "" };
    int none = 1;
    for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++) none &= !names_ours(no[i]);
    check(none, "only the two update servers count");
    check(names_ours("http://gst.prod.dl.playstation.net/a?b") && names_ours("HTTPS://SGST.prod.dl.playstation.net"), "and both do");
    static const unsigned char q[] = "\x12\x34\1\0\0\1\0\0\0\0\0\0\3gst\0\0\1\0\1";
    static const unsigned char r[] = "\x12\x34\x81\x80\0\1\0\4\0\0\0\0\3GST\0\0\1\0\1"
        "\xc0\x0c\0\5\0\1\0\0\0\1\0\2\xc0\x0c" "\xc0\x0c\0\1\0\1\0\0\0\1\0\4\0\0\0\0" "\xc0\x0c\0\1\0\1\0\0\0\1\0\4\xc0\xa8\1\x82" "\xc0\x0c\0\1\0\1\0\0\0\1\0\4\1\2\3\4";
    unsigned char bad[sizeof(r)];
    uint32_t ip[4];
    size_t qn = sizeof(q) - 1, rn = sizeof(r) - 1;
    check(names_answer(r, rn, q, qn, ip, 4) == 1 && ip[0] == inet_addr("1.2.3.4"), "a block's answers and addresses at home are left out");
    memcpy(bad, r, rn); bad[1] ^= 1;
    check(names_answer(bad, rn, q, qn, ip, 4) == 0, "the answer to something else is not taken");
    memcpy(bad, r, rn); bad[14] ^= 1;
    check(names_answer(bad, rn, q, qn, ip, 4) == 0, "nor one for another name");
    int most = 0;
    for (size_t k = 0; k < rn; k++) { int n = names_answer(r, k, q, qn, ip, 4); if (n > most) most = n; }
    check(most == 0, "nor one that is cut off");
    for (int k = 0; k < 200000; k++) {
        memcpy(bad, r, rn);
        for (int j = 0; j < 4; j++) bad[12 + (size_t)rand() % (rn - 12)] = (unsigned char)rand();
        names_answer(bad, rn, q, qn, ip, 4);
    }
}

static void ranges(void)
{
    char err[200];
    http_info_t info;
    parts_t *p = parts_fetch("https://sgst.prod.dl.playstation.net/a11/list.json", err, sizeof(err));
    http_sess_t *s = http_sess_new();
    unsigned char *b = malloc(12 << 20);
    int bad = 0;
    check(p && p->n == 3 && p->total == g_size, "the list is read");
    if (!p) return;
    for (int i = 0; i < 60; i++) {
        /* around the seams, over all of them, and anywhere */
        long long a = i < 20 ? p->part[1 + i % 2].at - rand() % 5000 : rand() % g_size, z = a + (i % 3 ? rand() % 9000 : rand() % (12 << 20));
        if (z >= g_size) z = g_size - 1;
        http_conn_t *c = http_get_parts(i % 4 ? s : NULL, p->part, p->n, a, z, &info);
        long long n = 0;
        int r = 0;
        while (c && n <= z - a && (r = http_read(c, b + n, (size_t)(z - a + 1 - n))) > 0) n += r;
        if (!c || info.status != 206 || info.range_total != g_size || info.length != z - a + 1 || n != z - a + 1 || http_read(c, b, 1) != 0 || memcmp(b + 1, g_whole + a + 1, (size_t)(z - a))) bad++;
        if (c) http_close_reuse(c, 1);
    }
    check(bad == 0, "any stretch of a package in parts is right");
    free(b);
    http_sess_free(s);
    parts_drop(p);
    static const char *const no[] = { "{}", "{\"pieces\":[]}", "{\"pieces\":[{\"url\":\"http://gst.prod.dl.playstation.net/a\",\"fileOffset\":5,\"fileSize\":5}]}",
        "{\"originalFileSize\":6,\"pieces\":[{\"url\":\"http://gst.prod.dl.playstation.net/a\",\"fileOffset\":0,\"fileSize\":5}]}",
        "{\"pieces\":[{\"url\":\"http://example.org/a\",\"fileOffset\":0,\"fileSize\":5}]}", "{\"pieces\":[{\"url\":\"http://gst.prod.dl.playstation.net/a\",\"fileOffset\":0,\"fileSize\":-5}]}", "{\"pieces\":[7]}" };
    for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++) { p = parts_read(no[i]); if (p) bad++; parts_drop(p); }
    check(bad == 0, "a list with gaps, other servers or nonsense is not taken");
}

static void finds(void)
{
    char err[200], *a;
    check(updates_check(err, sizeof(err)), "a check starts");
    check(!updates_check(err, sizeof(err)) && updates_busy(), "and only one at a time");
    settle();
    a = answer();
    check(strstr(a, "{\"title_id\":\"" ID "\",\"have\":\"01.000.010\",\"next\":\"01.000.011\",\"size\":34000011,\"kind\":\"store\",\"state\":\"ready\",\"needs\":\"\"}") != NULL, "an update that fits");
    check(strstr(a, "\"PPSA00002\",\"have\":\"01.000.000\",\"next\":\"01.000.002\",\"size\":34000011,\"kind\":\"store\",\"state\":\"ready\"") != NULL, "the newest that this system can take");
    check(strstr(a, "\"PPSA00003\",\"have\":\"01.000.000\",\"next\":\"01.000.003\",\"size\":-1,\"kind\":\"store\",\"state\":\"firmware\",\"needs\":\"14.60\"") != NULL, "one that needs a newer system");
    check(strstr(a, "\"PPSA00004\"") && strstr(a, "\"state\":\"base\""), "one for another base");
    check(strstr(a, "\"PPSA00005\",\"have\":\"01.000.000\",\"next\":\"01.000.003\",\"size\":-1,\"kind\":\"package\",\"state\":\"listed\"") != NULL, "a sideloaded game is only told about");
    check(strstr(a, "\"PPSA00006\"") && strstr(a, "\"kind\":\"folder\",\"state\":\"listed\""), "one in a folder too");
    check(!strstr(a, "PPSA00007") && !strstr(a, "PPSA00008") && !strstr(a, "PPSA00009") && !strstr(a, "PPSA98135") && !strstr(a, "CUSA"), "nothing about the others");
    check(!strstr(a, "PPSA00010") && strstr(a, "\"error\":\"1 game could not be checked"), "a list that leads elsewhere is not used, and that is said");
    if (g_failures) printf("  %s\n", a);
    char *asked = parts_text("https://sgst.prod.dl.playstation.net/asked", 1000000, NULL, err, sizeof(err));
    check(asked && strstr(asked, "PPSA00007") && !strstr(asked, "PPSA98135") && !strstr(asked, "CUSA") && !strstr(asked, "example.org"), "Relay itself and PS4 games are not asked about");
    free(asked);
}

static void refuses(void)
{
    char err[200];
    check(strstr(starts("PPSA00003"), "14.60") != NULL, "no update for a newer system");
    check(strstr(starts("PPSA00004"), "another edition") != NULL, "none for another base");
    check(strstr(starts("PPSA00005"), "not from the PlayStation Store") != NULL, "none for a sideloaded game");
    check(strstr(starts("PPSA00007"), "up to date") != NULL, "none when up to date");
    check(!updates_start("CUSA00001", err, sizeof(err)) && !updates_start("../../etc", err, sizeof(err)) && !updates_start("", err, sizeof(err)), "nor for anything else");
    g_runs = 1;
    check(strstr(starts(ID), "Close this game") != NULL, "not while it is open");
    g_runs = -1;
    check(strstr(starts(ID), "could not check") != NULL, "nor when that is not known");
    g_runs = 0;
    check(g_installs == 0 && g_uninstalls == 0, "and the installer heard nothing");
}

static int stream_percent(void)
{
    const char *t = strstr(streams(), "\"inst_bytes\":");
    return t ? (int)(100 * atoll(t + 13) / g_size) : -1;
}

static void installs(int port)
{
    char err[200];
    int said = 0;
    afresh(450);        /* longer than a "playable" package is given */
    check(!strcmp(starts(ID), ""), "an update starts");
    for (int i = 0; i < 200 && (said = stream_percent()) < 1; i++) sleep_ms(50);
    check(said > 0 && said < 90, "the PS5 says it has everything at once, Relay does not repeat that");
    check(stream_becomes("done", 60), "and gets done");
    check(g_got == g_size && g_whole_read, "not before the PS5 has read it and shows the new version");
    int all = 1;
    for (long long i = 0; i < g_size; i++) all &= g_seen[i];
    check(g_bad == 0 && all, "every byte came, and was the right one");
    check(strstr(g_uri, "/pkg.json") != NULL && g_installs == 1, "the installer got the list, not the bare package");
    check(!strcmp(g_name, "Alpha_ Test_Game [" ID "] v01.000.011.pkg") || strstr(g_name, "[" ID "] v01.000.011.pkg"), "with the game's name");
    check(strstr(g_list, "\"numberOfSplitFiles\":3") && strstr(g_list, "hashValue") && strstr(g_list, "packageDigest") && !strstr(g_list, "playstation.net"), "the list has the checksums, and only our own addresses");
    check(strstr(streams(), "\"update\":true") && strstr(streams(), "\"can_fallback\":false") && strstr(streams(), "\"can_switch\":false"), "it can only come from Sony");
    char *asked = parts_text("https://sgst.prod.dl.playstation.net/asked", 4000000, NULL, err, sizeof(err));
    check(asked && !strstr(asked, "[\"http\", \"sgst") && !strstr(asked, "[\"https\", \"gst"), "each part came over the connection Sony gives it");
    free(asked);
    stream_clear(err, sizeof(err));
    afresh(0);
    g_refuse = 1;
    g_installs = 0;
    check(!strcmp(starts(ID), ""), "the installer may refuse");
    for (int i = 0; i < 100 && stream_is_active(); i++) sleep_ms(50);
    check(strstr(streams(), "\"state\":\"failed\"") && g_installs == 1, "then the bare package is not tried");
    check(!stream_fallback_disk(err, sizeof(err)), "nor a plain download");
    g_refuse = 0;
    stream_clear(err, sizeof(err));

    /* The PS5 turns it down without a word */
    afresh(0);
    g_mute = 1;
    check(!strcmp(starts(ID), ""), "again");
    check(stream_becomes("failed", 20) && strstr(streams(), "stopped reading"), "an update the PS5 silently drops ends with a reason");
    g_mute = 0;
    stream_clear(err, sizeof(err));

    /* Paused, Relay restarted, carried on */
    afresh(150);
    g_skip = 1;
    check(!strcmp(starts(ID), ""), "again");
    for (int i = 0; i < 200 && g_got < 6 << 20; i++) sleep_ms(50);
    check(stream_pause(err, sizeof(err)), "pausing");
    long long before = g_got;
    check(strstr(starts(ID), "paused") != NULL, "a paused one is not thrown away for another");
    leave();
    stream_stop(); updates_stop();
    stream_init(port, g_dir); updates_init(g_dir);
    check(strstr(streams(), "\"state\":\"paused\"") && strstr(streams(), "\"update\":true"), "it is still there after a restart");
    g_slow = 0;
    int resumed = stream_resume(err, sizeof(err));
    g_thr = pthread_create(&g_th, NULL, installer, NULL) == 0;      /* the PS5 has kept the install, and asks again */
    check(resumed && stream_becomes("done", 60) && g_bad == 0 && before > 0 && g_got == g_size, "and goes on");
    stream_clear(err, sizeof(err));
    g_skip = 0;

    /* Cancelled, also after a restart: the installed game stays */
    afresh(150);
    starts(ID);
    for (int i = 0; i < 200 && g_got < 4 << 20; i++) sleep_ms(50);
    check(stream_cancel(err, sizeof(err)) && g_uninstalls == 0, "cancelling leaves the installed game");
    leave();
    stream_clear(err, sizeof(err));
    g_got = 0;
    starts(ID);
    for (int i = 0; i < 200 && g_got < 4 << 20; i++) sleep_ms(50);
    stream_pause(err, sizeof(err));
    leave();
    stream_stop(); stream_init(port, g_dir);
    check(stream_cancel(err, sizeof(err)) && g_uninstalls == 0, "after a restart too");
    stream_clear(err, sizeof(err));
}

static void later(const int *port)
{
    char err[200], *was = strdup(answer()), *games = strstr(was, "\"games\"");
    long long n;
    updates_stop(); updates_init(g_dir);
    char *a = strstr(answer(), "\"games\"");
    check(games && a && !strcmp(a, games), "what was found is kept");
    names_pretend(1, 1);
    long long t0 = now_ms();
    updates_check(err, sizeof(err)); settle();
    check(strstr(answer(), "no connection") && now_ms() - t0 < 8000, "without a connection it says so, soon");
    check(strstr(answer(), "\"" ID "\"") != NULL, "and forgets nothing");
    names_pretend(port[0], port[1]);
    char *param = slurp("user/appmeta/" ID "/param.json", &n), *v = strstr(param, "01.000.010");
    if (v) v[9] = '1';
    put("user/appmeta/" ID "/param.json", param);
    check(!strstr(answer(), "\"" ID "\""), "an updated game leaves the list");
    put("updates.json", "{\"at\":5,\"games\":[{\"title_id\":\"PPSA00003\",\"have\":\"1\\\"\",\"next\":\"2\",\"kind\":\"store\",\"state\":\"ready\"},{\"title_id\":\"PPSA00002\",\"have\":\"1\",\"next\":\"2\",\"kind\":\"store\",\"state\":\"what\"},9]}");
    updates_stop(); updates_init(g_dir);
    check(strstr(answer(), "\"at\":5") && strstr(answer(), "\"games\":[]"), "a damaged list is left out");
    free(param);
    free(was);
}

int main(int argc, char **argv)
{
    int port[4], own = 20000 + getpid() % 20000;
    char user[300];
    long long n;
    if (argc != 6) return 2;
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IOLBF, 0);
    snprintf(g_dir, sizeof(g_dir), "%s", argv[1]);
    for (int i = 0; i < 4; i++) port[i] = atoi(argv[2 + i]);
    snprintf(user, sizeof(user), "%s/user", g_dir);
    library_set_user(user);
    updates_pretend(user, "14.42");
    char *pem = slurp("root.pem", &n);
    g_whole = (unsigned char *)slurp("whole", &g_size);
    lookups();
    secure(port, pem);
    others(port, pem);
    ranges();
    history_init(g_dir);
    stream_init(own, g_dir);
    updates_init(g_dir);
    check(strstr(answer(), "\"at\":0") && strstr(answer(), "\"games\":[]"), "nothing is known at first");
    finds();
    refuses();
    installs(own);
    later(port);
    stream_stop();
    updates_stop();
    printf("test_updates: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
