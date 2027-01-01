/* Moving on to the next link by itself, against a stand-in for TorBox */
#include "dl.h"
#include "fs.h"
#include "grab.h"
#include "http.h"
#include "settings.h"
#include "torbox.h"
#include "util.h"

#include <arpa/inet.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int g_checks, g_failures;
static void check(int ok, const char *what)
{
    g_checks++;
    if (!ok) { g_failures++; printf("FAIL: %s\n", what); }
}

void after_password(const char *password) { (void)password; }

/* ---------- the stand-in: a link's last word says how it behaves ---------- */

static pthread_mutex_t g_mock = PTHREAD_MUTEX_INITIALIZER;
static char g_sent[64][64];          /* id - 1 is its place */
static int g_nsent, g_limits, g_port;

static int sent(const char *word)
{
    int n = 0;
    pthread_mutex_lock(&g_mock);
    for (int i = 0; i < g_nsent; i++) n += !strcmp(g_sent[i], word);
    pthread_mutex_unlock(&g_mock);
    return n;
}

static void *serve(void *arg)
{
    int fd = (int)(long)arg, status = 200;
    static __thread char in[16384], out[2048], head[256];
    size_t len = 0, want = 0;
    char *body = NULL;
    while (len < sizeof(in) - 1) {
        ssize_t n = recv(fd, in + len, sizeof(in) - 1 - len, 0);
        if (n <= 0) break;
        len += (size_t)n; in[len] = 0;
        if (!body && (body = strstr(in, "\r\n\r\n")) != NULL) {
            body += 4;
            char *l = strcasestr(in, "content-length:");
            want = l ? strtoul(l + 15, NULL, 10) : 0;
        }
        if (body && (size_t)(in + len - body) >= want) break;
    }
    if (!strncmp(in, "POST /webdl/createwebdownload", 29)) {
        char word[64] = "", *p = body ? strstr(body, "https://host.test/") : NULL;
        if (p) sscanf(p + 18, "%63[a-z0-9-]", word);
        pthread_mutex_lock(&g_mock);
        if (g_nsent < 64) snprintf(g_sent[g_nsent++], 64, "%s", word);
        int id = g_nsent, limited = !strncmp(word, "limit", 5) && g_limits++ == 0;
        pthread_mutex_unlock(&g_mock);
        if (!strncmp(word, "dead", 4)) { status = 400; snprintf(out, sizeof(out), "{\"success\":false,\"error\":\"DOWNLOAD_SERVER_ERROR\",\"detail\":\"Link is offline.\",\"data\":null}"); }
        else if (!strncmp(word, "plan", 4)) { status = 403; snprintf(out, sizeof(out), "{\"success\":false,\"error\":\"PLAN_RESTRICTED_FEATURE\",\"detail\":\"Upgrade.\",\"data\":null}"); }
        else if (limited) { status = 429; snprintf(out, sizeof(out), "{\"success\":false,\"error\":\"COOLDOWN_LIMIT\",\"detail\":\"Slow down.\",\"data\":null}"); }
        else snprintf(out, sizeof(out), "{\"success\":true,\"error\":null,\"detail\":\"ok\",\"data\":{\"hash\":\"h%d\",\"webdownload_id\":%d}}", id, id);
    } else if (!strncmp(in, "GET /webdl/mylist", 17)) {
        char *q = strstr(in, "id="), word[64] = "";
        int id = q ? atoi(q + 3) : 0;
        pthread_mutex_lock(&g_mock);
        if (id > 0 && id <= g_nsent) snprintf(word, sizeof(word), "%s", g_sent[id - 1]);
        pthread_mutex_unlock(&g_mock);
        const char *name = !strncmp(word, "page", 4) ? "index.html" : !strncmp(word, "big", 3) ? "PPSA00001-app.part1.rar" : "Game.7z";
        long long size = !strncmp(word, "page", 4) ? 4000 : 5000000000LL;
        if (!strncmp(word, "broken", 6)) snprintf(out, sizeof(out), "{\"success\":true,\"data\":{\"id\":%d,\"name\":\"x\",\"size\":0,\"download_state\":\"failed (link dead)\",\"progress\":0,\"download_finished\":false,\"download_present\":false,\"files\":null}}", id);
        else if (!strncmp(word, "stall", 5)) snprintf(out, sizeof(out), "{\"success\":true,\"data\":{\"id\":%d,\"name\":\"x\",\"size\":100,\"download_state\":\"downloading\",\"progress\":0.2,\"download_speed\":0,\"download_finished\":false,\"download_present\":false,\"files\":null}}", id);
        else snprintf(out, sizeof(out), "{\"success\":true,\"data\":{\"id\":%d,\"name\":\"%s\",\"size\":%lld,\"download_state\":\"cached\",\"progress\":1,\"download_finished\":true,\"download_present\":true,\"files\":[{\"id\":0,\"size\":%lld,\"short_name\":\"%s-%s\"}]}}", id, word, size, size, word, name);
    } else if (!strncmp(in, "GET /webdl/requestdl", 20)) {
        snprintf(out, sizeof(out), "{\"success\":true,\"data\":\"http://127.0.0.1:%d/file\"}", g_port);
    } else {
        status = 404; snprintf(out, sizeof(out), "{}");
    }
    int n = snprintf(head, sizeof(head), "HTTP/1.1 %d X\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", status, strlen(out));
    if (send(fd, head, (size_t)n, MSG_NOSIGNAL) < 0 || send(fd, out, strlen(out), MSG_NOSIGNAL) < 0) {}
    close(fd);
    return NULL;
}

static void *accept_all(void *arg)
{
    for (;;) {
        int fd = accept((int)(long)arg, NULL, NULL);
        pthread_t t;
        if (fd >= 0 && pthread_create(&t, NULL, serve, (void *)(long)fd) == 0) pthread_detach(t);
    }
    return NULL;
}

/* ---------- helpers ---------- */

static char g_dir[128];

/* places: "dead1 good1" are two places, "a+b" one in two parts, "small:big1" says which format was promised */
static int start(const char *name, const char *places)
{
    char body[4096], list[512], err[192] = "", *save = NULL, *parts = NULL;
    int n = snprintf(body, sizeof(body), "{\"name\":\"%s\",\"dir\":\"%s\",\"routes\":[", name, g_dir), first = 1;
    snprintf(list, sizeof(list), "%s", places);
    for (char *w = strtok_r(list, " ", &save); w; w = strtok_r(NULL, " ", &save), first = 0) {
        const char *format = !strncmp(w, "small:", 6) ? (w += 6, "fpkg") : "";
        n += snprintf(body + n, sizeof(body) - (size_t)n, "%s{\"host\":\"host.test\",\"format\":\"%s\",\"password\":\"p]w\",\"links\":[", first ? "" : ",", format);
        int f = 1;
        for (char *l = strtok_r(w, "+", &parts); l; l = strtok_r(NULL, "+", &parts), f = 0)
            n += snprintf(body + n, sizeof(body) - (size_t)n, "%s\"https://host.test/%s\"", f ? "" : ",", l);
        n += snprintf(body + n, sizeof(body) - (size_t)n, "]}");
    }
    snprintf(body + n, sizeof(body) - (size_t)n, "]}");
    int id = grab_start(body, err, sizeof(err));
    if (!id) printf("start: %s\n", err);
    return id;
}

/* 1 when text is in the list of games (grabs) or of downloads */
static int in(void (*json)(jb_t *), const char *text)
{
    jb_t b;
    jb_init(&b);
    json(&b);
    int found = b.buf && strstr(b.buf, text) != NULL;
    jb_free(&b);
    return found;
}

static int soon(void (*json)(jb_t *), const char *text, int want, int seconds)
{
    for (int i = 0; i < seconds * 20; i++, usleep(50000))
        if (in(json, text) == want) return 1;
    return 0;
}

int main(void)
{
    char base[64], err[192] = "";
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t al = sizeof(a);
    pthread_t t;
    snprintf(g_dir, sizeof(g_dir), "/tmp/relay_grab_XXXXXX");
    if (!mkdtemp(g_dir) || bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(fd, 64) != 0 ||
        getsockname(fd, (struct sockaddr *)&a, &al) != 0 || pthread_create(&t, NULL, accept_all, (void *)(long)fd) != 0) {
        printf("could not start\n");
        return 2;
    }
    g_port = ntohs(a.sin_port);
    snprintf(base, sizeof(base), "http://127.0.0.1:%d", g_port);
    setenv("RELAY_PS5_TORBOX", base, 1);
    http_init();
    const char *roots[] = { g_dir };
    fs_set_roots(roots, 1);
    settings_init(g_dir);
    settings_set_torbox_key("test-key-12345");
    dl_init(g_dir);
    tb_init(g_dir);
    check(grab_init(g_dir), "starts");

    /* What an error means */
    check(tb_verdict("{\"error\":\"MONTHLY_LIMIT\"}", 400) == TB_STOP && tb_verdict("{\"error\":\"BAD_TOKEN\"}", 401) == TB_STOP && tb_verdict("", 403) == TB_STOP, "the user has to see to a key, a plan or a used-up month");
    check(tb_verdict("{\"error\":\"COOLDOWN_LIMIT\"}", 400) == TB_WAIT && tb_verdict("{}", 429) == TB_WAIT && tb_verdict(NULL, 0) == TB_WAIT, "a limit or no connection passes");
    check(tb_verdict("{\"error\":\"UNKNOWN_ERROR\"}", 500) == TB_RETRY && tb_verdict("{\"error\":\"INVALID\"}", 400) == TB_NEXT, "a fault is tried again, a dead link is not");

    int first = start("Dead", "dead1 broken1 good1");
    start("Page", "page1 good2");
    start("Big", "small:big1 small:good3");
    start("Full", "big2");
    start("Parts", "half-a1+dead2 good4+good5");
    start("Stall", "stall1 good6");
    start("Limit", "limit1");
    start("Plan", "plan1 good7");
    start("None", "dead3 dead4");
    int gone = start("Gone", "stall2 good8");
    check(first && start("Dead", "good9") == first, "the same game twice is one");
    check(!in(grab_json, "host.test/") && !in(tb_json, "\"id\""), "links are not shown, nor their parts as choices");
    int busy = grab_is_active();
    for (int i = 0; i < 40 && !tb_is_active(); i++) usleep(50000);  /* its first step sends the links */
    check(busy && grab_is_active() && tb_is_active(), "counts as work under way");
    check(grab_remove(gone) && !in(grab_json, "Gone"), "can be taken off the list");

    check(soon(dl_state_json, "good1-", 1, 20) && sent("dead1") == 1 && sent("broken1") == 1, "moves past a refused link and one that failed later");
    check(soon(dl_state_json, "good2-", 1, 20) && !in(dl_state_json, "page1"), "moves past a link that leads to a web page");
    check(soon(dl_state_json, "good3-", 1, 20) && !in(dl_state_json, "big1"), "moves past a full-size release sold as a small one");
    check(soon(dl_state_json, "big2-", 1, 20), "takes a full-size release that said so");
    check(soon(dl_state_json, "good4-", 1, 20) && soon(dl_state_json, "good5-", 1, 5) && !in(dl_state_json, "half-a1"), "a place with a dead part gives nothing to the downloads");
    check(soon(dl_state_json, "good6-", 1, 30) && sent("stall1") == 1, "moves past a link that stalled");
    check(soon(dl_state_json, "limit1-", 1, 20) && sent("limit1") == 2, "waits for a busy TorBox and sends the same link again");
    check(in(grab_json, "PLAN_RESTRICTED") && !sent("good7"), "stops when the plan does not cover it");
    check(soon(grab_json, "No working link right now", 1, 20) && in(grab_json, "Link is offline"), "says so when no place works, and why");
    check(!in(grab_json, "\"Dead\"") && !in(grab_json, "\"Parts\"") && !grab_is_active(), "what was handed on leaves the list");
    check(!sent("good8") && !sent("good9"), "nothing is sent for what was removed or already under way");

    /* A restart in the middle */
    int again = start("Restart", "stall3+good10 good11");
    check(soon(grab_json, "\"state\":\"fetching\"", 1, 5), "is under way");
    grab_stop(); tb_stop();
    tb_init(g_dir); grab_init(g_dir);
    check(in(grab_json, "Restart") && in(grab_json, "No working link right now"), "a restart keeps the list");
    check(soon(dl_state_json, "good11-", 1, 30) && sent("stall3") == 1 && !in(dl_state_json, "good10-"), "and goes on from the same place");
    check(again > first, "ids are not used twice");

    int none = 0;
    jb_t b; jb_init(&b); grab_json(&b);
    const char *p = b.buf ? strstr(b.buf, "\"name\":\"None\"") : NULL;
    while (p && p > b.buf && strncmp(p, "{\"id\":", 6)) p--;
    if (p) none = atoi(p + 6);
    jb_free(&b);
    check(none && grab_retry(none) && soon(grab_json, "No working link right now", 0, 3) && soon(grab_json, "No working link right now", 1, 20) && sent("dead3") == 2 && sent("dead4") == 2, "trying again starts from the first place");
    check(!grab_start("{\"name\":\"x\",\"dir\":\"/tmp\",\"routes\":[]}", err, sizeof(err)) && err[0], "needs somewhere to look");

    grab_stop(); tb_stop(); dl_stop();
    char cmd[160];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", g_dir);
    if (system(cmd)) {}
    printf("test_grab: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
