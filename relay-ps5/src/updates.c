/* Where Sony lists a game's versions, and that an update only goes onto the base it was made for, was learned from
 * PatchDL, Copyright (C) 2026 Knutwurst, https://github.com/knutwurst/ps5-patchdl (GPL-3.0-or-later). */
#include "updates.h"
#include "fs.h"
#include "library.h"
#include "log.h"
#include "names.h"
#include "parts.h"
#include "platform.h"
#include "stream.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define MOST        256
#define PAGE_MAX    (512 * 1024)
#define SMALL_MAX   (1024 * 1024)
#define HEAD        (64 * 1024)     /* the start of a package's last part, where it says what it is made for */
#define SELF        "PPSA98135"

typedef enum { UP_READY, UP_FIRMWARE, UP_BASE, UP_LISTED } up_state_t;
static const char *const k_state[] = { "ready", "firmware", "base", "listed" };

typedef struct {
    char id[12], have[16], next[16], needs[12], kind[12];
    long long size;
    up_state_t state;
} up_t;

typedef struct {
    char content[48], have[16], page[512], name[128];
} game_t;

static char g_user[128] = "/user", g_file[FS_PATH_MAX], g_firmware[16];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_thread;
static int g_joinable;
static volatile int g_stopping;
static struct {
    int doing;                  /* 0 nothing, 1 checking, 2 starting */
    char id[12], error[256];
    int done, of, n;
    long long at;
    up_t list[MOST];
} g_up;

void updates_pretend(const char *user, const char *firmware)
{
    snprintf(g_user, sizeof(g_user), "%s", user);
    snprintf(g_firmware, sizeof(g_firmware), "%s", firmware);
}

static int id_ok(const char *id)
{
    return id && strlen(id) == 9 && !strncmp(id, "PPSA", 4) && strspn(id + 4, "0123456789") == 5;
}

/* A whole small file, NUL-terminated, to be freed. */
static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    char *b = f ? malloc(SMALL_MAX + 1) : NULL;
    size_t n = b ? fread(b, 1, SMALL_MAX, f) : 0;
    if (f) fclose(f);
    if (b) b[n] = 0;
    if (b && n > 0) return b;
    free(b);
    return NULL;
}

/* What the PS5 keeps about an installed game. */
static int read_game(const char *id, game_t *g)
{
    char path[256], lang[16] = "";
    snprintf(path, sizeof(path), "%s/appmeta/%s/param.json", g_user, id);
    char *text = read_file(path), *p = text ? strchr(text, '{') : NULL;
    memset(g, 0, sizeof(*g));
    if (p) {
        json_str(p, "contentId", g->content, sizeof(g->content));
        json_str(p, "contentVersion", g->have, sizeof(g->have));
        json_str(p, "versionFileUri", g->page, sizeof(g->page));
        g->page[strcspn(g->page, " ")] = 0;     /* padded with spaces */
        const char *names = json_get(p, "localizedParameters"), *one = NULL;
        if (names && *names == '{') {
            one = json_get(names, "en-US");
            if (!one && json_str(names, "defaultLanguage", lang, sizeof(lang))) one = json_get(names, lang);
        }
        if (one && *one == '{') json_str(one, "titleName", g->name, sizeof(g->name));
    }
    free(text);
    return g->content[0] && g->have[0];
}

int updates_has(const char *title_id, const char *version)
{
    game_t *g = id_ok(title_id) ? calloc(1, sizeof(*g)) : NULL;
    int has = g && read_game(title_id, g) && !strcmp(g->have, version);
    free(g);
    return has;
}

/* An attribute of the XML tag that starts at `tag` and ends before `end`. */
static int attribute(const char *tag, const char *end, const char *name, char *out, size_t n)
{
    char want[40];
    int len = snprintf(want, sizeof(want), "%s=\"", name);
    out[0] = 0;
    for (const char *p = tag + 1; p + len < end; p++) {
        if (strncmp(p, want, (size_t)len) || !strchr(" \t\r\n", p[-1])) continue;
        p += len;
        const char *q = memchr(p, '"', (size_t)(end - p));
        if (!q || (size_t)(q - p) >= n) return 0;
        memcpy(out, p, (size_t)(q - p));
        out[q - p] = 0;
        return 1;
    }
    return 0;
}

/* 0x1440 for "14.40", 0 when not known */
static unsigned system_now(void)
{
    char v[16];
    unsigned a = 0, b = 0;
    if (g_firmware[0]) snprintf(v, sizeof(v), "%s", g_firmware);
    else platform_firmware(v, sizeof(v));
    return sscanf(v, "%x.%x", &a, &b) == 2 ? (a & 0xFF) << 8 | (b & 0xFF) : 0;
}

/* The newest version of this game on Sony's page that is newer than the installed one: first of those the system can take,
 * else the newest of all with u->needs set. The page also lists add-ons and other editions, which are not looked at. */
static int newest(const char *page, const game_t *g, int any_system, up_t *u, char *list, size_t listn)
{
    unsigned system = system_now();
    int fits_best = 0;
    char content[64], version[16], needs[24], url[512];
    u->next[0] = u->needs[0] = list[0] = 0;
    for (const char *tag = page; (tag = strstr(tag, "<app_tag")) != NULL;) {
        const char *open_end = strchr(tag, '>'), *close = strstr(tag, "</app_tag>");
        if (!open_end || !close) break;
        int ours = attribute(tag, open_end, "content_id", content, sizeof(content)) && !strcmp(content, g->content);
        for (const char *p = open_end; ours && (p = strstr(p, "<package")) != NULL && p < close; p++) {
            const char *end = strchr(p, '>');
            if (!end || end > close) break;
            if (!attribute(p, end, "content_ver", version, sizeof(version)) || strlen(version) != strlen(g->have) || strcmp(version, g->have) <= 0) continue;
            if (!attribute(p, end, "manifest_url", url, sizeof(url)) || !parts_is_list(url)) continue;
            attribute(p, end, "system_ver", needs, sizeof(needs));
            unsigned wants = (unsigned)strtoul(needs, NULL, 10) >> 16;
            int fits = any_system || !system || wants <= system;
            if (fits < fits_best || (fits == fits_best && strcmp(version, u->next) <= 0)) continue;
            fits_best = fits;
            snprintf(u->next, sizeof(u->next), "%s", version);
            snprintf(list, listn, "%s", url);
            if (fits) u->needs[0] = 0;
            else snprintf(u->needs, sizeof(u->needs), "%x.%02x", wants >> 8, wants & 0xFF);
        }
        tag = close;
    }
    return u->next[0] != 0;
}

typedef struct { char content[16], master[16]; } base_t;

/* The base that a package builds on, from the start of its last part: its own details come first, then those of the base.
 * One that names no base is a base itself. */
static int read_base(const char *b, size_t n, base_t *out)
{
    int seen = 0;
    char from[16];
    for (size_t i = 0; i + 6 < n; i++) {
        size_t k = i + 1;
        if (b[i] != '{') continue;
        if (b[k] == '\r') k++;
        if (strncmp(b + k, "\n  \"", 4)) continue;
        if (!json_str(b + i, "contentVersion", out->content, sizeof(out->content))) continue;
        if (json_str(b + i, "originContentVersion", from, sizeof(from)) && from[0]) {
            if (seen++) return 0;
            continue;
        }
        return json_str(b + i, "masterVersion", out->master, sizeof(out->master)) && out->master[0];
    }
    return 0;
}

static int installed_base(const char *id, base_t *out)
{
    char path[FS_PATH_MAX];
    long long size, at = -1;
    int n = 0, ok = 0;
    if (library_look(id, path, sizeof(path), &size) != LIB_STORE) return 0;
    char *b = calloc(1, HEAD + 1);
    FILE *f = b ? fopen(path, "rb") : NULL;
    strcpy(path + strlen(path) - 3, "json");
    char *text = f ? read_file(path) : NULL;
    const char *list = text && *text == '{' ? json_get(text, "pieces") : NULL, *item;
    for (; list && (list = json_next(list, &item)) != NULL; n++) at = *item == '{' ? json_num(item, "fileOffset", -1) : -1;
    if (n > 1 && at > 0 && fseeko(f, (off_t)at, SEEK_SET) == 0) ok = read_base(b, fread(b, 1, HEAD, f), out);
    if (f) fclose(f);
    free(text);
    free(b);
    return ok;
}

static int package_base(const parts_t *p, base_t *out)
{
    http_info_t info;
    long long at = p->part[p->n - 1].at;
    char *b = p->n > 1 ? calloc(1, HEAD + 1) : NULL;
    http_conn_t *c = b ? http_get_parts(NULL, p->part, p->n, at, at + HEAD - 1, &info) : NULL;
    size_t n = 0;
    int r;
    while (c && n < HEAD && (r = http_read(c, b + n, HEAD - n)) > 0) n += (size_t)r;
    if (c) http_close(c);
    int ok = n > 0 && read_base(b, n, out);
    free(b);
    return ok;
}

/* Asks Sony about one game. 1 when there is something newer (u, and the address of its list), 0 when not, -1 with err set
 * when Sony was not reached. *answered counts Sony's answers. */
static int look(const char *id, up_t *u, game_t *g, char *list, size_t listn, int *answered, char *err, size_t errn)
{
    char path[FS_PATH_MAX], why[192] = "";
    long long size;
    base_t mine, theirs;
    memset(u, 0, sizeof(*u));
    err[0] = 0;
    lib_kind_t kind = library_look(id, path, sizeof(path), &size);
    if (kind == LIB_NONE || !read_game(id, g) || !names_ours(g->page) || strncmp(g->page, "https://", 8)) return 0;
    char *page = parts_text(g->page, PAGE_MAX, NULL, why, sizeof(why));
    if (!page) {
        /* A game Sony has no page for any more is not a problem with the connection. */
        if (strstr(why, "answered HTTP 4")) {
            ++*answered;
            return 0;
        }
        snprintf(err, errn, "%s", why);
        return -1;
    }
    ++*answered;
    int found = newest(page, g, kind != LIB_STORE, u, list, listn);
    free(page);
    if (!found) return 0;
    snprintf(u->id, sizeof(u->id), "%s", id);
    snprintf(u->have, sizeof(u->have), "%s", g->have);
    snprintf(u->kind, sizeof(u->kind), "%s", library_kind_name(kind));
    u->size = -1;
    u->state = kind != LIB_STORE ? UP_LISTED : u->needs[0] ? UP_FIRMWARE : UP_READY;
    if (u->state != UP_READY) return 1;
    parts_t *p = parts_fetch(list, why, sizeof(why));
    if (!p) {
        snprintf(err, errn, "%s", why);
        return -1;
    }
    u->size = p->total;
    if (installed_base(id, &mine) && package_base(p, &theirs) && (strcmp(mine.content, theirs.content) || strcmp(mine.master, theirs.master))) {
        u->state = UP_BASE;
        log_line("updates: %s is built on %s/%s, the update on %s/%s", id, mine.content, mine.master, theirs.content, theirs.master);
    }
    parts_drop(p);
    return 1;
}

static void list_json(jb_t *b, const up_t *list, int n)
{
    jb_printf(b, "\"games\":[");
    for (int i = 0; i < n; i++)
        jb_printf(b, "%s{\"title_id\":\"%s\",\"have\":\"%s\",\"next\":\"%s\",\"size\":%lld,\"kind\":\"%s\",\"state\":\"%s\",\"needs\":\"%s\"}", i ? "," : "",
                  list[i].id, list[i].have, list[i].next, list[i].size, list[i].kind, k_state[list[i].state], list[i].needs);
    jb_printf(b, "]");
}

static void save(const up_t *list, int n, long long at)
{
    char tmp[FS_PATH_MAX + 8];
    jb_t b;
    if (!g_file[0]) return;
    jb_init(&b);
    jb_printf(&b, "{\"at\":%lld,", at);
    list_json(&b, list, n);
    jb_printf(&b, "}\n");
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_file);
    FILE *f = b.failed ? NULL : fopen(tmp, "wb");
    int ok = f && fwrite(b.buf, 1, b.len, f) == b.len;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, g_file) != 0) log_line("updates: not saved (%s)", strerror(errno));
    jb_free(&b);
}

static int plain(const char *s) { return s[strspn(s, "0123456789.")] == 0; }

static void load(void)
{
    char *text = read_file(g_file), state[12];
    const char *list = text && *text == '{' ? json_get(text, "games") : NULL, *item;
    while (list && g_up.n < MOST && (list = json_next(list, &item)) != NULL) {
        up_t *u = &g_up.list[g_up.n];
        if (*item != '{' || !json_str(item, "title_id", u->id, sizeof(u->id)) || !id_ok(u->id)) continue;
        json_str(item, "have", u->have, sizeof(u->have));
        json_str(item, "next", u->next, sizeof(u->next));
        json_str(item, "needs", u->needs, sizeof(u->needs));
        json_str(item, "kind", u->kind, sizeof(u->kind));
        json_str(item, "state", state, sizeof(state));
        u->size = json_num(item, "size", -1);
        if (!plain(u->have) || !plain(u->next) || !plain(u->needs) || u->kind[strspn(u->kind, "abcdefghijklmnopqrstuvwxyz")]) continue;
        for (int i = 0; i < 4; i++)
            if (!strcmp(state, k_state[i])) {
                u->state = (up_state_t)i;
                g_up.n++;
                break;
            }
    }
    if (text && *text == '{') g_up.at = json_num(text, "at", 0);
    free(text);
}

static void ended(const char *error)
{
    pthread_mutex_lock(&g_lock);
    g_up.doing = 0;
    snprintf(g_up.error, sizeof(g_up.error), "%s", error);
    pthread_mutex_unlock(&g_lock);
    if (error[0]) log_line("updates: %s", error);
}

static void *checker(void *arg)
{
    char (*ids)[12] = calloc(MOST, sizeof(*ids)), path[256], url[512], err[256] = "", last[256] = "";
    up_t *found = calloc(MOST, sizeof(*found)), u;
    game_t *g = calloc(1, sizeof(*g));
    int n = 0, nfound = 0, missed = 0, reached = 0;
    struct dirent *e;
    (void)arg;
    snprintf(path, sizeof(path), "%s/appmeta", g_user);
    DIR *d = ids && found && g ? opendir(path) : NULL;
    while (d && n < MOST && (e = readdir(d)) != NULL)
        if (id_ok(e->d_name) && strcmp(e->d_name, SELF)) memcpy(ids[n++], e->d_name, 10);
    if (d) closedir(d);
    pthread_mutex_lock(&g_lock);
    g_up.of = n;
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < n && !g_stopping; i++) {
        int r = look(ids[i], &u, g, url, sizeof(url), &reached, err, sizeof(err));
        if (r > 0) found[nfound++] = u;
        if (r < 0) {
            missed++;
            /* What is known about it stays. */
            pthread_mutex_lock(&g_lock);
            for (int k = 0; k < g_up.n; k++)
                if (!strcmp(g_up.list[k].id, ids[i])) found[nfound++] = g_up.list[k];
            pthread_mutex_unlock(&g_lock);
            snprintf(last, sizeof(last), "%s", err);
            if (!reached && missed == 3) break;     /* no use in asking for all of them */
        }
        pthread_mutex_lock(&g_lock);
        g_up.done = i + 1;
        pthread_mutex_unlock(&g_lock);
    }
    if (missed && !reached) {
        ended(last);
    } else if (!g_stopping) {
        long long at = (long long)time(NULL);
        pthread_mutex_lock(&g_lock);
        memcpy(g_up.list, found, sizeof(*found) * (size_t)nfound);
        g_up.n = nfound;
        g_up.at = at;
        pthread_mutex_unlock(&g_lock);
        save(found, nfound, at);
        log_line("updates: %d game(s) looked at, %d with a newer version, %d not reached", n, nfound, missed);
        if (missed) snprintf(err, sizeof(err), "%d game%s could not be checked: %s", missed, missed == 1 ? "" : "s", last);
        ended(missed ? err : "");
    } else {
        ended("");
    }
    free(ids);
    free(found);
    free(g);
    return NULL;
}

static void *starter(void *arg)
{
    char id[12], url[512], err[256] = "", name[200];
    up_t u;
    game_t *g = calloc(1, sizeof(*g));
    (void)arg;
    pthread_mutex_lock(&g_lock);
    snprintf(id, sizeof(id), "%s", g_up.id);
    pthread_mutex_unlock(&g_lock);
    int answered = 0;
    int r = g ? look(id, &u, g, url, sizeof(url), &answered, err, sizeof(err)) : -1;
    if (r == 0) snprintf(err, sizeof(err), "This game is already up to date");
    else if (r > 0 && u.state == UP_LISTED) snprintf(err, sizeof(err), "This game is not from the PlayStation Store, so Sony's update does not fit it");
    else if (r > 0 && u.state == UP_FIRMWARE) snprintf(err, sizeof(err), "This update needs system software %s", u.needs);
    else if (r > 0 && u.state == UP_BASE) snprintf(err, sizeof(err), "This update is for another edition of the game. The PS5 would refuse it");
    else if (r > 0 && !g_stopping) {
        snprintf(name, sizeof(name), "%s [%s] v%s.pkg", g->name[0] ? g->name : id, id, u.next);
        log_line("updates: %s from %s to %s, %lld bytes", id, u.have, u.next, u.size);
        stream_start(url, "/data", name, u.size, 0, err, sizeof(err));
    }
    free(g);
    ended(err);
    return NULL;
}

/* With g_lock held and nothing going on; lets go of it. */
static int run(void *(*fn)(void *), int doing, char *err, size_t errn)
{
    int join = g_joinable;
    g_joinable = 0;
    g_up.doing = doing;
    g_up.done = g_up.of = 0;
    g_up.error[0] = 0;
    pthread_mutex_unlock(&g_lock);
    if (join) pthread_join(g_thread, NULL);
    if (!thread_start(&g_thread, fn, NULL, "updates")) {
        ended("It could not be started");
        snprintf(err, errn, "It could not be started");
        return 0;
    }
    g_joinable = 1;
    return 1;
}

int updates_check(char *err, size_t errn)
{
    pthread_mutex_lock(&g_lock);
    if (g_up.doing) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "Relay is still looking for updates");
        return 0;
    }
    g_up.id[0] = 0;
    return run(checker, 1, err, errn);
}

int updates_start(const char *title_id, char *err, size_t errn)
{
    char state[16] = "none";
    if (!id_ok(title_id)) {
        snprintf(err, errn, "Only PS5 games can be updated here");
        return 0;
    }
    int runs = platform_title_running(title_id);
    if (runs) {
        snprintf(err, errn, runs > 0 ? "Close this game first" : "Relay could not check whether this game is open. Try again");
        return 0;
    }
    stream_get_status(state, sizeof(state), NULL, 0);
    if (stream_is_active() || !strcmp(state, "paused")) {
        snprintf(err, errn, "Another install is %s. Finish or cancel it first", stream_is_active() ? "running" : "paused");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    if (g_up.doing) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "Relay is still looking for updates");
        return 0;
    }
    snprintf(g_up.id, sizeof(g_up.id), "%s", title_id);
    return run(starter, 2, err, errn);
}

int updates_busy(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_up.doing != 0;
    pthread_mutex_unlock(&g_lock);
    return on;
}

void updates_json(jb_t *b)
{
    static const char *const doing[] = { "idle", "checking", "starting" };
    up_t *list = calloc(MOST, sizeof(*list));
    game_t *g = calloc(1, sizeof(*g));
    char path[FS_PATH_MAX];
    long long size;
    int n = 0, keep = 0;
    pthread_mutex_lock(&g_lock);
    jb_printf(b, "{\"ok\":true,\"state\":\"%s\",\"title_id\":\"%s\",\"done\":%d,\"of\":%d,\"at\":%lld,\"error\":", doing[g_up.doing], g_up.id, g_up.done,
              g_up.of, g_up.at);
    jb_str(b, g_up.error);
    if (list) memcpy(list, g_up.list, sizeof(*list) * (size_t)(n = g_up.n));
    pthread_mutex_unlock(&g_lock);
    /* What was updated or deleted since then is left out. */
    for (int i = 0; g && i < n; i++)
        if (library_look(list[i].id, path, sizeof(path), &size) != LIB_NONE && read_game(list[i].id, g) && strcmp(g->have, list[i].next) < 0)
            list[keep++] = list[i];
    jb_printf(b, ",");
    list_json(b, list, keep);
    jb_printf(b, "}");
    free(list);
    free(g);
}

int updates_init(const char *state_dir)
{
    g_stopping = 0;
    snprintf(g_file, sizeof(g_file), "%s/updates.json", state_dir);
    pthread_mutex_lock(&g_lock);
    memset(&g_up, 0, sizeof(g_up));
    load();
    pthread_mutex_unlock(&g_lock);
    return 1;
}

void updates_stop(void)
{
    g_stopping = 1;
    if (g_joinable) pthread_join(g_thread, NULL);
    g_joinable = 0;
}
