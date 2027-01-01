#include "grab.h"
#include "after.h"
#include "fs.h"
#include "log.h"
#include "stream.h"
#include "util.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_GRABS  12
#define MAX_ROUTES 12
#define MAX_PARTS  48
#define LINK_MAX   4096
#define STUB       20000000LL    /* hosts answer dead links with a small file */
#define FILE_MAX   (8 * 1024 * 1024)
#ifdef __PROSPERO__
#define TICK_MS    1000
#define STALL_MS   (10 * 60000)
#else
#define TICK_MS    50            /* the tests do not wait ten minutes */
#define STALL_MS   8000
#endif

enum { G_SENDING, G_FETCHING, G_MOVING, G_FAILED };
static const char *const k_state[] = { "sending", "fetching", "moving", "failed" };

typedef struct {
    int used, id, state, at, nroute, tried;
    int nitem, item[MAX_PARTS];                  /* TorBox jobs of the place being tried; 0 once handed on */
    double best[MAX_PARTS];
    long long since[MAX_PARTS], next;
    double progress;
    long long size, speed;
    char name[128], dir[FS_PATH_MAX], host[96], error[192], why[192];
    char *routes;                                /* the JSON array it was given */
} grab_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static grab_t g_grab[MAX_GRABS];
static int g_next_id = 1;
static char g_file[FS_PATH_MAX + 16];
static volatile int g_running;
static pthread_t g_thread;

/* ---------- reading ---------- */

/* The at-th object of a JSON array, or NULL. */
static const char *nth(const char *list, int at)
{
    const char *p = list, *item = NULL;
    if (!p || *p != '[') return NULL;
    for (int i = 0; (p = json_next(p, &item)) != NULL; i++)
        if (i == at) return item;
    return NULL;
}

static int count(const char *list)
{
    const char *p = list, *item;
    int n = 0;
    if (!p || *p != '[') return 0;
    while ((p = json_next(p, &item)) != NULL) n++;
    return n;
}

static int ends_ci(const char *s, const char *end)
{
    size_t n = strlen(s), m = strlen(end);
    return n >= m && !strcasecmp(s + n - m, end);
}

static int has(const char *s, const char *part)
{
    size_t m = strlen(part);
    for (; *s; s++)
        if (!strncasecmp(s, part, m)) return 1;
    return 0;
}

/* Name-app.rar, Name-app.part1.rar: the full-size release, whatever the listing said (recommend.js, realFormat) */
static int full_size(const char *name)
{
    char s[256];
    if (has(name, "ffpfsc") || has(name, "zstd") || has(name, "lz4") || has(name, "lizard")) return 0;
    snprintf(s, sizeof(s), "%s", name);
    char *dot = strrchr(s, '.');
    if (!dot || (strcasecmp(dot, ".rar") && strcasecmp(dot, ".7z") && strcasecmp(dot, ".zip"))) return 0;
    *dot = 0;
    char *part = strrchr(s, '.');
    if (part && !strncasecmp(part, ".part", 5) && part[5] && strspn(part + 5, "0123456789") == strlen(part + 5)) *part = 0;
    return ends_ci(s, "-app");
}

const char *grab_wrong_files(const char *format, const tb_look_t *parts, int n)
{
    int small = !strcasecmp(format, "fpkg") || !strcasecmp(format, "compressed");
    for (int i = 0; i < n; i++) {
        int dead = 1;
        for (int k = 0; k < parts[i].nfile; k++) {
            const tb_file_t *f = &parts[i].file[k];
            if (!ends_ci(f->name, ".html") && !ends_ci(f->name, ".htm") && !(f->size > 0 && f->size < STUB)) dead = 0;
        }
        if (dead) return "The link leads to an empty file";
        for (int k = 0; small && k < parts[i].nfile; k++)
            if (full_size(parts[i].file[k].name)) return "It was the full-size version";
    }
    return NULL;
}

/* ---------- the list ---------- */

static grab_t *find(int id)
{
    for (int i = 0; i < MAX_GRABS; i++)
        if (g_grab[i].used && g_grab[i].id == id) return &g_grab[i];
    return NULL;
}

static void save_locked(void)
{
    char tmp[sizeof(g_file) + 8];
    jb_t b;
    int first = 1;
    jb_init(&b);
    jb_printf(&b, "{\"next_id\":%d,\"grabs\":[", g_next_id);
    for (int i = 0; i < MAX_GRABS; i++) {
        const grab_t *g = &g_grab[i];
        if (!g->used) continue;
        jb_printf(&b, "%s{\"id\":%d,\"state\":\"%s\",\"at\":%d,\"tried\":%d,\"name\":", first ? "" : ",", g->id, k_state[g->state], g->at, g->tried);
        jb_str(&b, g->name);
        jb_printf(&b, ",\"dir\":");
        jb_str(&b, g->dir);
        jb_printf(&b, ",\"error\":");
        jb_str(&b, g->error);
        jb_printf(&b, ",\"why\":");
        jb_str(&b, g->why);
        jb_printf(&b, ",\"items\":[");
        for (int k = 0; k < g->nitem; k++) jb_printf(&b, "%s%d", k ? "," : "", g->item[k]);
        jb_printf(&b, "],\"routes\":%s}", g->routes);
        first = 0;
    }
    jb_printf(&b, "]}\n");
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_file);
    FILE *f = b.failed ? NULL : fopen(tmp, "wb");
    int ok = f && fwrite(b.buf, 1, b.len, f) == b.len;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, g_file) != 0) log_line("grab: list not saved (%s)", strerror(errno));
    jb_free(&b);
}

/* A copy of the array at p, up to its closing bracket. */
static char *copy_array(const char *p)
{
    const char *s = p;
    int depth = 0, quoted = 0;
    if (!p || *p != '[') return NULL;
    for (; *s; s++) {
        if (quoted) {
            if (*s == '\\' && s[1]) s++;
            else if (*s == '"') quoted = 0;
        } else if (*s == '"') quoted = 1;
        else if (*s == '[' || *s == '{') depth++;
        else if ((*s == ']' || *s == '}') && --depth == 0) return strndup(p, (size_t)(s - p) + 1);
    }
    return NULL;
}

static void clear_locked(grab_t *g)
{
    free(g->routes);
    memset(g, 0, sizeof(*g));
}

/* Takes the TorBox jobs of the place being tried off the list; the files stay in the account. */
static void let_go_locked(grab_t *g)
{
    for (int k = 0; k < g->nitem; k++)
        if (g->item[k]) tb_remove(g->item[k]);
    g->nitem = 0;
}

static void begin_locked(grab_t *g)
{
    const char *route = nth(g->routes, g->at);
    g->state = G_SENDING;
    g->error[0] = g->host[0] = 0;
    g->progress = 0;
    g->size = g->speed = g->next = 0;
    if (route) json_str(route, "host", g->host, sizeof(g->host));
}

static void fail_locked(grab_t *g, const char *msg)
{
    let_go_locked(g);
    g->state = G_FAILED;
    g->speed = 0;
    snprintf(g->error, sizeof(g->error), "%s", msg);
    log_line("grab %d: stopped: %s", g->id, msg);
    save_locked();
}

static void next_locked(grab_t *g, const char *reason)
{
    log_line("grab %d: place %d of %d (%s) did not work: %s", g->id, g->at + 1, g->nroute, g->host, reason);
    snprintf(g->why, sizeof(g->why), "%s", reason);
    let_go_locked(g);
    g->tried++;
    if (++g->at < g->nroute) {
        begin_locked(g);
        save_locked();
    } else {
        fail_locked(g, "No working link right now");
    }
}

static void load(void)
{
    FILE *f = fopen(g_file, "rb");
    char *s = f ? calloc(1, FILE_MAX) : NULL;
    int n = 0;
    if (s && fread(s, 1, FILE_MAX - 1, f) > 0) {
        const char *p = json_get(s, "grabs"), *item, *part;
        g_next_id = (int)json_num(s, "next_id", 1);
        while (p && n < MAX_GRABS && (p = json_next(p, &item)) != NULL) {
            grab_t *g = &g_grab[n];
            char st[16] = "";
            memset(g, 0, sizeof(*g));
            g->id = (int)json_num(item, "id", 0);
            g->at = (int)json_num(item, "at", 0);
            g->tried = (int)json_num(item, "tried", 0);
            json_str(item, "name", g->name, sizeof(g->name));
            json_str(item, "dir", g->dir, sizeof(g->dir));
            json_str(item, "error", g->error, sizeof(g->error));
            json_str(item, "why", g->why, sizeof(g->why));
            json_str(item, "state", st, sizeof(st));
            g->routes = copy_array(json_get(item, "routes"));
            g->nroute = count(g->routes);
            if (g->id <= 0 || !g->dir[0] || !g->nroute) {
                clear_locked(g);
                continue;
            }
            g->state = G_FAILED;
            for (int k = 0; k < 4; k++)
                if (!strcmp(st, k_state[k])) g->state = k;
            const char *route = nth(g->routes, g->at), *q = json_get(item, "items");
            if (route) json_str(route, "host", g->host, sizeof(g->host));
            while (q && *q != 0 && g->nitem < MAX_PARTS && (q = json_next(q, &part)) != NULL) {
                g->since[g->nitem] = now_ms();
                g->item[g->nitem++] = atoi(part);
            }
            g->used = 1;
            if (g->id >= g_next_id) g_next_id = g->id + 1;
            n++;
        }
    }
    free(s);
    if (f) fclose(f);
    log_line("grab: %d game(s) in the list", n);
}

/* ---------- following them ---------- */

/* Gives TorBox every part of the place. All of them are in its list, or none. */
static void send_locked(grab_t *g)
{
    const char *route = nth(g->routes, g->at), *links = route ? json_get(route, "links") : NULL;
    static char link[LINK_MAX];
    char pw[256] = "", err[192] = "";
    int n = count(links);
    if (n < 1 || n > MAX_PARTS) {
        next_locked(g, n ? "It is in too many parts" : "It has no links");
        return;
    }
    json_str(route, "password", pw, sizeof(pw));
    for (int k = 0; k < n; k++) {
        int id = 0;
        if (!tb_web_link_ok(json_str_at(nth(links, k), link, sizeof(link)) ? link : "")) {
            next_locked(g, "The link is not complete");
            return;
        }
        id = tb_add_held_back(link, g->dir, pw, err, sizeof(err));
        memset(link, 0, sizeof(link));
        if (!id) {
            /* No room among the other links yet, or something the user has to see to */
            if (strstr(err, "already")) {
                let_go_locked(g);
                g->next = now_ms() + 15000;
                snprintf(g->error, sizeof(g->error), "Waiting for other downloads");
            } else {
                fail_locked(g, err);
            }
            return;
        }
        g->item[k] = id;
        g->best[k] = -1;
        g->since[k] = now_ms();
        g->nitem = k + 1;
    }
    g->state = G_FETCHING;
    g->error[0] = 0;
    save_locked();
}

static void follow_locked(grab_t *g, tb_look_t *look)
{
    long long now = now_ms(), size = 0, speed = 0;
    double got = 0, parts = 0;
    int ready = 0;
    char format[24] = "", error[192] = "";
    for (int k = 0; k < g->nitem; k++) {
        tb_look_t *l = &look[k];
        if (!tb_look(g->item[k], l)) {
            next_locked(g, "TorBox dropped it");
            return;
        }
        if (l->failed) {
            if (l->verdict == TB_STOP) fail_locked(g, l->error);
            else next_locked(g, l->error[0] ? l->error : "The link is dead");
            return;
        }
        size += l->size;
        speed += l->speed;
        got += l->progress * (double)l->size;
        parts += l->progress;
        if (l->error[0]) snprintf(error, sizeof(error), "%s", l->error);
        if (l->ready) {
            ready++;
        } else if (l->progress > g->best[k] || l->queued || l->speed > 0 || l->error[0]) {
            if (l->progress > g->best[k]) g->best[k] = l->progress;
            g->since[k] = now;
        } else if (now - g->since[k] > STALL_MS) {
            next_locked(g, "The link stalled");
            return;
        }
    }
    g->size = size;
    g->speed = speed;
    g->progress = size > 0 ? got / (double)size : parts / g->nitem;
    snprintf(g->error, sizeof(g->error), "%s", error);
    if (ready < g->nitem) return;
    const char *route = nth(g->routes, g->at), *wrong;
    if (route) json_str(route, "format", format, sizeof(format));
    if ((wrong = grab_wrong_files(format, look, g->nitem)) != NULL) {
        next_locked(g, wrong);
        return;
    }
    g->state = G_MOVING;
    save_locked();
}

/* Every part is ready: on to the PS5. A part that is not taken now is offered again. */
static void hand_on_locked(grab_t *g, tb_look_t *look)
{
    static char link[LINK_MAX];
    const char *route = nth(g->routes, g->at);
    char pw[256] = "", err[192] = "";
    int ids[TB_MAX_FILES], left = 0;
    if (route) json_str(route, "password", pw, sizeof(pw));
    if (pw[0]) after_password(pw);
    if (g->nitem == 1 && route && json_str_at(nth(json_get(route, "links"), 0), link, sizeof(link))) stream_remember_last_link(link, pw);
    memset(link, 0, sizeof(link));
    for (int k = 0; k < g->nitem; k++) {
        if (!g->item[k]) continue;
        if (!tb_look(g->item[k], look)) {
            g->item[k] = 0;
            continue;
        }
        /* After a restart TorBox is asked for the files again first */
        if (!look->ready) {
            if (look->failed) {
                fail_locked(g, look->error);
                return;
            }
            left++;
            continue;
        }
        for (int i = 0; i < look->nfile; i++) ids[i] = look->file[i].id;
        if (tb_pick(g->item[k], ids, look->nfile, err, sizeof(err))) {
            g->item[k] = 0;
        } else {
            left++;
            snprintf(g->error, sizeof(g->error), "%s", err);
            g->next = now_ms() + 30000;
        }
    }
    if (!left) {
        log_line("grab %d: %d part(s) from place %d of %d are on their way to the PS5", g->id, g->nitem, g->at + 1, g->nroute);
        clear_locked(g);
        save_locked();
    }
}

static void *worker(void *arg)
{
    tb_look_t *look = calloc(MAX_PARTS, sizeof(*look));
    (void)arg;
    while (g_running && look) {
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < MAX_GRABS; i++) {
            grab_t *g = &g_grab[i];
            if (!g->used || g->state == G_FAILED || g->next > now_ms()) continue;
            if (g->state == G_SENDING) send_locked(g);
            else if (g->state == G_FETCHING) follow_locked(g, look);
            else hand_on_locked(g, look);
        }
        pthread_mutex_unlock(&g_lock);
        sleep_ms(TICK_MS);
    }
    free(look);
    return NULL;
}

/* ---------- API ---------- */

int grab_init(const char *state_dir)
{
    snprintf(g_file, sizeof(g_file), "%s/grabs.json", state_dir);
    pthread_mutex_lock(&g_lock);
    load();
    /* Parts already handed on are 0: a place being sent has none yet, so what it had is let go */
    for (int i = 0; i < MAX_GRABS; i++)
        if (g_grab[i].used && g_grab[i].state == G_SENDING) let_go_locked(&g_grab[i]);
    pthread_mutex_unlock(&g_lock);
    g_running = 1;
    if (thread_start(&g_thread, worker, NULL, "grab")) return 1;
    g_running = 0;
    return 0;
}

void grab_stop(void)
{
    if (!g_running) return;
    g_running = 0;
    pthread_join(g_thread, NULL);
    pthread_mutex_lock(&g_lock);
    save_locked();
    for (int i = 0; i < MAX_GRABS; i++) clear_locked(&g_grab[i]);
    pthread_mutex_unlock(&g_lock);
}

int grab_start(const char *body, char *err, size_t errn)
{
    char name[sizeof(g_grab[0].name)] = "", dir[FS_PATH_MAX] = "";
    const char *given = json_get(body, "routes");
    int n = count(given), id = 0;
    if (!json_str(body, "name", name, sizeof(name)) || !name[0] || !json_str(body, "dir", dir, sizeof(dir)) || !n) {
        snprintf(err, errn, "name, dir and routes are required");
        return 0;
    }
    char *routes = copy_array(given);
    if (!routes) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    grab_t *g = NULL;
    for (int i = 0; i < MAX_GRABS; i++) {
        if (!g_grab[i].used || strcmp(g_grab[i].name, name)) continue;
        if (g_grab[i].state != G_FAILED) id = g_grab[i].id;
        else clear_locked(&g_grab[i]);
    }
    for (int i = 0; i < MAX_GRABS && !id && !g; i++)
        if (!g_grab[i].used) g = &g_grab[i];
    if (g) {
        memset(g, 0, sizeof(*g));
        g->used = 1;
        g->id = id = g_next_id++;
        g->routes = routes;
        g->nroute = n < MAX_ROUTES ? n : MAX_ROUTES;
        snprintf(g->name, sizeof(g->name), "%s", name);
        snprintf(g->dir, sizeof(g->dir), "%s", dir);
        begin_locked(g);
        save_locked();
        log_line("grab %d: started, %d place(s) to try", id, g->nroute);
        routes = NULL;
    } else if (!id) {
        snprintf(err, errn, "there are already %d games waiting for TorBox", MAX_GRABS);
    }
    pthread_mutex_unlock(&g_lock);
    free(routes);
    return id;
}

int grab_retry(int id)
{
    pthread_mutex_lock(&g_lock);
    grab_t *g = find(id);
    if (g && g->state == G_FAILED) {
        /* Stopped partway (a key, a plan): the same place again. Out of places: from the first */
        if (g->at >= g->nroute) g->at = 0;
        g->tried = 0;
        g->why[0] = 0;
        begin_locked(g);
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    return g != NULL;
}

int grab_remove(int id)
{
    pthread_mutex_lock(&g_lock);
    grab_t *g = find(id);
    if (g) {
        let_go_locked(g);
        clear_locked(g);
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    return g != NULL;
}

int grab_is_active(void)
{
    int active = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_GRABS && !active; i++) active = g_grab[i].used && g_grab[i].state != G_FAILED;
    pthread_mutex_unlock(&g_lock);
    return active;
}

void grab_json(jb_t *b)
{
    int first = 1;
    pthread_mutex_lock(&g_lock);
    jb_printf(b, "\"grabs\":[");
    for (int i = 0; i < MAX_GRABS; i++) {
        const grab_t *g = &g_grab[i];
        if (!g->used) continue;
        jb_printf(b, "%s{\"id\":%d,\"state\":\"%s\",\"at\":%d,\"count\":%d,\"tried\":%d,\"parts\":%d,\"progress\":%.3f,\"size\":%lld,\"speed\":%lld,\"name\":",
                  first ? "" : ",", g->id, k_state[g->state], g->at, g->nroute, g->tried, g->nitem, g->progress, g->size, g->speed);
        jb_str(b, g->name);
        jb_printf(b, ",\"host\":");
        jb_str(b, g->host);
        jb_printf(b, ",\"error\":");
        jb_str(b, g->error);
        jb_printf(b, ",\"why\":");
        jb_str(b, g->why);
        jb_printf(b, "}");
        first = 0;
    }
    jb_printf(b, "]");
    pthread_mutex_unlock(&g_lock);
}
