#include "alldebrid.h"
#include "easysetup.h"
#include "dl.h"
#include "exhistory.h"
#include "extract.h"
#include "fs.h"
#include "http.h"
#include "log.h"
#include "pkg.h"
#include "realdebrid.h"
#include "settings.h"
#include "stream.h"
#include "torbox.h"
#include "torrent.h"
#include "ui_text.h"
#include "util.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define ES_MAX_ITEMS 32
#define ES_FILE_MAX  (256 * 1024)
#define ES_TICK_MS   500

enum { ES_IDLE, ES_RUNNING, ES_PAUSED_ERR, ES_DONE };
static const char *const k_es_state[] = { "idle", "running", "paused_error", "done" };

enum {
    EI_PENDING,
    EI_DOWNLOADING,
    EI_EXTRACTING,
    EI_INSTALLING,
    EI_DONE,
    EI_PAUSED_ERR,
    EI_SKIPPED
};
static const char *const k_ei_state[] = {
    "pending", "downloading", "extracting", "installing", "done", "paused_error", "skipped"
};

typedef struct {
    char role[12];           /* "base", "update", "dlc" */
    char url[HTTP_URL_MAX];
    char password[256];      /* RAM only — never saved to disk or sent in API state */
    char name[256];
    char title_id[16];
    char version[24];
    char region[16];
    long long size;
    char provider[16];       /* "auto", "torbox", "realdebrid", "direct", "torrent" */
    int state;
    char error[192];
    int dl_id, tb_id, rd_id, ad_id, tor_id, used_stream;
    int tried_mask;          /* bitmask: 1=torbox, 2=realdebrid, 4=alldebrid */
    int prewarmed;           /* 0=no, 1=warming, 2=cached/ready, -1=checked */
    char file_path[FS_PATH_MAX];
    char pkg_path[FS_PATH_MAX];
    char extract_dir[FS_PATH_MAX];
    char extra_pkgs[EXHIST_PKGS][FS_PATH_MAX];
    int extra_n, extra_idx;
} es_item_t;

typedef struct {
    int state;
    int current;
    int n;
    int install_mode;        /* 0=auto/settings, 1=stream (1x), 2=disk (2x) */
    int connections;         /* 0=auto, 1..64=manual */
    char dir[FS_PATH_MAX];
    char provider[16];
    long long started_at;
    es_item_t items[ES_MAX_ITEMS];
} es_session_t;

typedef struct {
    long long session_id;
    int idx;
    char role[12];
    char prov[16];
    char url[HTTP_URL_MAX];
    char pw[256];
} es_prewarm_arg_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static es_session_t *g_es;
static char g_file[FS_PATH_MAX + 32];
static volatile int g_running;
static pthread_t g_thread;
static pthread_t g_pw_th;
static int g_pw_started;
static volatile int g_pw_done;

static int has_ext_ci(const char *s, const char *ext)
{
    if (!s || !ext) return 0;
    size_t sl = strlen(s), el = strlen(ext);
    return sl >= el && !strcasecmp(s + sl - el, ext);
}

static int is_archive_path(const char *s)
{
    return has_ext_ci(s, ".rar") || has_ext_ci(s, ".7z") || has_ext_ci(s, ".zip") ||
           has_ext_ci(s, ".tar") || has_ext_ci(s, ".tar.gz") || has_ext_ci(s, ".tar.xz") ||
           has_ext_ci(s, ".001");
}

static int is_pkg_path(const char *s)
{
    return has_ext_ci(s, ".pkg") || has_ext_ci(s, ".fpkg");
}

static void save_locked(void)
{
    if (!g_file[0] || !g_es) return;
    jb_t b;
    char tmp[FS_PATH_MAX + 40];
    jb_init(&b);
    jb_printf(&b, "{\"state\":\"%s\",\"current\":%d,\"install_mode\":\"%s\",\"connections\":%d,\"dir\":",
              k_es_state[g_es->state], g_es->current,
              g_es->install_mode == 1 ? "stream" : (g_es->install_mode == 2 ? "disk" : "auto"),
              g_es->connections);
    jb_str(&b, g_es->dir);
    jb_printf(&b, ",\"provider\":");
    jb_str(&b, g_es->provider);
    jb_printf(&b, ",\"started_at\":%lld,\"items\":[", g_es->started_at);
    for (int i = 0; i < g_es->n; i++) {
        const es_item_t *it = &g_es->items[i];
        jb_printf(&b, "%s{\"role\":", i ? "," : "");
        jb_str(&b, it->role);
        jb_printf(&b, ",\"url\":"); jb_str(&b, it->url);
        jb_printf(&b, ",\"name\":"); jb_str(&b, it->name);
        jb_printf(&b, ",\"title_id\":"); jb_str(&b, it->title_id);
        jb_printf(&b, ",\"version\":"); jb_str(&b, it->version);
        jb_printf(&b, ",\"region\":"); jb_str(&b, it->region);
        jb_printf(&b, ",\"size\":%lld,\"provider\":", it->size);
        jb_str(&b, it->provider);
        jb_printf(&b, ",\"state\":\"%s\",\"error\":", k_ei_state[it->state]);
        jb_str(&b, it->error);
        jb_printf(&b, ",\"dl_id\":%d,\"tb_id\":%d,\"rd_id\":%d,\"ad_id\":%d,\"tor_id\":%d,\"used_stream\":%s,\"file_path\":",
                  it->dl_id, it->tb_id, it->rd_id, it->ad_id, it->tor_id, it->used_stream ? "true" : "false");
        jb_str(&b, it->file_path);
        jb_printf(&b, ",\"pkg_path\":"); jb_str(&b, it->pkg_path);
        jb_printf(&b, "}");
    }
    jb_printf(&b, "]}\n");
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_file);
    FILE *f = b.failed ? NULL : fopen(tmp, "wb");
    int ok = f && fwrite(b.buf, 1, b.len, f) == b.len;
    if (f && fclose(f) != 0) ok = 0;
    if (ok && rename(tmp, g_file) != 0) ok = 0;
    if (!ok) log_line("easysetup: failed to save easysetup.json");
    jb_free(&b);
}

static void load_locked(void)
{
    if (!g_file[0] || !g_es) return;
    FILE *f = fopen(g_file, "rb");
    if (!f) return;
    char *s = calloc(1, ES_FILE_MAX);
    if (!s) { fclose(f); return; }
    size_t got = fread(s, 1, ES_FILE_MAX - 1, f);
    fclose(f);
    if (got == 0) { free(s); return; }

    char st[24] = "";
    json_str(s, "state", st, sizeof(st));
    g_es->state = ES_IDLE;
    for (int k = 0; k < 4; k++)
        if (!strcmp(st, k_es_state[k])) g_es->state = k;
    g_es->current = (int)json_num(s, "current", 0);
    char imode[16] = "";
    json_str(s, "install_mode", imode, sizeof(imode));
    g_es->install_mode = !strcmp(imode, "stream") ? 1 : (!strcmp(imode, "disk") ? 2 : 0);
    g_es->connections = (int)json_num(s, "connections", 0);
    if (g_es->connections < 0) g_es->connections = 0;
    if (g_es->connections > 64) g_es->connections = 64;
    json_str(s, "dir", g_es->dir, sizeof(g_es->dir));
    json_str(s, "provider", g_es->provider, sizeof(g_es->provider));
    g_es->started_at = json_num(s, "started_at", 0);

    const char *arr = json_get(s, "items"), *item, *p = arr;
    g_es->n = 0;
    while (p && g_es->n < ES_MAX_ITEMS && (p = json_next(p, &item)) != NULL) {
        es_item_t *it = &g_es->items[g_es->n++];
        memset(it, 0, sizeof(*it));
        json_str(item, "role", it->role, sizeof(it->role));
        json_str(item, "url", it->url, sizeof(it->url));
        json_str(item, "name", it->name, sizeof(it->name));
        json_str(item, "title_id", it->title_id, sizeof(it->title_id));
        json_str(item, "version", it->version, sizeof(it->version));
        json_str(item, "region", it->region, sizeof(it->region));
        it->size = json_num(item, "size", -1);
        json_str(item, "provider", it->provider, sizeof(it->provider));
        char ist[24] = "";
        json_str(item, "state", ist, sizeof(ist));
        it->state = EI_PENDING;
        for (int k = 0; k <= EI_SKIPPED; k++)
            if (!strcmp(ist, k_ei_state[k])) it->state = k;
        json_str(item, "error", it->error, sizeof(it->error));
        it->dl_id = (int)json_num(item, "dl_id", 0);
        it->tb_id = (int)json_num(item, "tb_id", 0);
        it->rd_id = (int)json_num(item, "rd_id", 0);
        it->ad_id = (int)json_num(item, "ad_id", 0);
        it->tor_id = (int)json_num(item, "tor_id", 0);
        it->used_stream = json_bool(item, "used_stream", 0);
        json_str(item, "file_path", it->file_path, sizeof(it->file_path));
        json_str(item, "pkg_path", it->pkg_path, sizeof(it->pkg_path));

        /* Any in-flight item from before restart pauses safely so user clicks Resume without losing done items.
         * Keep used_stream=1 so Retry can resume a paused direct streaming install from its saved offset. */
        if (it->state == EI_DOWNLOADING || it->state == EI_EXTRACTING || it->state == EI_INSTALLING) {
            int keep_stream = (it->state == EI_DOWNLOADING && it->used_stream);
            it->state = EI_PAUSED_ERR;
            it->dl_id = it->tb_id = it->rd_id = it->ad_id = it->tor_id = 0;
            it->used_stream = keep_stream;
            snprintf(it->error, sizeof(it->error), "Interrupted before finishing — click Resume to continue");
            g_es->state = ES_PAUSED_ERR;
        }
    }
    if (g_es->state == ES_RUNNING && g_es->n > 0) g_es->state = ES_PAUSED_ERR;
    free(s);
    if (g_es->n > 0) log_line("easysetup: restored %d item(s), state=%s", g_es->n, k_es_state[g_es->state]);
}

static void pause_err_locked(es_item_t *it, const char *msg)
{
    it->state = EI_PAUSED_ERR;
    snprintf(it->error, sizeof(it->error), "%s", msg && msg[0] ? msg : "unknown error");
    g_es->state = ES_PAUSED_ERR;
    save_locked();
    log_line("easysetup: paused on %s (%s): %s", it->role, it->name[0] ? it->name : "item", it->error);
    notify_ps5(ui_text(UI_ES_PAUSED), it->role, it->error);
}

static int is_hoster_url(const char *url)
{
    static const char *const k_h[] = {
        "1fichier.com", "rapidgator.net", "rg.to", "mega.nz", "katfile.com",
        "nitroflare.com", "turbobit.net", "ddownload.com", "hexupload.net",
        "usersdrive.com", "clicknupload.", "vikingfile.com", "vik1ngf1le.",
        "filekeeper.net", "mocha.my", "gofile.io", "buzzheavier.com", "bzzhr."
    };
    for (size_t i = 0; i < sizeof(k_h) / sizeof(k_h[0]); i++)
        if (strstr(url, k_h[i])) return 1;
    return 0;
}

static void choose_provider(const char *pref, const char *url, char *out, size_t n)
{
    int is_mag = !strncasecmp(url, "magnet:?", 8);
    int tb = settings_torbox_licensed();
    int rd = settings_rd_licensed();
    int ad = settings_ad_licensed();
    if (pref && strcmp(pref, "auto") != 0 && pref[0]) {
        if (!strcmp(pref, "torbox") && tb) { snprintf(out, n, "torbox"); return; }
        if (!strcmp(pref, "realdebrid") && rd) { snprintf(out, n, "realdebrid"); return; }
        if (!strcmp(pref, "alldebrid") && ad) { snprintf(out, n, "alldebrid"); return; }
        if (!strcmp(pref, "direct") && !is_mag) { snprintf(out, n, "direct"); return; }
    }
    if (is_mag) {
        if (tb && settings_torbox_default()) snprintf(out, n, "torbox");
        else if (rd && settings_rd_default()) snprintf(out, n, "realdebrid");
        else if (ad && settings_ad_default()) snprintf(out, n, "alldebrid");
        else if (tb) snprintf(out, n, "torbox");
        else if (rd) snprintf(out, n, "realdebrid");
        else if (ad) snprintf(out, n, "alldebrid");
        else snprintf(out, n, "torrent");
        return;
    }
    if (is_hoster_url(url)) {
        if (tb && settings_torbox_default()) snprintf(out, n, "torbox");
        else if (rd && settings_rd_default()) snprintf(out, n, "realdebrid");
        else if (ad && settings_ad_default()) snprintf(out, n, "alldebrid");
        else if (tb) snprintf(out, n, "torbox");
        else if (rd) snprintf(out, n, "realdebrid");
        else if (ad) snprintf(out, n, "alldebrid");
        else snprintf(out, n, "direct");
        return;
    }
    snprintf(out, n, "direct");
}

static void start_item(int idx)
{
    char *url = malloc(HTTP_URL_MAX);
    char pw[256] = "", dir[FS_PATH_MAX] = "", name[256] = "", prov_pref[16] = "", prov[16] = "";
    char err[192] = "";
    long long known_size = -1;
    if (!url) return;

    int imode = 0;
    pthread_mutex_lock(&g_lock);
    if (!g_es || g_es->state != ES_RUNNING || idx < 0 || idx >= g_es->n) {
        pthread_mutex_unlock(&g_lock);
        free(url);
        return;
    }
    es_item_t *it = &g_es->items[idx];
    snprintf(url, HTTP_URL_MAX, "%s", it->url);
    snprintf(pw, sizeof(pw), "%s", it->password);
    snprintf(dir, sizeof(dir), "%s", g_es->dir);
    snprintf(name, sizeof(name), "%s", it->name);
    snprintf(prov_pref, sizeof(prov_pref), "%s", it->provider[0] ? it->provider : g_es->provider);
    known_size = it->size;
    imode = g_es->install_mode;
    int es_conns = g_es->connections;
    it->dl_id = it->tb_id = it->rd_id = it->ad_id = it->tor_id = it->used_stream = 0;
    it->file_path[0] = it->pkg_path[0] = it->error[0] = 0;
    pthread_mutex_unlock(&g_lock);

    choose_provider(prov_pref, url, prov, sizeof(prov));
    int stream_mode = imode == 1 ? 1 : (imode == 2 ? 0 : -1);
    int want_stream = imode == 1 ? 1 : (imode == 2 ? 0 : settings_pkg_stream_install());
    int dl_conns = es_conns > 0 ? es_conns : DL_CONNS_AUTO;
    stream_remember_last_link(url, pw);
    int started = 0, dl_id = 0, tb_id = 0, rd_id = 0, ad_id = 0, tor_id = 0, used_stream = 0;

    if (!strcmp(prov, "torbox")) {
        tb_id = tb_add_managed(url, dir, dl_conns, pw, stream_mode, err, sizeof(err));
        started = tb_id > 0;
    } else if (!strcmp(prov, "realdebrid")) {
        rd_id = rd_add_managed(url, dir, dl_conns, pw, stream_mode, err, sizeof(err));
        started = rd_id > 0;
    } else if (!strcmp(prov, "alldebrid")) {
        ad_id = ad_add_managed(url, dir, dl_conns, pw, stream_mode, err, sizeof(err));
        started = ad_id > 0;
    } else if (!strcmp(prov, "torrent")) {
        tor_id = tor_add_link(url, dir, err, sizeof(err));
        if (tor_id > 0) {
            snprintf(err, sizeof(err), "Magnet added to Torrents tab — select files there, then press Skip to continue");
            started = 0;
        }
    } else {
        char url_name[256] = "";
        http_url_name(url, url_name, sizeof(url_name));
        const char *chk_name = name[0] ? name : url_name;
        if (want_stream && stream_is_pkg_name(chk_name) && !stream_is_active()) {
            if (stream_start(url, dir, chk_name, known_size, es_conns, err, sizeof(err))) {
                used_stream = 1;
                started = 1;
            }
        }
        if (!started) {
            err[0] = 0;
            dl_id = dl_add_sized(url, dir, name[0] ? name : "", known_size, dl_conns, 1, NULL, err, sizeof(err));
            if (dl_id > 0) {
                dl_set_origin(dl_id, url, "direct");
                dl_set_managed(dl_id, 1);
                started = 1;
            }
        }
    }

    memset(pw, 0, sizeof(pw));
    free(url);

    pthread_mutex_lock(&g_lock);
    if (!g_es || g_es->state != ES_RUNNING || idx >= g_es->n) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    it = &g_es->items[idx];
    snprintf(it->provider, sizeof(it->provider), "%s", prov);
    if (!strcmp(prov, "torbox")) it->tried_mask |= 1;
    else if (!strcmp(prov, "realdebrid")) it->tried_mask |= 2;
    else if (!strcmp(prov, "alldebrid")) it->tried_mask |= 4;
    if (!started) {
        pause_err_locked(it, err[0] ? err : "could not start item download");
    } else {
        it->dl_id = dl_id;
        it->tb_id = tb_id;
        it->rd_id = rd_id;
        it->ad_id = ad_id;
        it->tor_id = tor_id;
        it->used_stream = used_stream;
        it->state = EI_DOWNLOADING;
        g_es->current = idx;
        save_locked();
        log_line("easysetup: started item %d (%s) via %s (dl=%d tb=%d rd=%d ad=%d stream=%d)",
                 idx, it->role, prov, dl_id, tb_id, rd_id, ad_id, used_stream);
    }
    pthread_mutex_unlock(&g_lock);
}

static int skip_if_dlc_installed(const char *pkg_path)
{
    pkg_info_t info;
    char err[160] = "";
    if (!pkg_path || !pkg_path[0]) return 0;
    if (!pkg_read(pkg_path, &info, err, sizeof(err))) return 0;
    if (!strcmp(info.kind, "dlc") && info.title_id[0] && info.content_id[0] &&
        pkg_is_content_installed(info.title_id, info.content_id)) {
        const char *base = strrchr(pkg_path, '/');
        base = base ? base + 1 : pkg_path;
        log_line("easysetup: skipping already-installed DLC %s (%s)", base, info.content_id);
        unlink(pkg_path);
        fs_tell_changed(pkg_path, NULL);
        notify_ps5(ui_text(UI_DLC_SKIPPED), info.name[0] ? info.name : base);
        return 1;
    }
    return 0;
}

static int try_failover_debrid_locked(es_item_t *it, int idx, const char *failed_prov)
{
    if (!it || !failed_prov) return 0;
    if (!strcmp(failed_prov, "torbox")) it->tried_mask |= 1;
    else if (!strcmp(failed_prov, "realdebrid")) it->tried_mask |= 2;
    else if (!strcmp(failed_prov, "alldebrid")) it->tried_mask |= 4;

    const char *next = NULL;
    if (!(it->tried_mask & 2) && settings_rd_licensed()) next = "realdebrid";
    else if (!(it->tried_mask & 1) && settings_torbox_licensed()) next = "torbox";
    else if (!(it->tried_mask & 4) && settings_ad_licensed()) next = "alldebrid";
    if (!next) return 0;

    log_line("easysetup: auto-failover item %d (%s) from %s -> %s", idx, it->role, failed_prov, next);
    snprintf(it->provider, sizeof(it->provider), "%s", next);
    it->dl_id = it->tb_id = it->rd_id = it->ad_id = it->tor_id = it->used_stream = 0;
    it->error[0] = 0;
    it->state = EI_PENDING;
    save_locked();
    return 1;
}

static void *prewarm_worker(void *arg)
{
    es_prewarm_arg_t *pa = arg;
    char *out_url = calloc(1, HTTP_URL_MAX);
    char perr[192] = "";
    long long sz = 0;
    int ok = 0;
    if (out_url && (!strncasecmp(pa->url, "http://", 7) || !strncasecmp(pa->url, "https://", 8))) {
        if (!strcmp(pa->prov, "torbox"))
            ok = tb_resolve_direct(pa->url, pa->pw, out_url, HTTP_URL_MAX, &sz, perr, sizeof(perr));
        else if (!strcmp(pa->prov, "realdebrid"))
            ok = rd_resolve_direct(pa->url, pa->pw, out_url, HTTP_URL_MAX, &sz, perr, sizeof(perr));
        else if (!strcmp(pa->prov, "alldebrid"))
            ok = ad_resolve_direct(pa->url, pa->pw, out_url, HTTP_URL_MAX, &sz, perr, sizeof(perr));
    }
    pthread_mutex_lock(&g_lock);
    if (g_es && g_es->started_at == pa->session_id && pa->idx >= 0 && pa->idx < g_es->n) {
        g_es->items[pa->idx].prewarmed = ok ? 2 : -1;
        if (ok && sz > 0 && g_es->items[pa->idx].size <= 0)
            g_es->items[pa->idx].size = sz;
    }
    pthread_mutex_unlock(&g_lock);
    log_line("easysetup: pre-cache item %d (%s) on %s: %s",
             pa->idx, pa->role, pa->prov, ok ? "cached/ready" : (perr[0] ? perr : "queued in cloud"));
    memset(pa->pw, 0, sizeof(pa->pw));
    free(out_url);
    free(pa);
    __atomic_store_n(&g_pw_done, 1, __ATOMIC_RELEASE);
    return NULL;
}

static void maybe_prewarm_next(int cur_idx)
{
    if (g_pw_started) {
        if (!__atomic_load_n(&g_pw_done, __ATOMIC_ACQUIRE)) return;
        pthread_join(g_pw_th, NULL);
        g_pw_started = 0;
        __atomic_store_n(&g_pw_done, 0, __ATOMIC_RELEASE);
    }
    es_prewarm_arg_t *pa = NULL;
    pthread_mutex_lock(&g_lock);
    if (g_es && g_es->state == ES_RUNNING) {
        for (int k = cur_idx + 1; k < g_es->n; k++) {
            es_item_t *nx = &g_es->items[k];
            if (nx->state != EI_PENDING || nx->prewarmed != 0) continue;
            if (strncasecmp(nx->url, "http://", 7) != 0 && strncasecmp(nx->url, "https://", 8) != 0) {
                nx->prewarmed = -1;
                continue;
            }
            char chosen[16] = "";
            choose_provider(nx->provider[0] ? nx->provider : g_es->provider, nx->url, chosen, sizeof(chosen));
            if (strcmp(chosen, "torbox") != 0 && strcmp(chosen, "realdebrid") != 0 && strcmp(chosen, "alldebrid") != 0) {
                nx->prewarmed = -1;
                continue;
            }
            pa = calloc(1, sizeof(*pa));
            if (pa) {
                pa->session_id = g_es->started_at;
                pa->idx = k;
                snprintf(pa->role, sizeof(pa->role), "%s", nx->role);
                snprintf(pa->prov, sizeof(pa->prov), "%s", chosen);
                snprintf(pa->url, sizeof(pa->url), "%s", nx->url);
                snprintf(pa->pw, sizeof(pa->pw), "%s", nx->password);
                nx->prewarmed = 1;
            }
            break;
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (pa) {
        __atomic_store_n(&g_pw_done, 0, __ATOMIC_RELEASE);
        if (thread_start(&g_pw_th, prewarm_worker, pa, "es_prewarm")) {
            g_pw_started = 1;
        } else {
            memset(pa->pw, 0, sizeof(pa->pw));
            free(pa);
        }
    }
}

static void tick(void)
{
    int idx = -1, state = EI_PENDING;
    int dl_id = 0, tb_id = 0, rd_id = 0, ad_id = 0, used_stream = 0;
    char dir[FS_PATH_MAX] = "", file_path[FS_PATH_MAX] = "", pkg_path[FS_PATH_MAX] = "", pw[256] = "";

    pthread_mutex_lock(&g_lock);
    if (!g_es || g_es->state != ES_RUNNING) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    for (int i = 0; i < g_es->n; i++) {
        if (g_es->items[i].state != EI_DONE && g_es->items[i].state != EI_SKIPPED) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        g_es->state = ES_DONE;
        g_es->current = g_es->n;
        save_locked();
        pthread_mutex_unlock(&g_lock);
        log_line("easysetup: all items finished!");
        notify_ps5("%s", ui_text(UI_ES_DONE));
        return;
    }
    es_item_t *it = &g_es->items[idx];
    g_es->current = idx;
    state = it->state;
    dl_id = it->dl_id;
    tb_id = it->tb_id;
    rd_id = it->rd_id;
    ad_id = it->ad_id;
    used_stream = it->used_stream;
    snprintf(dir, sizeof(dir), "%s", g_es->dir);
    snprintf(file_path, sizeof(file_path), "%s", it->file_path);
    snprintf(pkg_path, sizeof(pkg_path), "%s", it->pkg_path);
    snprintf(pw, sizeof(pw), "%s", it->password);
    pthread_mutex_unlock(&g_lock);

    if (state == EI_PENDING) {
        start_item(idx);
        memset(pw, 0, sizeof(pw));
        return;
    }

    char st[32] = "", err[192] = "", out_path[FS_PATH_MAX] = "";

    if (state == EI_DOWNLOADING) {
        if (used_stream || dl_id > 0) maybe_prewarm_next(idx);
        /* 1. Follow Debrid job if waiting on TorBox/Real-Debrid */
        if (tb_id > 0 && dl_id == 0 && !used_stream) {
            int new_dl = 0, new_st = 0;
            if (tb_get_status(tb_id, st, sizeof(st), &new_dl, &new_st, err, sizeof(err))) {
                if (!strcmp(st, "failed")) {
                    pthread_mutex_lock(&g_lock);
                    if (g_es && idx < g_es->n) {
                        if (!try_failover_debrid_locked(&g_es->items[idx], idx, "torbox"))
                            pause_err_locked(&g_es->items[idx], err[0] ? err : "TorBox failed");
                    }
                    pthread_mutex_unlock(&g_lock);
                    memset(pw, 0, sizeof(pw));
                    return;
                }
                if (!strcmp(st, "handed_off")) {
                    pthread_mutex_lock(&g_lock);
                    if (g_es && idx < g_es->n) {
                        g_es->items[idx].dl_id = new_dl;
                        g_es->items[idx].used_stream = new_st;
                        save_locked();
                    }
                    pthread_mutex_unlock(&g_lock);
                }
            }
            memset(pw, 0, sizeof(pw));
            return;
        }
        if (rd_id > 0 && dl_id == 0 && !used_stream) {
            int new_dl = 0, new_st = 0;
            if (rd_get_status(rd_id, st, sizeof(st), &new_dl, &new_st, err, sizeof(err))) {
                if (!strcmp(st, "failed")) {
                    pthread_mutex_lock(&g_lock);
                    if (g_es && idx < g_es->n) {
                        if (!try_failover_debrid_locked(&g_es->items[idx], idx, "realdebrid"))
                            pause_err_locked(&g_es->items[idx], err[0] ? err : "Real-Debrid failed");
                    }
                    pthread_mutex_unlock(&g_lock);
                    memset(pw, 0, sizeof(pw));
                    return;
                }
                if (!strcmp(st, "handed_off")) {
                    pthread_mutex_lock(&g_lock);
                    if (g_es && idx < g_es->n) {
                        g_es->items[idx].dl_id = new_dl;
                        g_es->items[idx].used_stream = new_st;
                        save_locked();
                    }
                    pthread_mutex_unlock(&g_lock);
                }
            }
            memset(pw, 0, sizeof(pw));
            return;
        }
        if (ad_id > 0 && dl_id == 0 && !used_stream) {
            int new_dl = 0, new_st = 0;
            if (ad_get_status(ad_id, st, sizeof(st), &new_dl, &new_st, err, sizeof(err))) {
                if (!strcmp(st, "failed")) {
                    pthread_mutex_lock(&g_lock);
                    if (g_es && idx < g_es->n) {
                        if (!try_failover_debrid_locked(&g_es->items[idx], idx, "alldebrid"))
                            pause_err_locked(&g_es->items[idx], err[0] ? err : "AllDebrid failed");
                    }
                    pthread_mutex_unlock(&g_lock);
                    memset(pw, 0, sizeof(pw));
                    return;
                }
                if (!strcmp(st, "handed_off")) {
                    pthread_mutex_lock(&g_lock);
                    if (g_es && idx < g_es->n) {
                        g_es->items[idx].dl_id = new_dl;
                        g_es->items[idx].used_stream = new_st;
                        save_locked();
                    }
                    pthread_mutex_unlock(&g_lock);
                }
            }
            memset(pw, 0, sizeof(pw));
            return;
        }

        /* 2. Direct streaming PKG install */
        if (used_stream) {
            if (stream_get_status(st, sizeof(st), err, sizeof(err))) {
                if (!strcmp(st, "done")) {
                    pthread_mutex_lock(&g_lock);
                    if (g_es && idx < g_es->n) {
                        g_es->items[idx].state = EI_DONE;
                        memset(g_es->items[idx].password, 0, sizeof(g_es->items[idx].password));
                        save_locked();
                    }
                    pthread_mutex_unlock(&g_lock);
                } else if (!strcmp(st, "failed") || !strcmp(st, "cancelled")) {
                    pthread_mutex_lock(&g_lock);
                    if (g_es && idx < g_es->n) pause_err_locked(&g_es->items[idx], err[0] ? err : "streaming install stopped");
                    pthread_mutex_unlock(&g_lock);
                }
            }
            memset(pw, 0, sizeof(pw));
            return;
        }

        /* 3. Regular disk download */
        if (dl_id > 0 && dl_get_status(dl_id, st, sizeof(st), out_path, sizeof(out_path), err, sizeof(err))) {
            if (!strcmp(st, "failed")) {
                pthread_mutex_lock(&g_lock);
                if (g_es && idx < g_es->n) pause_err_locked(&g_es->items[idx], err[0] ? err : "download failed");
                pthread_mutex_unlock(&g_lock);
            } else if (!strcmp(st, "done") && out_path[0]) {
                if (is_pkg_path(out_path)) {
                    pkg_info_t pi;
                    char pi_err[128] = "";
                    if (pkg_read(out_path, &pi, pi_err, sizeof(pi_err)) && pi.title_id[0]) {
                        char *orig_u = calloc(1, HTTP_URL_MAX);
                        long long sz = pi.size;
                        pthread_mutex_lock(&g_lock);
                        if (g_es && idx < g_es->n && orig_u) {
                            snprintf(orig_u, HTTP_URL_MAX, "%s", g_es->items[idx].url);
                            if (g_es->items[idx].size > 0) sz = g_es->items[idx].size;
                        }
                        pthread_mutex_unlock(&g_lock);
                        char cids[1][49];
                        snprintf(cids[0], sizeof(cids[0]), "%s", pi.content_id);
                        pkg_record_installed_link(orig_u ? orig_u : "", out_path, sz, pi.title_id, pi.kind, pi.version,
                                                  cids, pi.content_id[0] ? 1 : 0);
                        free(orig_u);
                    }
                    if (skip_if_dlc_installed(out_path)) {
                        pthread_mutex_lock(&g_lock);
                        if (g_es && idx < g_es->n) {
                            snprintf(g_es->items[idx].file_path, sizeof(g_es->items[idx].file_path), "%s", out_path);
                            g_es->items[idx].state = EI_SKIPPED;
                            snprintf(g_es->items[idx].error, sizeof(g_es->items[idx].error), "DLC already installed on PS5");
                            memset(g_es->items[idx].password, 0, sizeof(g_es->items[idx].password));
                            save_locked();
                        }
                        pthread_mutex_unlock(&g_lock);
                    } else if (pkg_install(out_path, 1, err, sizeof(err))) {
                        pthread_mutex_lock(&g_lock);
                        if (g_es && idx < g_es->n) {
                            snprintf(g_es->items[idx].file_path, sizeof(g_es->items[idx].file_path), "%s", out_path);
                            snprintf(g_es->items[idx].pkg_path, sizeof(g_es->items[idx].pkg_path), "%s", out_path);
                            g_es->items[idx].state = EI_INSTALLING;
                            save_locked();
                        }
                        pthread_mutex_unlock(&g_lock);
                    } else {
                        pthread_mutex_lock(&g_lock);
                        if (g_es && idx < g_es->n) pause_err_locked(&g_es->items[idx], err[0] ? err : "could not queue PKG install");
                        pthread_mutex_unlock(&g_lock);
                    }
                } else if (is_archive_path(out_path)) {
                    if (extract_start_managed(out_path, dir, pw, 1, 1, 1, err, sizeof(err))) {
                        pthread_mutex_lock(&g_lock);
                        if (g_es && idx < g_es->n) {
                            snprintf(g_es->items[idx].file_path, sizeof(g_es->items[idx].file_path), "%s", out_path);
                            g_es->items[idx].state = EI_EXTRACTING;
                            save_locked();
                        }
                        pthread_mutex_unlock(&g_lock);
                    } else {
                        pthread_mutex_lock(&g_lock);
                        if (g_es && idx < g_es->n) pause_err_locked(&g_es->items[idx], err[0] ? err : "could not start archive extraction");
                        pthread_mutex_unlock(&g_lock);
                    }
                } else {
                    pthread_mutex_lock(&g_lock);
                    if (g_es && idx < g_es->n) {
                        snprintf(g_es->items[idx].file_path, sizeof(g_es->items[idx].file_path), "%s", out_path);
                        g_es->items[idx].state = EI_DONE;
                        memset(g_es->items[idx].password, 0, sizeof(g_es->items[idx].password));
                        save_locked();
                    }
                    pthread_mutex_unlock(&g_lock);
                }
            }
        }
        memset(pw, 0, sizeof(pw));
        return;
    }

    if (state == EI_EXTRACTING) {
        if (!fs_job_running()) {
            int ok = 0, npkgs = 0;
            char out_dir[FS_PATH_MAX] = "";
            char (*pkgs)[FS_PATH_MAX] = calloc(EXHIST_PKGS, sizeof(*pkgs));
            if (pkgs && exhist_last_pkgs(file_path, &ok, out_dir, sizeof(out_dir), pkgs, EXHIST_PKGS, &npkgs, err, sizeof(err))) {
                if (!ok) {
                    pthread_mutex_lock(&g_lock);
                    if (g_es && idx < g_es->n) pause_err_locked(&g_es->items[idx], err[0] ? err : "extraction failed");
                    pthread_mutex_unlock(&g_lock);
                } else if (npkgs > 0) {
                    /* Record original archive link -> extracted PKG/DLC content IDs for future pre-checks */
                    char rec_tid[16] = "", rec_kind[16] = "", rec_ver[24] = "";
                    long long orig_sz = 0;
                    char rec_cids[EXHIST_PKGS][49];
                    int rec_nc = 0;
                    for (int k = 0; k < npkgs && k < EXHIST_PKGS; k++) {
                        pkg_info_t pi;
                        char pe[128] = "";
                        if (!pkg_read(pkgs[k], &pi, pe, sizeof(pe))) continue;
                        if (!rec_tid[0] && pi.title_id[0]) snprintf(rec_tid, sizeof(rec_tid), "%s", pi.title_id);
                        if (!rec_kind[0] && pi.kind[0]) snprintf(rec_kind, sizeof(rec_kind), "%s", pi.kind);
                        if (!rec_ver[0] && pi.version[0]) snprintf(rec_ver, sizeof(rec_ver), "%s", pi.version);
                        if (pi.content_id[0]) snprintf(rec_cids[rec_nc++], sizeof(rec_cids[0]), "%s", pi.content_id);
                    }
                    if (rec_tid[0]) {
                        char *orig_u = calloc(1, HTTP_URL_MAX);
                        pthread_mutex_lock(&g_lock);
                        if (g_es && idx < g_es->n && orig_u) {
                            snprintf(orig_u, HTTP_URL_MAX, "%s", g_es->items[idx].url);
                            orig_sz = g_es->items[idx].size;
                        }
                        pthread_mutex_unlock(&g_lock);
                        pkg_record_installed_link(orig_u ? orig_u : "", file_path, orig_sz, rec_tid, rec_kind, rec_ver, rec_cids, rec_nc);
                        free(orig_u);
                    }
                    int kept = 0;
                    char (*keep_pkgs)[FS_PATH_MAX] = calloc(EXHIST_PKGS, sizeof(*keep_pkgs));
                    if (keep_pkgs) {
                        for (int k = 0; k < npkgs; k++) {
                            if (!skip_if_dlc_installed(pkgs[k]))
                                snprintf(keep_pkgs[kept++], FS_PATH_MAX, "%s", pkgs[k]);
                        }
                    }
                    if (kept == 0 && keep_pkgs) {
                        if (out_dir[0] && strcmp(out_dir, dir) != 0) rmdir(out_dir);
                        pthread_mutex_lock(&g_lock);
                        if (g_es && idx < g_es->n) {
                            g_es->items[idx].state = EI_SKIPPED;
                            snprintf(g_es->items[idx].error, sizeof(g_es->items[idx].error), "DLC already installed on PS5");
                            memset(g_es->items[idx].password, 0, sizeof(g_es->items[idx].password));
                            save_locked();
                        }
                        pthread_mutex_unlock(&g_lock);
                    } else if (keep_pkgs && pkg_install(keep_pkgs[0], 1, err, sizeof(err))) {
                        pthread_mutex_lock(&g_lock);
                        if (g_es && idx < g_es->n) {
                            es_item_t *cur = &g_es->items[idx];
                            snprintf(cur->extract_dir, sizeof(cur->extract_dir), "%s", out_dir);
                            cur->extra_n = kept;
                            cur->extra_idx = 0;
                            for (int k = 0; k < kept; k++) snprintf(cur->extra_pkgs[k], FS_PATH_MAX, "%s", keep_pkgs[k]);
                            snprintf(cur->pkg_path, sizeof(cur->pkg_path), "%s", keep_pkgs[0]);
                            cur->state = EI_INSTALLING;
                            save_locked();
                        }
                        pthread_mutex_unlock(&g_lock);
                        log_line("easysetup: archive extracted %d PKG(s), installing 1/%d (delete_after=1)", kept, kept);
                    } else {
                        pthread_mutex_lock(&g_lock);
                        if (g_es && idx < g_es->n) pause_err_locked(&g_es->items[idx], err[0] ? err : "could not install extracted PKG");
                        pthread_mutex_unlock(&g_lock);
                    }
                    free(keep_pkgs);
                } else {
                    pthread_mutex_lock(&g_lock);
                    if (g_es && idx < g_es->n) {
                        g_es->items[idx].state = EI_DONE;
                        memset(g_es->items[idx].password, 0, sizeof(g_es->items[idx].password));
                        save_locked();
                    }
                    pthread_mutex_unlock(&g_lock);
                }
            }
            free(pkgs);
        }
        memset(pw, 0, sizeof(pw));
        return;
    }

    if (state == EI_INSTALLING) {
        if (pkg_install_status(pkg_path, st, sizeof(st), err, sizeof(err))) {
            if (!strcmp(st, "done")) {
                char next_pkg[FS_PATH_MAX] = "", clean_dir[FS_PATH_MAX] = "";
                char (*rem)[FS_PATH_MAX] = calloc(EXHIST_PKGS, sizeof(*rem));
                int rem_n = 0, base_idx = 0, total_n = 0, next_idx = -1;
                pthread_mutex_lock(&g_lock);
                if (g_es && idx < g_es->n) {
                    es_item_t *cur = &g_es->items[idx];
                    if (cur->extra_n > 0 && cur->extra_idx + 1 < cur->extra_n && rem) {
                        base_idx = cur->extra_idx + 1;
                        total_n = cur->extra_n;
                        for (int k = base_idx; k < total_n; k++)
                            snprintf(rem[rem_n++], FS_PATH_MAX, "%s", cur->extra_pkgs[k]);
                    }
                }
                pthread_mutex_unlock(&g_lock);

                for (int k = 0; k < rem_n; k++) {
                    if (!skip_if_dlc_installed(rem[k])) {
                        next_idx = base_idx + k;
                        snprintf(next_pkg, sizeof(next_pkg), "%s", rem[k]);
                        break;
                    }
                }
                free(rem);

                pthread_mutex_lock(&g_lock);
                if (g_es && idx < g_es->n) {
                    es_item_t *cur = &g_es->items[idx];
                    if (next_pkg[0] && next_idx >= 0) {
                        cur->extra_idx = next_idx;
                    } else {
                        if (cur->extract_dir[0] && strcmp(cur->extract_dir, g_es->dir) != 0)
                            snprintf(clean_dir, sizeof(clean_dir), "%s", cur->extract_dir);
                        cur->extract_dir[0] = 0;
                        cur->extra_n = 0;
                        cur->extra_idx = 0;
                        cur->state = EI_DONE;
                        memset(cur->password, 0, sizeof(cur->password));
                        save_locked();
                    }
                }
                pthread_mutex_unlock(&g_lock);
                if (next_pkg[0]) {
                    if (pkg_install(next_pkg, 1, err, sizeof(err))) {
                        pthread_mutex_lock(&g_lock);
                        if (g_es && idx < g_es->n) {
                            snprintf(g_es->items[idx].pkg_path, sizeof(g_es->items[idx].pkg_path), "%s", next_pkg);
                            save_locked();
                        }
                        pthread_mutex_unlock(&g_lock);
                        log_line("easysetup: installing extracted PKG %d/%d (delete_after=1)", next_idx + 1, total_n);
                    } else {
                        pthread_mutex_lock(&g_lock);
                        if (g_es && idx < g_es->n) pause_err_locked(&g_es->items[idx], err[0] ? err : "could not install next extracted PKG");
                        pthread_mutex_unlock(&g_lock);
                    }
                } else if (clean_dir[0]) {
                    if (rmdir(clean_dir) == 0) log_line("easysetup: removed empty extraction folder %s", clean_dir);
                }
            } else if (!strcmp(st, "failed") || !strcmp(st, "unknown")) {
                pthread_mutex_lock(&g_lock);
                if (g_es && idx < g_es->n) pause_err_locked(&g_es->items[idx], err[0] ? err : "PKG installation failed");
                pthread_mutex_unlock(&g_lock);
            }
        }
        memset(pw, 0, sizeof(pw));
        return;
    }
    memset(pw, 0, sizeof(pw));
}

static void *worker_main(void *arg)
{
    (void)arg;
    while (g_running) {
        tick();
        sleep_ms(ES_TICK_MS);
    }
    return NULL;
}

int easysetup_init(const char *state_dir)
{
    pthread_mutex_lock(&g_lock);
    if (!g_es) g_es = calloc(1, sizeof(*g_es));
    snprintf(g_file, sizeof(g_file), "%s/easysetup.json", state_dir);
    if (g_es) load_locked();
    pthread_mutex_unlock(&g_lock);
    if (!g_es) return 0;
    g_running = 1;
    if (!thread_start(&g_thread, worker_main, NULL, "easysetup")) {
        g_running = 0;
        return 0;
    }
    return 1;
}

void easysetup_stop(void)
{
    if (!g_running) return;
    g_running = 0;
    pthread_join(g_thread, NULL);
    if (g_pw_started) {
        pthread_join(g_pw_th, NULL);
        g_pw_started = 0;
        __atomic_store_n(&g_pw_done, 0, __ATOMIC_RELEASE);
    }
    pthread_mutex_lock(&g_lock);
    if (g_es) save_locked();
    pthread_mutex_unlock(&g_lock);
}

static void cleanup_handles(int tb_id, int rd_id, int ad_id, int dl_id, int clear_stream, int force_dl_remove)
{
    if (tb_id > 0) tb_remove(tb_id);
    if (rd_id > 0) rd_remove(rd_id);
    if (ad_id > 0) ad_remove(ad_id);
    if (dl_id > 0) {
        char st[32] = "";
        if (dl_get_status(dl_id, st, sizeof(st), NULL, 0, NULL, 0)) {
            if (force_dl_remove ? strcmp(st, "done") != 0 : !strcmp(st, "failed"))
                dl_remove(dl_id);
        }
    }
    if (clear_stream) {
        char serr[64] = "";
        if (force_dl_remove) stream_cancel(serr, sizeof(serr));
        stream_clear(serr, sizeof(serr));
    }
}

int easysetup_start(const char *body, char *err, size_t errn)
{
    char dir[FS_PATH_MAX] = "", resolved[FS_PATH_MAX] = "", prov[16] = "auto", imode[16] = "";
    struct stat st;
    if (!json_str(body, "dir", dir, sizeof(dir)) || !fs_resolve(dir, resolved, sizeof(resolved)) ||
        stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode)) {
        snprintf(err, errn, "the folder is outside the allowed drives");
        return 0;
    }
    json_str(body, "provider", prov, sizeof(prov));
    json_str(body, "install_mode", imode, sizeof(imode));
    const char *arr = json_get(body, "items"), *item, *p = arr;
    if (!arr || *arr != '[') {
        snprintf(err, errn, "items array is required");
        return 0;
    }

    es_session_t *next = calloc(1, sizeof(*next));
    if (!next) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    snprintf(next->dir, sizeof(next->dir), "%s", resolved);
    snprintf(next->provider, sizeof(next->provider), "%s", prov[0] ? prov : "auto");
    next->install_mode = !strcmp(imode, "stream") ? 1 : (!strcmp(imode, "disk") ? 2 : 0);
    next->connections = (int)json_num(body, "connections", 0);
    if (next->connections < 0) next->connections = 0;
    if (next->connections > 64) next->connections = 64;
    next->state = ES_RUNNING;
    next->current = 0;
    next->started_at = now_ms() / 1000;

    while (p && next->n < ES_MAX_ITEMS && (p = json_next(p, &item)) != NULL) {
        es_item_t *it = &next->items[next->n];
        json_str(item, "url", it->url, sizeof(it->url));
        if (!it->url[0]) continue;
        json_str(item, "role", it->role, sizeof(it->role));
        if (!it->role[0]) snprintf(it->role, sizeof(it->role), next->n == 0 ? "base" : "dlc");
        json_str(item, "password", it->password, sizeof(it->password));
        json_str(item, "name", it->name, sizeof(it->name));
        json_str(item, "title_id", it->title_id, sizeof(it->title_id));
        json_str(item, "version", it->version, sizeof(it->version));
        json_str(item, "region", it->region, sizeof(it->region));
        it->size = json_num(item, "size", -1);
        snprintf(it->provider, sizeof(it->provider), "%s", next->provider);
        it->state = EI_PENDING;
        next->n++;
    }
    if (next->n == 0) {
        free(next);
        snprintf(err, errn, "at least one valid link is required");
        return 0;
    }

    int old_tb[ES_MAX_ITEMS], old_rd[ES_MAX_ITEMS], old_ad[ES_MAX_ITEMS], old_dl[ES_MAX_ITEMS], old_st[ES_MAX_ITEMS], old_n = 0;
    int count = next->n;
    pthread_mutex_lock(&g_lock);
    if (g_es) {
        old_n = g_es->n;
        for (int i = 0; i < old_n; i++) {
            old_tb[i] = g_es->items[i].tb_id;
            old_rd[i] = g_es->items[i].rd_id;
            old_ad[i] = g_es->items[i].ad_id;
            old_dl[i] = g_es->items[i].dl_id;
            old_st[i] = g_es->items[i].used_stream;
        }
        memcpy(g_es, next, sizeof(*g_es));
    }
    save_locked();
    pthread_mutex_unlock(&g_lock);
    free(next);
    for (int i = 0; i < old_n; i++)
        cleanup_handles(old_tb[i], old_rd[i], old_ad[i], old_dl[i], old_st[i], 0);
    log_line("easysetup: started queue with %d item(s) into %s", count, resolved);
    return 1;
}

int easysetup_retry(char *err, size_t errn)
{
    int tb_id = 0, rd_id = 0, ad_id = 0, dl_id = 0, used_stream = 0, idx = -1;
    pthread_mutex_lock(&g_lock);
    if (!g_es || g_es->n == 0) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "no Easy Setup queue");
        return 0;
    }
    if (g_es->state == ES_RUNNING) {
        pthread_mutex_unlock(&g_lock);
        return 1;
    }
    idx = g_es->current;
    if (idx < 0 || idx >= g_es->n || g_es->items[idx].state != EI_PAUSED_ERR) {
        idx = -1;
        for (int i = 0; i < g_es->n; i++)
            if (g_es->items[i].state == EI_PAUSED_ERR) { idx = i; break; }
    }
    if (idx < 0) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "no failed item to retry");
        return 0;
    }
    tb_id = g_es->items[idx].tb_id;
    rd_id = g_es->items[idx].rd_id;
    ad_id = g_es->items[idx].ad_id;
    dl_id = g_es->items[idx].dl_id;
    used_stream = g_es->items[idx].used_stream;
    pthread_mutex_unlock(&g_lock);

    /* If a direct stream is already running (e.g. user retried from stream card), re-attach instead of duplicating */
    if (used_stream && stream_is_active()) {
        pthread_mutex_lock(&g_lock);
        if (g_es && idx < g_es->n) {
            g_es->items[idx].state = EI_DOWNLOADING;
            g_es->items[idx].error[0] = 0;
            g_es->items[idx].tb_id = g_es->items[idx].rd_id = g_es->items[idx].ad_id = g_es->items[idx].dl_id = 0;
            g_es->items[idx].used_stream = 1;
            g_es->current = idx;
            g_es->state = ES_RUNNING;
            save_locked();
        }
        pthread_mutex_unlock(&g_lock);
        log_line("easysetup: re-attached to already running direct stream for item %d", idx);
        return 1;
    }

    /* If this item had a paused direct stream, resume it instead of restarting from byte 0 */
    if (used_stream) {
        char st[32] = "", rerr[192] = "";
        if (stream_get_status(st, sizeof(st), NULL, 0) && !strcmp(st, "paused")) {
            if (stream_resume(rerr, sizeof(rerr))) {
                pthread_mutex_lock(&g_lock);
                if (g_es && idx < g_es->n) {
                    g_es->items[idx].state = EI_DOWNLOADING;
                    g_es->items[idx].error[0] = 0;
                    g_es->items[idx].tb_id = g_es->items[idx].rd_id = g_es->items[idx].ad_id = g_es->items[idx].dl_id = 0;
                    g_es->current = idx;
                    g_es->state = ES_RUNNING;
                    save_locked();
                }
                pthread_mutex_unlock(&g_lock);
                cleanup_handles(tb_id, rd_id, ad_id, dl_id, 0, 0);
                log_line("easysetup: resumed paused direct stream for item %d", idx);
                return 1;
            }
            log_line("easysetup: stream resume failed (%s), restarting item %d", rerr, idx);
        }
    }

    cleanup_handles(tb_id, rd_id, ad_id, dl_id, used_stream, 0);

    pthread_mutex_lock(&g_lock);
    if (!g_es || idx >= g_es->n) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "queue state changed");
        return 0;
    }
    es_item_t *it = &g_es->items[idx];
    it->state = EI_PENDING;
    it->error[0] = 0;
    it->dl_id = it->tb_id = it->rd_id = it->ad_id = it->tor_id = it->used_stream = 0;
    g_es->current = idx;
    g_es->state = ES_RUNNING;
    save_locked();
    pthread_mutex_unlock(&g_lock);
    return 1;
}

int easysetup_resume(char *err, size_t errn)
{
    return easysetup_retry(err, errn);
}

int easysetup_replace(int index, const char *url, const char *password, char *err, size_t errn)
{
    if (!url || (strncmp(url, "http://", 7) && strncmp(url, "https://", 8) && strncasecmp(url, "magnet:?", 8))) {
        snprintf(err, errn, "link must start with http://, https:// or magnet:?");
        return 0;
    }
    int old_tb = 0, old_rd = 0, old_ad = 0, old_dl = 0, old_st = 0, idx = -1;
    char role[12] = "";
    pthread_mutex_lock(&g_lock);
    if (!g_es || g_es->n == 0) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "no Easy Setup queue");
        return 0;
    }
    idx = (index >= 0 && index < g_es->n) ? index : g_es->current;
    if (idx < 0 || idx >= g_es->n) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "invalid item index");
        return 0;
    }
    es_item_t *it = &g_es->items[idx];
    old_tb = it->tb_id;
    old_rd = it->rd_id;
    old_ad = it->ad_id;
    old_dl = it->dl_id;
    old_st = it->used_stream;
    snprintf(role, sizeof(role), "%s", it->role);
    snprintf(it->url, sizeof(it->url), "%s", url);
    if (password) snprintf(it->password, sizeof(it->password), "%s", password);
    else it->password[0] = 0;
    it->state = EI_PENDING;
    it->error[0] = 0;
    it->dl_id = it->tb_id = it->rd_id = it->ad_id = it->tor_id = it->used_stream = 0;
    it->file_path[0] = it->pkg_path[0] = 0;
    g_es->current = idx;
    g_es->state = ES_RUNNING;
    save_locked();
    pthread_mutex_unlock(&g_lock);
    cleanup_handles(old_tb, old_rd, old_ad, old_dl, old_st, 1);
    log_line("easysetup: replaced link for item %d (%s)", idx, role);
    return 1;
}

int easysetup_skip(char *err, size_t errn)
{
    int old_tb = 0, old_rd = 0, old_ad = 0, old_dl = 0, old_st = 0, idx = -1;
    char role[12] = "";
    pthread_mutex_lock(&g_lock);
    if (!g_es || g_es->n == 0) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "no Easy Setup queue");
        return 0;
    }
    idx = g_es->current;
    if (idx < 0 || idx >= g_es->n || g_es->items[idx].state != EI_PAUSED_ERR) {
        idx = -1;
        for (int i = 0; i < g_es->n; i++)
            if (g_es->items[i].state == EI_PAUSED_ERR) { idx = i; break; }
    }
    if (idx < 0) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "no paused item to skip");
        return 0;
    }
    es_item_t *it = &g_es->items[idx];
    old_tb = it->tb_id;
    old_rd = it->rd_id;
    old_ad = it->ad_id;
    old_dl = it->dl_id;
    old_st = it->used_stream;
    snprintf(role, sizeof(role), "%s", it->role);
    it->state = EI_SKIPPED;
    it->error[0] = 0;
    it->dl_id = it->tb_id = it->rd_id = it->ad_id = it->tor_id = it->used_stream = 0;
    memset(it->password, 0, sizeof(it->password));
    g_es->state = ES_RUNNING;
    save_locked();
    pthread_mutex_unlock(&g_lock);
    cleanup_handles(old_tb, old_rd, old_ad, old_dl, old_st, 1);
    log_line("easysetup: skipped item %d (%s)", idx, role);
    return 1;
}

int easysetup_switch_provider(const char *provider, char *err, size_t errn)
{
    if (!provider || (strcmp(provider, "torbox") != 0 && strcmp(provider, "realdebrid") != 0 &&
                      strcmp(provider, "alldebrid") != 0 && strcmp(provider, "direct") != 0)) {
        snprintf(err, errn, "provider must be torbox, realdebrid, alldebrid or direct");
        return 0;
    }
    if (!strcmp(provider, "torbox") && !settings_torbox_licensed()) {
        snprintf(err, errn, "TorBox is not connected with an active license");
        return 0;
    }
    if (!strcmp(provider, "realdebrid") && !settings_rd_licensed()) {
        snprintf(err, errn, "Real-Debrid is not connected with an active license");
        return 0;
    }
    if (!strcmp(provider, "alldebrid") && !settings_ad_licensed()) {
        snprintf(err, errn, "AllDebrid is not connected with an active license");
        return 0;
    }

    char *url = calloc(1, HTTP_URL_MAX);
    char pw[256] = "";
    if (!url) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    int idx = -1, item_state = EI_PENDING, used_stream = 0, dl_id = 0;
    int old_tb = 0, old_rd = 0, old_ad = 0;

    pthread_mutex_lock(&g_lock);
    if (!g_es || g_es->n == 0 || g_es->state == ES_IDLE || g_es->state == ES_DONE) {
        pthread_mutex_unlock(&g_lock);
        free(url);
        snprintf(err, errn, "no active or paused Easy Setup queue");
        return 0;
    }
    idx = g_es->current;
    if (idx < 0 || idx >= g_es->n || g_es->items[idx].state == EI_DONE || g_es->items[idx].state == EI_SKIPPED) {
        idx = -1;
        for (int i = 0; i < g_es->n; i++) {
            if (g_es->items[i].state != EI_DONE && g_es->items[i].state != EI_SKIPPED) { idx = i; break; }
        }
    }
    if (idx < 0) {
        pthread_mutex_unlock(&g_lock);
        free(url);
        snprintf(err, errn, "all items are already completed");
        return 0;
    }
    snprintf(g_es->provider, sizeof(g_es->provider), "%s", provider);
    for (int i = idx; i < g_es->n; i++) {
        if (g_es->items[i].state == EI_PENDING) {
            snprintf(g_es->items[i].provider, sizeof(g_es->items[i].provider), "%s", provider);
            g_es->items[i].prewarmed = 0;
        }
    }
    es_item_t *it = &g_es->items[idx];
    item_state = it->state;
    used_stream = it->used_stream;
    dl_id = it->dl_id;
    old_tb = it->tb_id;
    old_rd = it->rd_id;
    old_ad = it->ad_id;
    snprintf(url, HTTP_URL_MAX, "%s", it->url);
    snprintf(pw, sizeof(pw), "%s", it->password);
    pthread_mutex_unlock(&g_lock);

    if (item_state == EI_EXTRACTING || item_state == EI_INSTALLING) {
        /* Current item already finished downloading; future items now use the new provider */
        pthread_mutex_lock(&g_lock);
        if (g_es) save_locked();
        pthread_mutex_unlock(&g_lock);
        memset(pw, 0, sizeof(pw));
        free(url);
        log_line("easysetup: switched remaining queue provider to %s", provider);
        return 1;
    }

    if (used_stream) {
        if (!stream_switch_provider(provider, url, pw, err, errn)) {
            memset(pw, 0, sizeof(pw));
            free(url);
            return 0;
        }
        char st[32] = "", rerr[128] = "";
        if (stream_get_status(st, sizeof(st), NULL, 0) && !strcmp(st, "paused"))
            stream_resume(rerr, sizeof(rerr));
        pthread_mutex_lock(&g_lock);
        if (g_es && idx < g_es->n) {
            snprintf(g_es->items[idx].provider, sizeof(g_es->items[idx].provider), "%s", provider);
            g_es->items[idx].state = EI_DOWNLOADING;
            g_es->items[idx].error[0] = 0;
            g_es->state = ES_RUNNING;
            save_locked();
        }
        pthread_mutex_unlock(&g_lock);
        memset(pw, 0, sizeof(pw));
        free(url);
        log_line("easysetup: hot-swapped streaming item %d to %s", idx, provider);
        return 1;
    }

    if (dl_id > 0) {
        dl_pause(dl_id);
        if (!dl_switch_provider(dl_id, provider, url, pw, err, errn)) {
            dl_resume(dl_id);
            memset(pw, 0, sizeof(pw));
            free(url);
            return 0;
        }
        pthread_mutex_lock(&g_lock);
        if (g_es && idx < g_es->n) {
            snprintf(g_es->items[idx].provider, sizeof(g_es->items[idx].provider), "%s", provider);
            g_es->items[idx].state = EI_DOWNLOADING;
            g_es->items[idx].error[0] = 0;
            g_es->state = ES_RUNNING;
            save_locked();
        }
        pthread_mutex_unlock(&g_lock);
        memset(pw, 0, sizeof(pw));
        free(url);
        log_line("easysetup: switched disk download %d (item %d) to %s", dl_id, idx, provider);
        return 1;
    }

    cleanup_handles(old_tb, old_rd, old_ad, 0, 0, 0);
    pthread_mutex_lock(&g_lock);
    if (g_es && idx < g_es->n) {
        es_item_t *cur = &g_es->items[idx];
        snprintf(cur->provider, sizeof(cur->provider), "%s", provider);
        cur->tb_id = cur->rd_id = cur->ad_id = cur->dl_id = cur->used_stream = 0;
        cur->error[0] = 0;
        cur->state = EI_PENDING;
        g_es->current = idx;
        g_es->state = ES_RUNNING;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    memset(pw, 0, sizeof(pw));
    free(url);
    log_line("easysetup: restarted pending/cloud item %d on %s", idx, provider);
    return 1;
}

int easysetup_clear(char *err, size_t errn)
{
    int old_tb[ES_MAX_ITEMS], old_rd[ES_MAX_ITEMS], old_ad[ES_MAX_ITEMS], old_dl[ES_MAX_ITEMS], old_st[ES_MAX_ITEMS], old_n = 0;
    (void)err;
    (void)errn;
    pthread_mutex_lock(&g_lock);
    if (g_es) {
        old_n = g_es->n;
        for (int i = 0; i < old_n; i++) {
            old_tb[i] = g_es->items[i].tb_id;
            old_rd[i] = g_es->items[i].rd_id;
            old_ad[i] = g_es->items[i].ad_id;
            old_dl[i] = g_es->items[i].dl_id;
            old_st[i] = g_es->items[i].used_stream;
            memset(g_es->items[i].password, 0, sizeof(g_es->items[i].password));
        }
        memset(g_es, 0, sizeof(*g_es));
        g_es->state = ES_IDLE;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < old_n; i++)
        cleanup_handles(old_tb[i], old_rd[i], old_ad[i], old_dl[i], old_st[i], 1);
    return 1;
}

int easysetup_cancel_if_owned(int dl_id, int is_stream)
{
    int owned = 0;
    pthread_mutex_lock(&g_lock);
    if (g_es && (g_es->state == ES_RUNNING || g_es->state == ES_PAUSED_ERR)) {
        for (int i = 0; i < g_es->n; i++) {
            const es_item_t *it = &g_es->items[i];
            if (it->state == EI_DONE || it->state == EI_SKIPPED) continue;
            if (is_stream && it->used_stream) { owned = 1; break; }
            if (dl_id > 0 && it->dl_id == dl_id) { owned = 1; break; }
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (!owned) return 0;
    char err[64] = "";
    easysetup_clear(err, sizeof(err));
    log_line("easysetup: cancelled queue because user cancelled owned %s", is_stream ? "stream" : "download");
    return 1;
}

int easysetup_is_active(void)
{
    pthread_mutex_lock(&g_lock);
    int a = g_es && g_es->state == ES_RUNNING;
    pthread_mutex_unlock(&g_lock);
    return a;
}

void easysetup_json(jb_t *b)
{
    pthread_mutex_lock(&g_lock);
    if (!g_es || g_es->state == ES_IDLE || g_es->n == 0) {
        jb_printf(b, "\"easysetup\":null");
        pthread_mutex_unlock(&g_lock);
        return;
    }
    jb_printf(b, "\"easysetup\":{\"state\":\"%s\",\"current\":%d,\"install_mode\":\"%s\",\"dir\":",
              k_es_state[g_es->state], g_es->current,
              g_es->install_mode == 1 ? "stream" : (g_es->install_mode == 2 ? "disk" : "auto"));
    jb_str(b, g_es->dir);
    jb_printf(b, ",\"provider\":");
    jb_str(b, g_es->provider);
    jb_printf(b, ",\"items\":[");
    for (int i = 0; i < g_es->n; i++) {
        const es_item_t *it = &g_es->items[i];
        jb_printf(b, "%s{\"index\":%d,\"role\":", i ? "," : "", i);
        jb_str(b, it->role);
        jb_printf(b, ",\"name\":"); jb_str(b, it->name);
        jb_printf(b, ",\"title_id\":"); jb_str(b, it->title_id);
        jb_printf(b, ",\"version\":"); jb_str(b, it->version);
        jb_printf(b, ",\"region\":"); jb_str(b, it->region);
        jb_printf(b, ",\"size\":%lld,\"provider\":", it->size);
        jb_str(b, it->provider);
        jb_printf(b, ",\"state\":\"%s\",\"error\":", k_ei_state[it->state]);
        jb_str(b, it->error);
        jb_printf(b, ",\"dl_id\":%d,\"used_stream\":%s,\"prewarmed\":%s,\"prewarming\":%s}",
                  it->dl_id, it->used_stream ? "true" : "false",
                  it->prewarmed == 2 ? "true" : "false",
                  it->prewarmed == 1 ? "true" : "false");
    }
    jb_printf(b, "]}");
    pthread_mutex_unlock(&g_lock);
}
