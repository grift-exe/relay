#include "settings.h"
#include "fs.h"
#include "log.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define FAV_MAX 16
#define SUPPORT_DOWNLOADS 2               /* finished downloads before the page asks for support */
#define SUPPORT_CLOSED_S  (7 * 86400LL)   /* closed: asked again a week later (maintainer, 18 Dec) */
#define SUPPORT_OPENED_S  (30 * 86400LL)  /* opened the ways to support: a month later */

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_file[FS_PATH_MAX];
static char g_fav[FAV_MAX][FS_PATH_MAX];
static int g_nfav;
static long long g_limit;
static char g_key[SETTINGS_KEY_MAX];  /* the TorBox key: saved, never sent to the page */
static int g_tb_default;              /* 1 when pasted links go through TorBox by default */
static int g_tb_licensed;             /* 1 when the saved TorBox account has a valid plan */
static char g_tb_plan[24];            /* TorBox plan label (display only) */
static int g_tb_days;                 /* TorBox remaining days (display only) */
static char g_tb_cdn_order[256];      /* Ranked TorBox CDN failover order CSV (e.g. "latm,hare,snam") */
static char g_tb_cdn_active[16];      /* Currently active TorBox CDN region ("auto" or code) */
static char g_rd_token[SETTINGS_RD_TOKEN_MAX];   /* Real-Debrid access/private token: never sent to the page */
static char g_rd_refresh[SETTINGS_RD_TOKEN_MAX]; /* Real-Debrid OAuth refresh token: never sent to the page */
static char g_rd_cid[128];                       /* Real-Debrid OAuth client_id */
static char g_rd_csec[128];                      /* Real-Debrid OAuth client_secret: never sent to the page */
static long long g_rd_expires;                   /* epoch seconds when g_rd_token expires (0 = private token) */
static int g_rd_default;                         /* 1 when pasted links go through Real-Debrid by default */
static int g_rd_licensed;                        /* 1 when Real-Debrid account is Premium */
static int g_rd_days;                            /* remaining Premium days */
static char g_rd_user[64];                       /* Real-Debrid username (display only) */
static char g_ad_key[SETTINGS_KEY_MAX];          /* AllDebrid API key: never sent to the page */
static int g_ad_default;                         /* 1 when pasted links go through AllDebrid by default */
static int g_ad_licensed;                        /* 1 when AllDebrid account is Premium */
static int g_ad_days;                            /* remaining AllDebrid Premium days */
static char g_ad_user[64];                       /* AllDebrid username (display only) */
static int g_history_days = 3;                   /* auto-clean history older than N days (0 = never) */
static int g_pkg_auto_delete;         /* 1 when installed PKGs default to auto-delete */
static int g_pkg_auto_install;        /* 1 when finished PKG downloads auto-install after a countdown */
static int g_arc_auto_extract;        /* 1 when finished archive downloads auto-extract after a countdown */
static int g_arc_auto_delete;         /* 1 when extracted archives default to auto-delete */
static int g_pkg_stream_install;      /* 1 when direct .pkg/.fpkg links stream straight to the PS5 installer */
static int g_cd_debrid = 3;           /* seconds before auto-picking Debrid service (0 = disabled) */
static int g_cd_mode = 5;             /* seconds before auto-picking install mode (0 = disabled) */
static int g_cd_torrent = 3;          /* seconds before auto-starting torrent download (0 = disabled) */
static int g_cd_action = 3;           /* seconds before auto-install/extract/delete prompt (0 = disabled) */
static long long g_support_after;     /* seconds: the support balloon waits until then */

static int clamp_cd(int v)
{
    return v <= 0 ? 0 : (v > 30 ? 30 : v);
}

static int clamp_days(int v)
{
    return v <= 0 ? 0 : (v > 365 ? 365 : v);
}

/* secret: the file, with the key; otherwise /api/state, which only says whether there is one */
static void body_locked(jb_t *b, int secret)
{
    jb_printf(b, "{\"limit\":%lld,\"favorites\":[", g_limit);
    for (int i = 0; i < g_nfav; i++) {
        if (i) jb_printf(b, ",");
        jb_str(b, g_fav[i]);
    }
    jb_printf(b, "]");
    if (secret && g_key[0]) {
        jb_printf(b, ",\"torbox_key\":");
        jb_str(b, g_key);
    }
    if (secret && g_rd_token[0]) {
        jb_printf(b, ",\"rd_token\":");
        jb_str(b, g_rd_token);
        if (g_rd_refresh[0]) {
            jb_printf(b, ",\"rd_refresh\":");
            jb_str(b, g_rd_refresh);
        }
        if (g_rd_cid[0]) {
            jb_printf(b, ",\"rd_client_id\":");
            jb_str(b, g_rd_cid);
        }
        if (g_rd_csec[0]) {
            jb_printf(b, ",\"rd_client_secret\":");
            jb_str(b, g_rd_csec);
        }
        if (g_rd_expires > 0) jb_printf(b, ",\"rd_expires_at\":%lld", g_rd_expires);
    }
    if (secret && g_ad_key[0]) {
        jb_printf(b, ",\"ad_key\":");
        jb_str(b, g_ad_key);
    }
    if (secret) {
        jb_printf(b, ",\"torbox_default\":%s,\"rd_default\":%s,\"ad_default\":%s,\"history_days\":%d,\"pkg_auto_delete\":%s,\"pkg_auto_install\":%s,\"arc_auto_extract\":%s,\"arc_auto_delete\":%s,\"pkg_stream_install\":%s,\"cd_debrid\":%d,\"cd_mode\":%d,\"cd_torrent\":%d,\"cd_action\":%d,\"support_after\":%lld",
                  (g_key[0] && g_tb_default) ? "true" : "false",
                  (g_rd_token[0] && g_rd_default) ? "true" : "false",
                  (g_ad_key[0] && g_ad_default) ? "true" : "false",
                  g_history_days,
                  g_pkg_auto_delete ? "true" : "false",
                  g_pkg_auto_install ? "true" : "false", g_arc_auto_extract ? "true" : "false",
                  g_arc_auto_delete ? "true" : "false", g_pkg_stream_install ? "true" : "false",
                  g_cd_debrid, g_cd_mode, g_cd_torrent, g_cd_action, g_support_after);
        jb_printf(b, ",\"torbox_cdn_order\":");
        jb_str(b, g_tb_cdn_order);
        jb_printf(b, ",\"torbox_cdn_active\":");
        jb_str(b, g_tb_cdn_active);
    } else {
        jb_printf(b, ",\"torbox\":%s,\"torbox_default\":%s,\"torbox_licensed\":%s,\"torbox_days\":%d,\"torbox_plan\":",
                  g_key[0] ? "true" : "false",
                  (g_key[0] && g_tb_default) ? "true" : "false",
                  (g_key[0] && g_tb_licensed) ? "true" : "false",
                  g_key[0] ? g_tb_days : 0);
        jb_str(b, g_key[0] ? g_tb_plan : "");
        jb_printf(b, ",\"realdebrid\":%s,\"realdebrid_default\":%s,\"realdebrid_licensed\":%s,\"realdebrid_days\":%d,\"realdebrid_user\":",
                  g_rd_token[0] ? "true" : "false",
                  (g_rd_token[0] && g_rd_default) ? "true" : "false",
                  (g_rd_token[0] && g_rd_licensed) ? "true" : "false",
                  g_rd_token[0] ? g_rd_days : 0);
        jb_str(b, g_rd_token[0] ? g_rd_user : "");
        jb_printf(b, ",\"alldebrid\":%s,\"alldebrid_default\":%s,\"alldebrid_licensed\":%s,\"alldebrid_days\":%d,\"alldebrid_user\":",
                  g_ad_key[0] ? "true" : "false",
                  (g_ad_key[0] && g_ad_default) ? "true" : "false",
                  (g_ad_key[0] && g_ad_licensed) ? "true" : "false",
                  g_ad_key[0] ? g_ad_days : 0);
        jb_str(b, g_ad_key[0] ? g_ad_user : "");
        jb_printf(b, ",\"history_days\":%d,\"pkg_auto_delete\":%s,\"pkg_auto_install\":%s,\"arc_auto_extract\":%s,\"arc_auto_delete\":%s,\"pkg_stream_install\":%s,\"cd_debrid\":%d,\"cd_mode\":%d,\"cd_torrent\":%d,\"cd_action\":%d",
                  g_history_days,
                  g_pkg_auto_delete ? "true" : "false", g_pkg_auto_install ? "true" : "false",
                  g_arc_auto_extract ? "true" : "false", g_arc_auto_delete ? "true" : "false",
                  g_pkg_stream_install ? "true" : "false",
                  g_cd_debrid, g_cd_mode, g_cd_torrent, g_cd_action);
        jb_printf(b, ",\"torbox_cdn_order\":");
        jb_str(b, g_tb_cdn_order);
        jb_printf(b, ",\"torbox_cdn_active\":");
        jb_str(b, g_tb_cdn_active);
    }
    jb_printf(b, "}");
}

static void save_locked(void)
{
    jb_t b;
    char tmp[FS_PATH_MAX + 8];
    jb_init(&b);
    body_locked(&b, 1);
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_file);
    FILE *f = b.failed ? NULL : fopen(tmp, "wb");
    int ok = f && fwrite(b.buf, 1, b.len, f) == b.len;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, g_file) != 0) log_line("settings: not saved (%s)", strerror(errno));
    jb_free(&b);
}

static void drop_locked(int i)
{
    g_nfav--;
    if (i < g_nfav) memmove(g_fav[i], g_fav[i + 1], (size_t)(g_nfav - i) * sizeof(g_fav[0]));
}

void settings_init(const char *state_dir)
{
    static char buf[FAV_MAX * FS_PATH_MAX + 4096];
    const char *p, *item;
    pthread_mutex_lock(&g_lock);
    snprintf(g_file, sizeof(g_file), "%s/settings.json", state_dir);
    g_nfav = 0;
    g_limit = 0;
    g_key[0] = 0;
    g_tb_default = 0;
    g_tb_licensed = 0;
    g_tb_plan[0] = 0;
    g_tb_days = 0;
    g_rd_token[0] = 0;
    g_rd_refresh[0] = 0;
    g_rd_cid[0] = 0;
    g_rd_csec[0] = 0;
    g_rd_expires = 0;
    g_rd_default = 0;
    g_rd_licensed = 0;
    g_rd_days = 0;
    g_rd_user[0] = 0;
    g_ad_key[0] = 0;
    g_ad_default = 0;
    g_ad_licensed = 0;
    g_ad_days = 0;
    g_ad_user[0] = 0;
    g_history_days = 3;
    g_pkg_auto_delete = 1;
    g_pkg_auto_install = 1;
    g_arc_auto_extract = 1;
    g_arc_auto_delete = 0;
    g_pkg_stream_install = 1;
    g_cd_debrid = 3;
    g_cd_mode = 5;
    g_cd_torrent = 3;
    g_cd_action = 3;
    g_support_after = 0;
    FILE *f = fopen(g_file, "rb");
    if (f) {
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        buf[n] = 0;
        fclose(f);
        g_limit = json_num(buf, "limit", 0);
        if (g_limit < 0) g_limit = 0;
        json_str(buf, "torbox_key", g_key, sizeof(g_key));
        g_tb_default = g_key[0] && json_bool(buf, "torbox_default", 0);
        g_tb_licensed = g_key[0] ? 1 : 0;
        json_str(buf, "rd_token", g_rd_token, sizeof(g_rd_token));
        json_str(buf, "rd_refresh", g_rd_refresh, sizeof(g_rd_refresh));
        json_str(buf, "rd_client_id", g_rd_cid, sizeof(g_rd_cid));
        json_str(buf, "rd_client_secret", g_rd_csec, sizeof(g_rd_csec));
        g_rd_expires = json_num(buf, "rd_expires_at", 0);
        g_rd_default = g_rd_token[0] && json_bool(buf, "rd_default", 0);
        json_str(buf, "ad_key", g_ad_key, sizeof(g_ad_key));
        g_ad_default = g_ad_key[0] && json_bool(buf, "ad_default", 0);
        g_history_days = clamp_days((int)json_num(buf, "history_days", 3));
        g_pkg_auto_delete = json_bool(buf, "pkg_auto_delete", 1);
        g_pkg_auto_install = json_bool(buf, "pkg_auto_install", 1);
        g_arc_auto_extract = json_bool(buf, "arc_auto_extract", 1);
        g_arc_auto_delete = json_bool(buf, "arc_auto_delete", 0);
        g_pkg_stream_install = json_bool(buf, "pkg_stream_install", 1);
        g_cd_debrid = clamp_cd((int)json_num(buf, "cd_debrid", 3));
        g_cd_mode = clamp_cd((int)json_num(buf, "cd_mode", 5));
        g_cd_torrent = clamp_cd((int)json_num(buf, "cd_torrent", 3));
        g_cd_action = clamp_cd((int)json_num(buf, "cd_action", 3));
        g_support_after = json_num(buf, "support_after", 0);
        json_str(buf, "torbox_cdn_order", g_tb_cdn_order, sizeof(g_tb_cdn_order));
        json_str(buf, "torbox_cdn_active", g_tb_cdn_active, sizeof(g_tb_cdn_active));
        for (p = json_get(buf, "favorites"); p && g_nfav < FAV_MAX && (p = json_next(p, &item)) != NULL;)
            if (json_str_at(item, g_fav[g_nfav], FS_PATH_MAX)) g_nfav++;
    }
    pthread_mutex_unlock(&g_lock);
    log_line("settings: limit %lld bytes/s, %d favourite folder(s), TorBox key %s, Real-Debrid %s, AllDebrid %s, history %d d",
             g_limit, g_nfav, g_key[0] ? "saved" : "none", g_rd_token[0] ? "saved" : "none",
             g_ad_key[0] ? "saved" : "none", g_history_days);
}

long long settings_limit(void)
{
    return __atomic_load_n(&g_limit, __ATOMIC_RELAXED);
}

void settings_set_limit(long long bytes)
{
    pthread_mutex_lock(&g_lock);
    __atomic_store_n(&g_limit, bytes > 0 ? bytes : 0, __ATOMIC_RELAXED);
    save_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("settings: limit %lld bytes/s", g_limit);
}

int settings_favorite(const char *path, int on, char *err, size_t errn)
{
    char dir[FS_PATH_MAX];
    struct stat st;
    if (!on) {
        /* A drive taken out must not keep its favourites there for ever: no path check here */
        snprintf(dir, sizeof(dir), "%s", path);
    } else if (!fs_resolve(path, dir, sizeof(dir)) || stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        snprintf(err, errn, "the folder is outside the allowed drives");
        return 0;
    }
    int at = -1, ok = 1;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nfav; i++)
        if (!strcmp(g_fav[i], dir)) at = i;
    if (on && at < 0 && g_nfav == FAV_MAX) {
        snprintf(err, errn, "there are already %d favourites", FAV_MAX);
        ok = 0;
    } else if (on && at < 0) {
        snprintf(g_fav[g_nfav++], FS_PATH_MAX, "%s", dir);
        save_locked();
    } else if (!on && at >= 0) {
        drop_locked(at);
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    return ok;
}

void settings_path_changed(const char *from, const char *to)
{
    size_t n = strlen(from);
    int changed = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = g_nfav - 1; i >= 0; i--) {
        char now[FS_PATH_MAX * 2];
        if (strncmp(g_fav[i], from, n) || (g_fav[i][n] != 0 && g_fav[i][n] != '/')) continue;
        changed = 1;
        if (to) snprintf(now, sizeof(now), "%s%s", to, g_fav[i] + n);
        if (!to || strlen(now) >= FS_PATH_MAX) drop_locked(i);
        else memcpy(g_fav[i], now, strlen(now) + 1);
    }
    if (changed) save_locked();
    pthread_mutex_unlock(&g_lock);
}

int settings_torbox_key(char *out, size_t n)
{
    pthread_mutex_lock(&g_lock);
    snprintf(out, n, "%s", g_key);
    pthread_mutex_unlock(&g_lock);
    return out[0] != 0;
}

void settings_set_torbox_key(const char *key)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_key, sizeof(g_key), "%s", key);
    if (!key[0]) {
        g_tb_default = 0;
        g_tb_licensed = 0;
        g_tb_plan[0] = 0;
        g_tb_days = 0;
    }
    save_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("settings: TorBox key %s", key[0] ? "saved" : "removed");
}

void settings_set_torbox_licensed(int licensed)
{
    pthread_mutex_lock(&g_lock);
    g_tb_licensed = (g_key[0] && licensed) ? 1 : 0;
    pthread_mutex_unlock(&g_lock);
}

void settings_set_torbox_info(int licensed, const char *plan, int days)
{
    pthread_mutex_lock(&g_lock);
    if (g_key[0]) {
        g_tb_licensed = licensed ? 1 : 0;
        snprintf(g_tb_plan, sizeof(g_tb_plan), "%s", plan ? plan : "");
        g_tb_days = days > 0 ? days : 0;
    }
    pthread_mutex_unlock(&g_lock);
}

int settings_torbox_licensed(void)
{
    pthread_mutex_lock(&g_lock);
    int ok = g_key[0] && g_tb_licensed;
    pthread_mutex_unlock(&g_lock);
    return ok;
}

int settings_rd_token(char *out, size_t n)
{
    pthread_mutex_lock(&g_lock);
    snprintf(out, n, "%s", g_rd_token);
    pthread_mutex_unlock(&g_lock);
    return out[0] != 0;
}

int settings_rd_oauth(char *refresh, size_t rn, char *cid, size_t cn, char *csec, size_t sn, long long *expires_at)
{
    pthread_mutex_lock(&g_lock);
    if (refresh && rn) snprintf(refresh, rn, "%s", g_rd_refresh);
    if (cid && cn) snprintf(cid, cn, "%s", g_rd_cid);
    if (csec && sn) snprintf(csec, sn, "%s", g_rd_csec);
    if (expires_at) *expires_at = g_rd_expires;
    int ok = g_rd_refresh[0] && g_rd_cid[0] && g_rd_csec[0];
    pthread_mutex_unlock(&g_lock);
    return ok;
}

void settings_set_rd_token(const char *token)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_rd_token, sizeof(g_rd_token), "%s", token);
    memset(g_rd_refresh, 0, sizeof(g_rd_refresh));
    memset(g_rd_cid, 0, sizeof(g_rd_cid));
    memset(g_rd_csec, 0, sizeof(g_rd_csec));
    g_rd_expires = 0;
    if (!token[0]) {
        g_rd_default = 0;
        g_rd_licensed = 0;
        g_rd_days = 0;
        g_rd_user[0] = 0;
    }
    save_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("settings: Real-Debrid token %s", token[0] ? "saved" : "removed");
}

void settings_set_rd_oauth(const char *token, const char *refresh, const char *cid, const char *csec, long long expires_at)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_rd_token, sizeof(g_rd_token), "%s", token ? token : "");
    if (refresh && refresh[0]) snprintf(g_rd_refresh, sizeof(g_rd_refresh), "%s", refresh);
    if (cid && cid[0]) snprintf(g_rd_cid, sizeof(g_rd_cid), "%s", cid);
    if (csec && csec[0]) snprintf(g_rd_csec, sizeof(g_rd_csec), "%s", csec);
    g_rd_expires = expires_at > 0 ? expires_at : 0;
    save_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("settings: Real-Debrid OAuth credentials saved");
}

int settings_rd_default(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_rd_token[0] && g_rd_default;
    pthread_mutex_unlock(&g_lock);
    return on;
}

void settings_set_rd_default(int on)
{
    pthread_mutex_lock(&g_lock);
    g_rd_default = (on && g_rd_token[0]) ? 1 : 0;
    save_locked();
    int saved = g_rd_default;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: Real-Debrid default %s", saved ? "on" : "off");
}

void settings_set_rd_license(int licensed, int days, const char *user)
{
    pthread_mutex_lock(&g_lock);
    g_rd_licensed = (g_rd_token[0] && licensed) ? 1 : 0;
    g_rd_days = (g_rd_token[0] && days > 0) ? days : 0;
    snprintf(g_rd_user, sizeof(g_rd_user), "%s", (g_rd_token[0] && user) ? user : "");
    pthread_mutex_unlock(&g_lock);
}

int settings_rd_licensed(void)
{
    pthread_mutex_lock(&g_lock);
    int ok = g_rd_token[0] && g_rd_licensed;
    pthread_mutex_unlock(&g_lock);
    return ok;
}

int settings_ad_key(char *out, size_t n)
{
    pthread_mutex_lock(&g_lock);
    snprintf(out, n, "%s", g_ad_key);
    int have = g_ad_key[0] != 0;
    pthread_mutex_unlock(&g_lock);
    return have;
}

void settings_set_ad_key(const char *key)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_ad_key, sizeof(g_ad_key), "%s", key ? key : "");
    if (!g_ad_key[0]) {
        g_ad_default = 0;
        g_ad_licensed = 0;
        g_ad_days = 0;
        g_ad_user[0] = 0;
    }
    save_locked();
    int have = g_ad_key[0] != 0;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: AllDebrid key %s", have ? "saved" : "removed");
}

int settings_ad_default(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_ad_key[0] && g_ad_default;
    pthread_mutex_unlock(&g_lock);
    return on;
}

void settings_set_ad_default(int on)
{
    pthread_mutex_lock(&g_lock);
    g_ad_default = (on && g_ad_key[0]) ? 1 : 0;
    save_locked();
    int saved = g_ad_default;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: AllDebrid default %s", saved ? "on" : "off");
}

void settings_set_ad_license(int licensed, int days, const char *user)
{
    pthread_mutex_lock(&g_lock);
    g_ad_licensed = (g_ad_key[0] && licensed) ? 1 : 0;
    g_ad_days = (g_ad_key[0] && days > 0) ? days : 0;
    snprintf(g_ad_user, sizeof(g_ad_user), "%s", (g_ad_key[0] && user) ? user : "");
    pthread_mutex_unlock(&g_lock);
}

int settings_ad_licensed(void)
{
    pthread_mutex_lock(&g_lock);
    int ok = g_ad_key[0] && g_ad_licensed;
    pthread_mutex_unlock(&g_lock);
    return ok;
}

int settings_history_days(void)
{
    pthread_mutex_lock(&g_lock);
    int d = g_history_days;
    pthread_mutex_unlock(&g_lock);
    return d;
}

void settings_set_history_days(int days)
{
    pthread_mutex_lock(&g_lock);
    g_history_days = clamp_days(days);
    save_locked();
    int saved = g_history_days;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: history retention = %d day(s)", saved);
}

int settings_torbox_default(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_key[0] && g_tb_default;
    pthread_mutex_unlock(&g_lock);
    return on;
}

void settings_set_torbox_default(int on)
{
    pthread_mutex_lock(&g_lock);
    g_tb_default = (on && g_key[0]) ? 1 : 0;
    save_locked();
    int saved = g_tb_default;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: TorBox default %s", saved ? "on" : "off");
}

int settings_pkg_auto_delete(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_pkg_auto_delete;
    pthread_mutex_unlock(&g_lock);
    return on;
}

int settings_pkg_auto_install(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_pkg_auto_install;
    pthread_mutex_unlock(&g_lock);
    return on;
}

int settings_arc_auto_extract(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_arc_auto_extract;
    pthread_mutex_unlock(&g_lock);
    return on;
}

int settings_arc_auto_delete(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_arc_auto_delete;
    pthread_mutex_unlock(&g_lock);
    return on;
}

void settings_set_pkg_auto_delete(int on)
{
    pthread_mutex_lock(&g_lock);
    g_pkg_auto_delete = on ? 1 : 0;
    save_locked();
    int saved = g_pkg_auto_delete;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: PKG auto-delete %s", saved ? "on" : "off");
}

void settings_set_pkg_auto_install(int on)
{
    pthread_mutex_lock(&g_lock);
    g_pkg_auto_install = on ? 1 : 0;
    save_locked();
    int saved = g_pkg_auto_install;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: PKG auto-install %s", saved ? "on" : "off");
}

void settings_set_arc_auto_extract(int on)
{
    pthread_mutex_lock(&g_lock);
    g_arc_auto_extract = on ? 1 : 0;
    save_locked();
    int saved = g_arc_auto_extract;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: archive auto-extract %s", saved ? "on" : "off");
}

void settings_set_arc_auto_delete(int on)
{
    pthread_mutex_lock(&g_lock);
    g_arc_auto_delete = on ? 1 : 0;
    save_locked();
    int saved = g_arc_auto_delete;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: archive auto-delete %s", saved ? "on" : "off");
}

int settings_pkg_stream_install(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_pkg_stream_install;
    pthread_mutex_unlock(&g_lock);
    return on;
}

void settings_set_pkg_stream_install(int on)
{
    pthread_mutex_lock(&g_lock);
    g_pkg_stream_install = on ? 1 : 0;
    save_locked();
    int saved = g_pkg_stream_install;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: PKG stream install %s", saved ? "on" : "off");
}

void settings_set_cd_debrid(int sec)
{
    pthread_mutex_lock(&g_lock);
    g_cd_debrid = clamp_cd(sec);
    save_locked();
    int saved = g_cd_debrid;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: countdown debrid = %ds", saved);
}

void settings_set_cd_mode(int sec)
{
    pthread_mutex_lock(&g_lock);
    g_cd_mode = clamp_cd(sec);
    save_locked();
    int saved = g_cd_mode;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: countdown install mode = %ds", saved);
}

void settings_set_cd_torrent(int sec)
{
    pthread_mutex_lock(&g_lock);
    g_cd_torrent = clamp_cd(sec);
    save_locked();
    int saved = g_cd_torrent;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: countdown torrent start = %ds", saved);
}

void settings_set_cd_action(int sec)
{
    pthread_mutex_lock(&g_lock);
    g_cd_action = clamp_cd(sec);
    save_locked();
    int saved = g_cd_action;
    pthread_mutex_unlock(&g_lock);
    log_line("settings: countdown post-action = %ds", saved);
}

int settings_support_due(int downloads, long long now)
{
    pthread_mutex_lock(&g_lock);
    int due = downloads >= SUPPORT_DOWNLOADS && now >= g_support_after;
    pthread_mutex_unlock(&g_lock);
    return due;
}

void settings_support_answered(int supported, long long now)
{
    pthread_mutex_lock(&g_lock);
    g_support_after = now + (supported ? SUPPORT_OPENED_S : SUPPORT_CLOSED_S);
    save_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("settings: support balloon %s, back in %d days", supported ? "opened" : "closed", supported ? 30 : 7);
}

void settings_json(jb_t *b)
{
    pthread_mutex_lock(&g_lock);
    jb_printf(b, "\"settings\":");
    body_locked(b, 0);
    pthread_mutex_unlock(&g_lock);
}

void settings_tb_cdn_order(char *out, size_t n)
{
    if (!out || n == 0) return;
    pthread_mutex_lock(&g_lock);
    snprintf(out, n, "%s", g_tb_cdn_order);
    pthread_mutex_unlock(&g_lock);
}

void settings_set_tb_cdn_order(const char *csv, const char *active)
{
    pthread_mutex_lock(&g_lock);
    if (csv) snprintf(g_tb_cdn_order, sizeof(g_tb_cdn_order), "%s", csv);
    if (active) snprintf(g_tb_cdn_active, sizeof(g_tb_cdn_active), "%s", active);
    save_locked();
    pthread_mutex_unlock(&g_lock);
}
