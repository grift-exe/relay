#include <signal.h>
/* Streaming installs against a server that rate limits, as TorBox did on 30 December: one machine starts
 * answering 429, and several of the regions offered in its place are the same machine again. */
#include "http.h"
#include "log.h"
#include "pkg.h"
#include "settings.h"
#include "torbox.h"
#include "util.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SMALL (120LL * 1024 * 1024)
#define BIG   (480LL * 1024 * 1024)      /* more than the buffer holds */
#define SIZE t_size
static long long t_size = SMALL;
static pthread_mutex_t t_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *t_only;               /* the one region with a machine of its own, or NULL */
static char t_region[16], t_asked[256];
static int t_served, t_limit_after, t_refused, t_asking, t_worst, t_broken, t_bad, t_drops;
static long long t_free_at, t_got, t_from;
static int t_hang, t_with, t_without;
static int t_rate, t_line, t_most, t_open, t_peak;     /* KB/s for one connection and for all; how many are let in */
#define TUNE_SETTLE_MS 300
#define TUNE_MS 900
#define TUNE_HOLD_MS 60000
typedef struct { long long at, end; int drop, hang; } conn_t;

static unsigned char byte_at(long long o) { return (unsigned char)((o * 31 + (o >> 13)) & 255); }

static http_conn_t *t_get(const char *url, long long a, long long b, http_info_t *info)
{
    int limited, same = strstr(url, ".erth.") != NULL;
    memset(info, 0, sizeof(*info));
    pthread_mutex_lock(&t_lock);
    limited = same && t_served >= t_limit_after && now_ms() < t_free_at;
    if (t_most && t_open >= t_most) limited = 1;
    if (limited) { t_refused++; if (++t_asking > t_worst) t_worst = t_asking; }
    else t_served++;
    int broken = t_broken, drop = !same && t_drops > 0 ? t_drops-- : 0;
    pthread_mutex_unlock(&t_lock);
    sleep_ms(limited ? 60 : 15);
    if (limited || broken) {
        pthread_mutex_lock(&t_lock);
        if (limited) t_asking--;
        pthread_mutex_unlock(&t_lock);
        info->status = limited ? 429 : 500;
        snprintf(info->error, sizeof(info->error), "server answered HTTP %d", info->status);
        return NULL;
    }
    conn_t *c = calloc(1, sizeof(*c));
    pthread_mutex_lock(&t_lock); if (++t_open > t_peak) t_peak = t_open; pthread_mutex_unlock(&t_lock);
    c->at = a; c->end = b < 0 || b >= SIZE ? SIZE - 1 : b; c->drop = drop;
    pthread_mutex_lock(&t_lock); c->hang = b - a > 100000 && t_hang > 0 ? t_hang-- : 0; pthread_mutex_unlock(&t_lock);
    info->status = 206; info->range_start = a; info->range_total = SIZE; info->length = c->end - a + 1;
    return (http_conn_t *)c;
}
static http_conn_t *f_get(const char *u, long long a, long long b, int i, const http_opts_t *o, const char *e, http_info_t *n, char *f, size_t fn)
{
    (void)i; (void)f; (void)fn;
    pthread_mutex_lock(&t_lock);
    if (o && o->cookie[0] && !strcmp(o->cookie, "s=1") && !strcmp(o->referer, "https://files.example/page") && e && http_same_site(e, u)) t_with++;
    else t_without++;
    pthread_mutex_unlock(&t_lock);
    return t_get(u, a, b, n);
}
static http_conn_t *f_reuse(http_sess_t *s, const char *u, long long a, long long b, int i, const http_opts_t *o, const char *e, http_info_t *n, char *f, size_t fn)
{ (void)s; return f_get(u, a, b, i, o, e, n, f, fn); }
static int f_read(http_conn_t *hc, void *buf, size_t n)
{
    conn_t *c = (conn_t *)hc;
    if (c->drop) return 0;
    if (c->hang) { sleep_ms(25000); return 0; }
    long long left = c->end - c->at + 1;
    if (left <= 0) return 0;
    if ((long long)n > left) n = (size_t)left;
    if (t_rate) {
        if (n > 256 * 1024) n = 256 * 1024;
        pthread_mutex_lock(&t_lock); int rate = t_line && t_line / t_open < t_rate ? t_line / t_open : t_rate; pthread_mutex_unlock(&t_lock);
        sleep_ms((int)(n / 1024 * 1000 / (size_t)rate));
    }
    for (size_t k = 0; k < n; k++) ((unsigned char *)buf)[k] = byte_at(c->at + (long long)k);
    c->at += (long long)n;
    return (int)n;
}
static void f_close(http_conn_t *c) { if (c) { pthread_mutex_lock(&t_lock); t_open--; pthread_mutex_unlock(&t_lock); } free(c); }
static void f_close_reuse(http_conn_t *c, int r) { (void)r; f_close(c); }

static int f_failover(const char *host, const char *skip, char *chosen, size_t rn, char *err, size_t en)
{
    static const char *all[] = {"snam", "enam", "ecan"};
    (void)host;
    for (int i = 0; i < 3; i++) {
        if (skip && strstr(skip, all[i])) continue;
        snprintf(chosen, rn, "%s", all[i]);
        pthread_mutex_lock(&t_lock);
        snprintf(t_region, sizeof(t_region), "%s", all[i]);
        if (strlen(t_asked) < 240) { strcat(t_asked, all[i]); strcat(t_asked, " "); }
        pthread_mutex_unlock(&t_lock);
        return 1;
    }
    snprintf(err, en, "no healthy TorBox CDN region responded");
    return 0;
}
static int f_link(const char *orig, char *out, size_t n, char *err, size_t en)
{
    (void)orig; (void)err; (void)en;
    pthread_mutex_lock(&t_lock);
    int own = t_only && !strcmp(t_region, t_only);
    pthread_mutex_unlock(&t_lock);
    snprintf(out, n, "https://nexus.%s.tb-cdn.earth/file", own ? t_only : "erth");
    return 1;
}

static int f_install(const char *u, const char *n, long long s, char *c, size_t cn, char *e, size_t en);
static int t_no, t_gave_up, t_installs, t_patience = 60;
static int f_poll(const char *cid, char *st, size_t sn, long long *got, long long *total, unsigned *code)
{
    (void)cid; *code = 0; *total = SIZE;
    pthread_mutex_lock(&t_lock); *got = t_got; pthread_mutex_unlock(&t_lock);
    snprintf(st, sn, "%s", *got >= SIZE ? "completed" : t_gave_up ? "error" : "transferring");
    return 0;
}
static int f_partial(const char *t) { (void)t; return 1; }
static int f_installed(const char *t, char *v, size_t n) { (void)t; (void)v; (void)n; return 0; }

#define http_get f_get
#define http_get_reuse f_reuse
#define http_read f_read
#define http_close f_close
#define http_close_reuse f_close_reuse
#define tb_failover_cdn f_failover
#define tb_file_link f_link
#define pkg_install_url f_install
#define pkg_poll_url f_poll
#define pkg_uninstall_partial f_partial
#define pkg_is_title_installed f_installed
int updates_has(const char *id, const char *v) { (void)id; (void)v; return 0; }
#include "../src/stream.c"

/* The PS5's installer: reads the package in order over loopback. Like the real one, it gives up
 * after 6 refusals in a row, but not on silence. */
static void *installer(void *arg)
{
    (void)arg;
    unsigned char *buf = malloc(1 << 20);
    int misses = 0;
    while (t_from < SIZE && !t_no) {
        long long before = t_from, end = t_from + 16LL * 1024 * 1024 - 1;
        if (end >= SIZE) end = SIZE - 1;
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        struct timeval tv = {t_patience, 0};   /* it hangs up on silence; the real one after 2 minutes */
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        struct sockaddr_in a = {0};
        a.sin_family = AF_INET; a.sin_port = htons((uint16_t)g_port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        char req[256];
        int ok = 0;
        int rn = snprintf(req, sizeof(req), "GET /stream/%d/game.pkg HTTP/1.1\r\nHost: x\r\nRange: bytes=%lld-%lld\r\n\r\n", g_st.id, t_from, end);
        if (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0 && write(fd, req, (size_t)rn) == rn) {
            int hl = 0; char h[2048];
            while (hl < 2047 && read(fd, h + hl, 1) == 1) { h[++hl] = 0; if (hl > 3 && !strcmp(h + hl - 4, "\r\n\r\n")) { ok = strstr(h, " 206") != NULL; break; } }
            ssize_t n;
            while (ok && !t_no && t_from <= end && (n = read(fd, buf, 1 << 20)) > 0) {
                for (ssize_t k = 0; k < n; k++) if (buf[k] != byte_at(t_from + k)) t_bad++;
                pthread_mutex_lock(&t_lock); t_from += n; t_got = t_from; pthread_mutex_unlock(&t_lock);
            }
        }
        close(fd);
        misses = t_from > before || ok ? 0 : misses + 1;
        if (misses >= 6) { t_gave_up = 1; break; }
        if (t_from < SIZE) sleep_ms(200);
    }
    free(buf);
    return NULL;
}
static int f_install(const char *u, const char *n, long long s, char *c, size_t cn, char *e, size_t en)
{
    pthread_t th;
    (void)u; (void)n; (void)s; (void)e; (void)en;
    snprintf(c, cn, "EP0000-PPSA30451_00-TEST");
    t_installs++; t_gave_up = 0;
    pthread_create(&th, NULL, installer, NULL); pthread_detach(th);
    return 1;
}

static int g_checks, g_failures;
static void check(int ok, const char *what) { g_checks++; if (!ok) { g_failures++; printf("FAIL: %s\n", what); } }
static int wait_state(int want, int secs)
{
    for (int i = 0; i < secs * 10; i++) {
        pthread_mutex_lock(&g_lock); int s = g_st.state; pthread_mutex_unlock(&g_lock);
        if (s == want) return 1;
        if (s == ST_FAILED && want != ST_FAILED) return 0;
        sleep_ms(100);
    }
    return 0;
}
static void again(const char *only, int after, int secs)
{
    pthread_mutex_lock(&t_lock);
    t_only = only; t_limit_after = after; t_free_at = now_ms() + secs * 1000LL;
    t_region[0] = t_asked[0] = 0; t_served = t_refused = t_asking = t_worst = t_broken = 0; t_got = t_from = 0; t_installs = t_gave_up = t_hang = t_drops = 0; t_rate = t_line = t_most = t_peak = 0;
    pthread_mutex_unlock(&t_lock);
}

static __attribute__((noinline)) void times_left(void)
{
    /* As Silksong went: 25 s in which the PS5 gets ready, a few small reads, then 75 to 100 MB/s */
    pace_t p = {0};
    const long long whole = 3069771776LL;
    long long now = 1000000 + 24000, read = 1114112;
    double left = time_left(&p, now, read, whole - read, -1), worst = 0;
    int early = left > 0, shown = -1;
    for (int i = 0; i < 4; i++) { now += 1000; left = time_left(&p, now, read, whole - read, left); early |= left > 0; }
    check(!early, "no time left is made up while the PS5 gets ready");
    for (int i = 0; read < whole; i++) {
        now += 1000;
        read += 1000000LL * (i % 3 == 0 ? 75 : i % 3 == 1 ? 100 : 90);
        left = time_left(&p, now, read, whole - read, left);
        if (left > 0 && shown < 0) shown = i;
        double real = (double)(whole - read) / 88333333.0, off = left > 0 && real > 5 ? (left > real ? left / real : real / left) : 1;
        if (off > worst) worst = off;
    }
    check(shown >= 0 && shown <= 4, "it is there within seconds of the first bytes");
    check(worst < 1.3, "and close from the start");
    /* Slow all along, then ten times as fast; stuck; resumed with half of it there */
    pace_t q = {0};
    left = -1; read = 0;
    for (int i = 0; i < 60; i++) { now += 1000; read += 100000; left = time_left(&q, now, read, 600000000LL - read, left); }
    check(left > 5300 && left < 6500, "a slow line gets its hours");
    for (int i = 0; i < 40; i++) { now += 1000; read += 1000000; left = time_left(&q, now, read, 600000000LL - read, left); }
    check(left > 500 && left < 620, "a faster one is noticed");
    for (int i = 0; i < 40; i++) { now += 1000; left = time_left(&q, now, read, 600000000LL - read, left); }
    check(left < 0, "nothing coming is not a time");
    pace_t r = {0};
    left = -1; read = 50000000000LL;
    for (int i = 0; i < 6; i++) { now += 1000; read += 50000000; left = time_left(&r, now, read, 50000000000LL, left); }
    check(left > 900 && left < 1100, "what was there before a pause does not count as pace");
    printf("left: shown after %d s, at most %.2f times off\n", shown + 1, worst);
}

int main(int argc, char **argv)
{
    char dir[] = "/tmp/relay_stream_XXXXXX", err[192] = "", path[128];
    const char *link = "https://api.torbox.app/v1/api/webdl/requestdl?web_id=1&file_id=0";
    const char *which = argc > 1 ? argv[1] : "all";
    if (!mkdtemp(dir) || chdir(dir) != 0 || !stream_init(18136, dir)) { printf("could not start\n"); return 2; }
    snprintf(path, sizeof(path), "%s/stream.json", dir);
    struct stat sb;
    signal(SIGPIPE, SIG_IGN);           /* as main() does */

    if (!strcmp(which, "all") || !strcmp(which, "left")) times_left();
    if (!strcmp(which, "all") || !strcmp(which, "move")) {
        /* Limited partway. Two of three regions are the same machine. */
        again("ecan", 8, 600); t_drops = 3;
        check(stream_start(link, "/data", "Game PPSA30451.pkg", SIZE, 0, err, sizeof(err)), "starts");
        check(wait_state(ST_DONE, 40), "finishes on the server that works");
        check(strstr(t_asked, "ecan") != NULL, "reaches the region with its own machine");
        check(strlen(t_asked) == 15, "asks for each region once");
        check(t_bad == 0 && t_got == SIZE, "every byte arrives");
        check(!strcmp(g_st.source_host, "nexus.ecan.tb-cdn.earth"), "stays on it through a few dropped connections");
        printf("move: regions %s, refused %d\n", t_asked, t_refused);
    }
    if (!strcmp(which, "all") || !strcmp(which, "wait")) {
        /* Nowhere else to go: wait, with one worker asking. */
        again(NULL, 8, 16);
        check(stream_start(link, "/data", "Game PPSA30451.pkg", SIZE, 0, err, sizeof(err)), "starts");
        check(wait_state(ST_DONE, 55), "waits the limit out and finishes");
        check(t_refused <= 14, "does not hammer a server that is refusing");
        check(t_bad == 0 && t_got == SIZE, "every byte arrives");
        printf("wait: refused %d\n", t_refused);
    }
    if (!strcmp(which, "all") || !strcmp(which, "hang")) {
        /* Every connection goes silent at once, holding the piece the PS5 is waiting for. */
        again(NULL, 1 << 30, 0); t_hang = 4;
        check(stream_start(link, "/data", "Game PPSA30451.pkg", SIZE, 0, err, sizeof(err)), "starts");
        for (int i = 0; i < 150 && t_got < 16LL * 1024 * 1024; i++) sleep_ms(100);
        check(t_got >= 16LL * 1024 * 1024, "the spare worker keeps the PS5 fed while the others hang");
        check(wait_state(ST_DONE, 40) && t_bad == 0, "and it finishes intact");
    }
    if (!strcmp(which, "all") || !strcmp(which, "faster")) {
        /* Every connection brings the same: more of them, in fewer requests than there are pieces. */
        t_size = BIG; again(NULL, 1 << 30, 0); t_rate = 5000;
        check(stream_start(link, "/data", "Game PPSA30451.pkg", SIZE, 0, err, sizeof(err)), "starts");
        check(wait_state(ST_DONE, 40) && t_bad == 0 && t_got == SIZE, "finishes intact");
        printf("faster: %d connections, %d requests\n", g_st.target_workers, t_served);
        check(g_st.target_workers >= 10 && g_st.target_workers <= TB_AUTO_MAX_W, "uses more connections while they help");
        check(t_served <= 60, "asks for several of the 120 pieces at a time");
        /* The line is full: more connections only share it. */
        again(NULL, 1 << 30, 0); t_rate = 5000; t_line = 30000;
        check(stream_start(link, "/data", "Game PPSA30451.pkg", SIZE, 0, err, sizeof(err)), "starts");
        check(wait_state(ST_DONE, 40) && t_bad == 0 && t_got == SIZE, "finishes intact on a full line");
        printf("full line: %d connections, at most %d\n", g_st.target_workers, t_peak);
        check(g_st.target_workers == TB_AUTO_START_W && t_peak <= TB_AUTO_START_W + TB_AUTO_STEP + 1, "takes back what did not help");
        /* Only so many are let in. */
        again(NULL, 1 << 30, 0); t_rate = 5000; t_most = 8;
        check(stream_start(link, "/data", "Game PPSA30451.pkg", SIZE, 0, err, sizeof(err)), "starts");
        check(wait_state(ST_DONE, 60) && t_bad == 0 && t_got == SIZE, "finishes intact when refused more");
        printf("refused: %d connections, %d refusals\n", g_st.target_workers, t_refused);
        check(g_st.target_workers >= 6 && g_st.target_workers <= 8 && t_refused <= 6, "settles under the number that was refused");
        t_size = SMALL;
    }
    if (!strcmp(which, "all") || !strcmp(which, "leftover")) {
        /* The end of the package, read first, makes way once the PS5 has gone to the front. */
        pthread_mutex_lock(&g_lock);
        int ring = g_st.ring_n; long long cursor = g_st.read_cursor; slot_t was[4]; memcpy(was, g_st.slots, sizeof(was));
        g_st.ring_n = 4; g_st.read_cursor = 0;
        for (int i = 0; i < 4; i++) { g_st.slots[i].state = SL_READY; g_st.slots[i].refs = 0; g_st.slots[i].base = (i < 2 ? i : 100 + i) * (long long)RING_CHUNK; }
        int rmb = 0, fmb = 0; count_ring_locked(&rmb, &fmb);
        check(rmb == 8, "it does not count as read ahead");
        g_clients[0].used = 1; g_clients[0].want_base = -1; g_clients[0].cur_base = 0; g_clients[0].end_base = RING_CHUNK;
        g_clients[1].used = 1; g_clients[1].want_base = -1; g_clients[1].cur_base = 100LL * RING_CHUNK; g_clients[1].end_base = 110LL * RING_CHUNK;
        check(pick_slot_locked(2LL * RING_CHUNK, 0) == -1, "kept while it is still being read");
        g_clients[1].used = 0;
        check(pick_slot_locked(2LL * RING_CHUNK, 0) == 2, "then its place is free");
        g_clients[0].used = 0; memcpy(g_st.slots, was, sizeof(was)); g_st.ring_n = ring; g_st.read_cursor = cursor;
        pthread_mutex_unlock(&g_lock);
    }
    if (!strcmp(which, "all") || !strcmp(which, "pause")) {
        /* Paused twice, longer than the PS5 puts up with being refused. */
        again(NULL, 1 << 30, 0); t_patience = 2;
        check(stream_start(link, "/data", "Game PPSA30451.pkg", SIZE, 0, err, sizeof(err)), "starts");
        for (int k = 1; k <= 2; k++) {
            for (int i = 0; i < 200 && t_got < k * SIZE / 4; i++) sleep_ms(50);
            check(stream_pause(err, sizeof(err)) && wait_state(ST_PAUSED, 5), "pauses");
            sleep_ms(500); long long at = t_got; sleep_ms(14000);
            check(t_got == at && at > 0 && at < SIZE, "nothing moves while paused");
            check(!t_gave_up, "the PS5 does not give up on it");
            check(stream_resume(err, sizeof(err)), "resumes");
        }
        check(wait_state(ST_DONE, 30) && t_bad == 0 && t_got == SIZE, "finishes intact");
        check(t_installs == 1, "as the same install, from where it was"); t_patience = 60;
    }
    if (!strcmp(which, "all") || !strcmp(which, "dropped")) {
        /* The PS5 loses interest during a long pause. */
        again(NULL, 1 << 30, 0);
        check(stream_start(link, "/data", "Game PPSA30451.pkg", SIZE, 0, err, sizeof(err)), "starts");
        for (int i = 0; i < 200 && t_got < SIZE / 4; i++) sleep_ms(50);
        check(stream_pause(err, sizeof(err)), "pauses"); sleep_ms(1500);
        check(g_st.inst_bytes > 0, "with its progress");
        t_no = t_gave_up = 1; sleep_ms(2500);
        check(g_st.state == ST_PAUSED && g_st.inst_bytes == 0, "drops the progress the PS5 no longer has");
        pthread_mutex_lock(&t_lock); t_got = t_from = 0; pthread_mutex_unlock(&t_lock);
        check(stream_resume(err, sizeof(err)), "resumes"); t_no = 0;
        check(wait_state(ST_DONE, 40) && t_bad == 0 && t_installs == 2, "starts over and finishes");
    }
    if (!strcmp(which, "all") || !strcmp(which, "gaveup")) {
        again(NULL, 1 << 30, 0);
        check(stream_start(link, "/data", "Game PPSA30451.pkg", SIZE, 0, err, sizeof(err)), "starts");
        for (int i = 0; i < 200 && t_got < SIZE / 8; i++) sleep_ms(50);
        t_gave_up = 1; t_no = 1;
        for (int i = 0; i < 80 && g_st.state != ST_FAILED; i++) sleep_ms(100);
        check(g_st.state == ST_FAILED && !strncmp(g_st.error, "installer", 9), "says so when the PS5 gives up without an error number");
    }
    if (!strcmp(which, "all") || !strcmp(which, "keep")) {
        /* Half installed, then resumed while still limited, then while the server is broken. */
        FILE *f = fopen(path, "w");
        fprintf(f, "{\"id\":7,\"state\":\"paused\",\"orig_url\":\"%s\",\"dir\":\"/data\",\"name\":\"Game.pkg\",\"content_id\":\"EP0000-PPSA30451_00-TEST\","
                   "\"size\":%lld,\"inst_bytes\":%lld,\"sent_bytes\":%lld,\"workers_n\":16,\"auto_conns\":true}", link, SIZE, SIZE / 2, SIZE / 2);
        fclose(f);
        pthread_mutex_lock(&g_lock); memset(&g_st, 0, sizeof(g_st)); load_stream_locked(); pthread_mutex_unlock(&g_lock);
        again(NULL, 1 << 30, 0); t_broken = 1; t_got = t_from = SIZE / 2;
        check(g_st.state == ST_PAUSED && g_st.inst_bytes == SIZE / 2, "loads the half-finished install");
        check(stream_resume(err, sizeof(err)), "resumes");
        sleep_ms(300);
        check(wait_state(ST_PAUSED, 10), "a broken server leaves it paused, not failed");
        check(g_st.inst_bytes == SIZE / 2 && g_st.error[0] && stat(path, &sb) == 0, "keeps the progress and says why");
        t_no = 0;
        pthread_t th; pthread_create(&th, NULL, installer, NULL); pthread_detach(th);
        again("ecan", 0, 600); pthread_mutex_lock(&t_lock); t_got = t_from = SIZE / 2; pthread_mutex_unlock(&t_lock);
        check(stream_resume(err, sizeof(err)), "resumes again");
        check(wait_state(ST_DONE, 30), "a refusal on resume moves to another server and finishes");
        check(g_st.id == 7 && t_bad == 0 && t_got == SIZE, "from where it was, as the same install");
        printf("keep: regions %s\n", t_asked);
    }
    if (!strcmp(which, "all") || !strcmp(which, "headers")) {
        /* A link from the desktop's browser: its cookie goes with every request, and survives a restart. */
        const char *own = "https://files.example/d/game.pkg?t=1";
        http_opts_t o;
        memset(&o, 0, sizeof(o));
        snprintf(o.cookie, sizeof(o.cookie), "s=1");
        snprintf(o.referer, sizeof(o.referer), "https://files.example/page");
        t_no = 0; again(NULL, 1 << 30, 0); t_with = t_without = 0;
        check(stream_start_opts(own, "/data", "Game PPSA30451.pkg", SIZE, 4, &o, err, sizeof(err)), "starts with headers");
        check(wait_state(ST_DONE, 30) && t_bad == 0 && t_got == SIZE, "installs with them");
        check(t_with > 0 && t_without == 0, "every request carries them");
        pthread_mutex_lock(&g_lock);
        g_st.inst_bytes = SIZE / 2; save_stream_locked(); memset(&g_st, 0, sizeof(g_st)); load_stream_locked();
        check(!strcmp(g_st.opts.cookie, "s=1") && !strcmp(g_st.opts.referer, "https://files.example/page") && http_same_site(g_st.opts_site, own), "a restart keeps them");
        pthread_mutex_unlock(&g_lock);
        jb_t jb; jb_init(&jb); stream_json(&jb);
        check(!jb.failed && !strstr(jb.buf, "s=1") && !strstr(jb.buf, "files.example/page"), "the state never shows them");
        jb_free(&jb);
        snprintf(o.cookie, sizeof(o.cookie), "a\r\nHost: b");
        check(!stream_start_opts(own, "/data", "Game.pkg", SIZE, 4, &o, err, sizeof(err)), "refuses a header with a line break");
        again(NULL, 1 << 30, 0); t_with = t_without = 0;
        check(stream_start(link, "/data", "Game PPSA30451.pkg", SIZE, 0, err, sizeof(err)) && wait_state(ST_DONE, 30), "the next one starts without");
        check(t_with == 0 && !g_st.opts.cookie[0], "and nothing is left over");
    }
    stream_stop();
    unlink(path); unlink(".tmp"); rmdir(dir);
    (void)sb;
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
