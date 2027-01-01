/* Rest mode once the downloads are done: when it happens, and above all when it must not. */
#include "../src/log.h"
#include "../src/platform.h"
#include "../src/rest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_checks, g_fails;
static int g_busy, g_open, g_rests, g_asked_open;
static long long g_time = 1000;

int platform_game_open(void) { g_asked_open++; return g_open; }
int platform_rest(void) { g_rests++; return 0; }
static int busy(void) { return g_busy; }

static void check(int ok, const char *what)
{
    g_checks++;
    if (!ok) { g_fails++; printf("FAIL: %s\n", what); }
}

static int says(const char *text)
{
    jb_t b;
    jb_init(&b);
    rest_json(&b);
    int ok = strstr(b.buf, text) != NULL;
    jb_free(&b);
    return ok;
}

/* The main loop's pace */
static void pass(int seconds)
{
    for (int i = 0; i < seconds * 4; i++) rest_tick(g_time += 250);
}

static int ask(int on)
{
    char err[64] = "";
    return rest_ask(on, err, sizeof(err));
}

static void fresh(void)
{
    ask(0);
    g_busy = 1;
    g_open = g_rests = g_asked_open = 0;
}

int main(void)
{
    char logp[] = "/tmp/relay-ps5_rest_XXXXXX", err[64] = "";
    int fd = mkstemp(logp);
    if (fd < 0) return 1;
    close(fd);
    log_init(logp);
    rest_init(busy);

    g_busy = 0;
    check(!rest_ask(1, err, sizeof(err)) && !strcmp(err, "Nothing is downloading"), "nothing to wait for: refused");
    pass(600);
    check(!g_rests && says("\"state\":\"off\""), "the console never rests unasked");

    fresh();
    check(ask(1) && says("\"state\":\"on\""), "asked for while something downloads");
    pass(3600);
    check(!g_rests && says("\"state\":\"on\""), "it waits as long as the download takes");
    g_busy = 0;
    pass(10);
    g_busy = 1;   /* the download is done and its install starts */
    pass(60);
    check(!g_rests && says("\"state\":\"on\"") && !g_asked_open, "a short gap between two steps is not the end");
    g_busy = 0;
    pass(25);
    check(!g_rests && says("\"state\":\"soon\""), "announced first");
    check(says("\"left\":11"), "with the time that is left");
    pass(110);
    check(!g_rests, "two minutes' notice are two minutes");
    pass(10);
    check(g_rests == 1 && says("\"state\":\"off\""), "then it rests");
    pass(3600);
    check(g_rests == 1, "once: the console that wakes up stays up");

    fresh();
    ask(1);
    g_busy = 0;
    pass(60);
    check(says("\"state\":\"soon\"") && ask(0) && says("\"state\":\"off\""), "taken back during the notice");
    pass(600);
    check(!g_rests, "and then nothing happens");

    fresh();
    ask(1);
    g_busy = 0;
    pass(60);
    g_busy = 1;
    pass(60);
    check(!g_rests && says("\"state\":\"on\""), "a new download during the notice puts it off");
    g_busy = 0;
    pass(60);
    check(!g_rests && says("\"state\":\"soon\""), "until that is done, with a notice of its own");
    pass(100);
    check(g_rests == 1, "then it rests");

    fresh();
    ask(1);
    g_open = 1;
    pass(60);
    check(says("\"state\":\"on\""), "playing while it downloads is fine");
    g_busy = 0;
    pass(600);
    check(!g_rests && says("\"state\":\"off\""), "a game is open at the end: called off");
    g_open = 0;
    pass(600);
    check(!g_rests, "and closing the game later does not bring it back");

    fresh();
    ask(1);
    g_busy = 0;
    pass(60);
    g_open = 1;   /* someone starts a game during the notice */
    pass(600);
    check(!g_rests && says("\"state\":\"off\""), "a game started during the notice: called off");

    fresh();
    ask(1);
    g_open = -1;
    g_busy = 0;
    pass(600);
    check(!g_rests && says("\"state\":\"off\""), "what is open can't be read: the console stays on");

    unlink(logp);
    printf("test_rest: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails != 0;
}
