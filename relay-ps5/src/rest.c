#include "rest.h"
#include "log.h"
#include "platform.h"
#include "ui_text.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define CALM_MS   20000LL   /* between a download and its unpacking or install nothing is under way for a moment */
#define NOTICE_MS 120000LL

enum { R_OFF, R_ON, R_SOON };

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int (*g_busy)(void);
static int g_state;
static long long g_calm;     /* when the last work ended; 0 while there is some */
static long long g_at;       /* when the console goes to rest, once that is announced */
static long long g_now;

void rest_init(int (*busy)(void))
{
    g_busy = busy;
}

int rest_ask(int on, char *err, size_t n)
{
    int busy = g_busy && g_busy();
    pthread_mutex_lock(&g_lock);
    int ok = !on || busy || g_state != R_OFF;
    if (ok && (g_state != R_OFF) != !!on) {
        g_state = on ? R_ON : R_OFF;
        g_calm = 0;
        log_line("rest: %s", on ? "asked for, once everything is done" : "taken back");
    }
    pthread_mutex_unlock(&g_lock);
    if (!ok) snprintf(err, n, "Nothing is downloading");
    return ok;
}

void rest_tick(long long now)
{
    int tell = -1, go = 0, busy;
    pthread_mutex_lock(&g_lock);
    int wanted = g_state != R_OFF;
    pthread_mutex_unlock(&g_lock);
    if (!wanted) return;
    busy = g_busy && g_busy();
    pthread_mutex_lock(&g_lock);
    g_now = now;
    if (g_state != R_OFF && busy) {
        if (g_state == R_SOON) log_line("rest: waiting again, something new is under way");
        g_state = R_ON;
        g_calm = 0;
    } else if (g_state == R_ON && !g_calm) {
        g_calm = now;
    } else if ((g_state == R_ON && now - g_calm >= CALM_MS) || (g_state == R_SOON && now >= g_at)) {
        /* Not known counts as open: better on all night than off under someone's game */
        int open = platform_game_open();
        if (open) {
            log_line("rest: called off, %s", open > 0 ? "a game is open" : "what is open could not be read");
            g_state = R_OFF;
            tell = open > 0 ? UI_REST_GAME : UI_REST_NOT;
        } else if (g_state == R_ON) {
            log_line("rest: everything is done, rest mode in two minutes");
            g_state = R_SOON;
            g_at = now + NOTICE_MS;
            tell = UI_REST_SOON;
        } else {
            g_state = R_OFF;   /* before it happens: the console that wakes up again stays up */
            go = 1;
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (tell >= 0) notify_ps5("%s", ui_text(tell));
    if (go) {
        log_line("rest: putting the console in rest mode");
        int rc = platform_rest();
        if (rc) {
            log_line("rest: the console did not go to rest (0x%08x)", (unsigned)rc);
            notify_ps5("%s", ui_text(UI_REST_NOT));
        }
    }
}

void rest_json(jb_t *b)
{
    static const char *const names[] = { "off", "on", "soon" };
    pthread_mutex_lock(&g_lock);
    jb_printf(b, "\"rest\":{\"state\":\"%s\",\"left\":%lld}", names[g_state],
              g_state == R_SOON && g_at > g_now ? (g_at - g_now + 999) / 1000 : 0);
    pthread_mutex_unlock(&g_lock);
}
