#include "stream.h"
#include "parts.h"
#include "dl.h"
#include "fs.h"
#include "history.h"
#include "http.h"
#include "log.h"
#include "pkg.h"
#include "settings.h"
#include "torbox.h"
#include "alldebrid.h"
#include "realdebrid.h"
#include "ui_text.h"
#include "updates.h"
#include "util.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define RING_SLOTS      64
#define MIN_RING_SLOTS  16
#define RING_CHUNK      (4 * 1024 * 1024)
#define BATCH_CHUNKS_MAX 8
#define BATCH_CHUNKS    4       /* pieces to a request, once the install is under way */
#define MAX_WORKERS     32
#define AUTO_MAX_W      16
/* TorBox answered 429 about 35 s into a 17 GB package at 16 and again at 10 connections (30 December), when
 * every 4 MB was a request of its own. 6 has held since: more are tried one step at a time, and kept only
 * while they make it faster. */
#define TB_AUTO_START_W 6
#define TB_AUTO_MAX_W   12
#define TB_AUTO_STEP    2
#ifndef TUNE_MS
#define TUNE_SETTLE_MS  3000    /* new connections need a moment to get up to speed */
#define TUNE_MS         8000    /* then this long is measured */
#define TUNE_HOLD_MS    120000  /* after a step that did not help */
#endif
#define TUNE_GAIN       1.06
#define TURN_MS         1500    /* how long one piece of a longer request may take to come up */
#define AUTO_START_W    8
#define RD_AUTO_START_W 8
#define RD_AUTO_MAX_W   16
#define LIST_AUTO_W     8       /* Sony's servers, for an update */
#define AUTO_MIN_W      2
#define AUTO_STEP_MS    6000
#define HOL_URGENT_MS   1800
#define HOL_NEAR_MS     3200
#define HOL_REHEDGE_MS  3500
#define HOL_MAX_HEDGES  20      /* the PS5 gets nothing until this piece arrives, so keep trying */
#define SLOW_CHUNK_MS   4500
#define MAX_CLIENTS     12
#define MAX_TRIES       20
#define TB_REFRESH_MS   (7LL * 60 * 1000)
#define RD_REFRESH_MS   (20LL * 60 * 1000)
#define CDN_FAILOVER_COOLDOWN_MS 35000
#define CDN_STALL_MS    15000
#define STREAM_LIMIT_READ (64 * 1024)
#define PLAYABLE_MS     5000
#ifndef UPDATE_GIVE_UP_MS
#define UPDATE_GIVE_UP_MS 300000    /* an update the PS5 reads no more of, and does not finish */
#endif
#define UPDATE_HEAD     (16LL * 1024 * 1024)    /* less than this and it only looked at it */
#define POLL_INST_MS    1000
#define META_MAX_BYTES  (4 * 1024 * 1024)
#define META_CACHE_N    4
#define STATE_MAX       (64 * 1024)
#define META_CACHE_MAX  (256 * 1024)
#define CRC_MAX         (16 * 1024 * 1024)

enum { ST_NONE, ST_PROBING, ST_STREAMING, ST_PAUSED, ST_DONE, ST_FAILED, ST_CANCELLED };
static const char *const k_state[] = { "none", "probing", "streaming", "paused", "done", "failed", "cancelled" };

enum { SL_FREE, SL_FETCHING, SL_READY };

typedef struct {
    unsigned char *buf;
    int state;
    int hedges;
    long long hedge_ms;
    long long fetch_ms;
    long long base;     /* aligned file offset, -1 if unused */
    long long len;      /* valid bytes in slot (<= RING_CHUNK) */
    int refs;           /* client threads currently reading this slot */
} slot_t;

typedef struct {
    long long start, end;
    unsigned char *buf;
} meta_entry_t;

typedef struct {
    int used, fd, done;
    long long want_base;
    long long cur_base;
    long long end_base;
    pthread_t th;
    int started;
} client_t;

typedef struct {
    int stream_id, idx;
} worker_arg_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;

static int g_port, g_listen_fd = -1;
static char g_state_file[FS_PATH_MAX + 32];
static volatile int g_running;
static pthread_t g_accept_th;
static int g_accept_started;

static client_t g_clients[MAX_CLIENTS];

#define PACE_N 32
/* What had been read when, for the last half minute */
typedef struct { long long at[PACE_N], bytes[PACE_N]; int n; } pace_t;

static struct {
    int id, state, next_id;
    volatile int cancel;
    int pause_req;
    int resuming;
    int workers_n;
    char orig_url[HTTP_URL_MAX];
    char active_url[HTTP_URL_MAX];
    char raw_link[HTTP_URL_MAX];
    char raw_pw[256];
    http_opts_t opts;       /* what a browser sent with the link; never logged nor shown */
    char opts_site[512];    /* the only site its cookie and login go to */
    char dir[FS_PATH_MAX];
    char name[256];
    char content_id[49];
    int existed_before;         /* 1 if title was already installed before this stream started */
    parts_t *parts;             /* an update from Sony: where its parts are. NULL for everything else */
    char error[192];
    int can_fallback;
    long long size;
    long long read_cursor;      /* furthest sequential offset requested by PS5 installer */
    long long net_bytes;        /* bytes fetched from upstream into RAM ring */
    long long sent_bytes;       /* bytes delivered to PS5 installer over loopback */
    long long inst_bytes;       /* bytes reported by sceAppInstUtil */
    int req_logged;             /* count of Range requests logged for this stream */
    long long retries;
    long long started_ms;
    long long playable_ms;
    long long rate_limit_until;
    int rl_active;              /* the server refused us and has not answered since */
    long long rl_probe_ms;      /* when one worker went to ask again; the rest wait for it */
    long long last_refresh_ms;
    long long last_failover_ms;
    int failover_in_progress;
    int net_fail_streak;
    int sess_gen;
    char failed_cdns[128];
    int auto_conns;
    int target_workers;
    int auto_cap;
    int refused_429;
    long long auto_next_ms;
    long long auto_refused_mark;
    long long auto_wait_mark;
    double auto_prev_spd;
    /* TorBox: what the connections bring, and the number to go back to if more do not help */
    int tune_prev, tune_top;    /* tune_top: never more than this again, after a refusal */
    long long tune_t, tune_bytes, tune_hold_ms;
    int tune_measuring, tune_refused;
    double tune_base;
    long long rx_bytes;         /* as they come in; net_bytes counts whole pieces */
    long long last_step_down_ms;
    int active_workers;
    int alloc_buf_mb;
    char source_kind[24];
    char source_host[96];
    char source_origin[64];
    int source_chunks;
    int is_torrent, seeds, peers;
    long long cli_wait_ms, cli_send_ms;
    long long diag_last_ms, diag_wait_mark, diag_send_mark;
    char bottleneck[16];
    double speed, avg, eta_s;
    pace_t pace;
    double net_speed, write_speed;
    long long elapsed_s;
    long long spd_t, spd_bytes;
    long long net_spd_t, net_spd_bytes;
    long long wr_spd_t, wr_spd_bytes;
    slot_t slots[RING_SLOTS];
    int ring_n;
    meta_entry_t meta[META_CACHE_N];
    int meta_next;
    int has_ring;
    pthread_t coord_th;
    int coord_started;
} g_st;

static int g_worker_started[MAX_WORKERS];
static pthread_t g_worker_th[MAX_WORKERS];
static worker_arg_t g_wargs[MAX_WORKERS];
static char g_last_raw_link[HTTP_URL_MAX];
static char g_last_raw_pw[256];

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int extract_sentinel_raw_link(const char *url, char *out, size_t n)
{
    out[0] = 0;
    if (!url || (!strstr(url, "/relay_unrestrict?") && !strstr(url, "/relay_unlock?"))) return 0;
    const char *p = strstr(url, "link=");
    if (!p) return 0;
    p += 5;
    size_t o = 0;
    while (*p && *p != '&' && o + 1 < n) {
        if (*p == '%' && hex_nibble(p[1]) >= 0 && hex_nibble(p[2]) >= 0) {
            out[o++] = (char)((hex_nibble(p[1]) << 4) | hex_nibble(p[2]));
            p += 3;
        } else if (*p == '+') {
            out[o++] = ' ';
            p++;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = 0;
    return o > 8 && (!strncasecmp(out, "http://", 7) || !strncasecmp(out, "https://", 8));
}

static void url_encode_param(const char *src, char *dst, size_t n)
{
    static const char hx[] = "0123456789ABCDEF";
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)src; p && *p && o + 4 < n; p++) {
        unsigned char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            dst[o++] = (char)c;
        } else {
            dst[o++] = '%';
            dst[o++] = hx[(c >> 4) & 0xF];
            dst[o++] = hx[c & 0xF];
        }
    }
    if (n > 0) dst[o] = 0;
}

int stream_is_pkg_name(const char *name)
{
    if (!name || !name[0]) return 0;
    size_t len = strcspn(name, "?#");
    if (len >= 5 && !strncasecmp(name + len - 5, ".fpkg", 5)) return 1;
    if (len >= 4 && !strncasecmp(name + len - 4, ".pkg", 4)) return 1;
    return 0;
}

static void free_ring_locked(void)
{
    for (int i = 0; i < RING_SLOTS; i++) {
        free(g_st.slots[i].buf);
        g_st.slots[i].buf = NULL;
        g_st.slots[i].state = SL_FREE;
        g_st.slots[i].base = -1;
        g_st.slots[i].len = 0;
        g_st.slots[i].refs = 0;
    }
    for (int i = 0; i < META_CACHE_N; i++) {
        free(g_st.meta[i].buf);
        g_st.meta[i].buf = NULL;
        g_st.meta[i].start = -1;
        g_st.meta[i].end = -1;
    }
    g_st.meta_next = 0;
    g_st.ring_n = 0;
    g_st.has_ring = 0;
}

static const struct { const char *key; size_t at, size; } k_sopt[] = {
    { "cookie", offsetof(http_opts_t, cookie), sizeof(((http_opts_t *)0)->cookie) },
    { "auth", offsetof(http_opts_t, auth), sizeof(((http_opts_t *)0)->auth) },
    { "referer", offsetof(http_opts_t, referer), sizeof(((http_opts_t *)0)->referer) },
    { "agent", offsetof(http_opts_t, agent), sizeof(((http_opts_t *)0)->agent) },
};

static void clear_stream_file(void)
{
    if (g_state_file[0]) unlink(g_state_file);
}

static int is_torbox_source(const char *url);

static void save_stream_locked(void)
{
    if (!g_state_file[0] || !g_st.orig_url[0]) return;
    jb_t b;
    char tmp[FS_PATH_MAX + 40];
    jb_init(&b);
    jb_printf(&b, "{\"id\":%d,\"state\":\"paused\",\"orig_url\":", g_st.id);
    jb_str(&b, g_st.orig_url);
    jb_printf(&b, ",\"raw_link\":");
    jb_str(&b, g_st.raw_link);
    for (int i = 0; i < 4; i++) {
        const char *v = (const char *)&g_st.opts + k_sopt[i].at;
        if (!v[0]) continue;
        jb_printf(&b, ",\"%s\":", k_sopt[i].key);
        jb_str(&b, v);
    }
    jb_printf(&b, ",\"opts_site\":");
    jb_str(&b, g_st.opts_site);
    jb_printf(&b, ",\"dir\":");
    jb_str(&b, g_st.dir);
    jb_printf(&b, ",\"name\":");
    jb_str(&b, g_st.name);
    jb_printf(&b, ",\"content_id\":");
    jb_str(&b, g_st.content_id);
    jb_printf(&b, ",\"existed\":%s,\"size\":%lld,\"inst_bytes\":%lld,\"sent_bytes\":%lld,\"workers_n\":%d,\"auto_conns\":%s,\"source_kind\":",
              g_st.existed_before ? "true" : "false", g_st.size, g_st.inst_bytes, g_st.sent_bytes, g_st.workers_n, g_st.auto_conns ? "true" : "false");
    jb_str(&b, g_st.source_kind);
    jb_printf(&b, ",\"source_host\":");
    jb_str(&b, g_st.source_host);
    jb_printf(&b, ",\"source_origin\":");
    jb_str(&b, g_st.source_origin);
    jb_printf(&b, ",\"is_torrent\":%s,\"seeds\":%d,\"peers\":%d", g_st.is_torrent ? "true" : "false", g_st.seeds, g_st.peers);
    jb_printf(&b, "}\n");
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_state_file);
    FILE *f = b.failed ? NULL : fopen(tmp, "wb");
    int ok = f && fwrite(b.buf, 1, b.len, f) == b.len;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, g_state_file) != 0) log_line("stream: state not saved (%s)", strerror(errno));
    jb_free(&b);
}

static void load_stream_locked(void)
{
    if (!g_state_file[0]) return;
    FILE *f = fopen(g_state_file, "rb");
    if (!f) return;
    char *buf = calloc(1, STATE_MAX);
    if (!buf) {
        fclose(f);
        return;
    }
    size_t n = fread(buf, 1, STATE_MAX - 1, f);
    buf[n] = 0;
    fclose(f);

    int id = (int)json_num(buf, "id", 0);
    char st[24] = "", orig[HTTP_URL_MAX] = "";
    json_str(buf, "state", st, sizeof(st));
    json_str(buf, "orig_url", orig, sizeof(orig));
    if (id > 0 && orig[0] && (!strcmp(st, "paused") || !strcmp(st, "streaming"))) {
        g_st.id = id;
        if (id >= g_st.next_id) g_st.next_id = id + 1;
        g_st.state = ST_PAUSED;
        g_st.can_fallback = 1;
        snprintf(g_st.orig_url, sizeof(g_st.orig_url), "%s", orig);
        json_str(buf, "raw_link", g_st.raw_link, sizeof(g_st.raw_link));
        if (!g_st.raw_link[0]) extract_sentinel_raw_link(orig, g_st.raw_link, sizeof(g_st.raw_link));
        for (int i = 0; i < 4; i++) json_str(buf, k_sopt[i].key, (char *)&g_st.opts + k_sopt[i].at, k_sopt[i].size);
        json_str(buf, "opts_site", g_st.opts_site, sizeof(g_st.opts_site));
        json_str(buf, "dir", g_st.dir, sizeof(g_st.dir));
        if (!g_st.dir[0]) snprintf(g_st.dir, sizeof(g_st.dir), "/data");
        json_str(buf, "name", g_st.name, sizeof(g_st.name));
        if (!g_st.name[0]) snprintf(g_st.name, sizeof(g_st.name), "package.pkg");
        json_str(buf, "content_id", g_st.content_id, sizeof(g_st.content_id));
        /* Not known: then it was there, and cancelling leaves it alone. */
        g_st.existed_before = json_bool(buf, "existed", 1);
        g_st.size = json_num(buf, "size", 0);
        g_st.inst_bytes = json_num(buf, "inst_bytes", 0);
        g_st.sent_bytes = json_num(buf, "sent_bytes", 0);
        g_st.workers_n = (int)json_num(buf, "workers_n", AUTO_START_W);
        if (g_st.workers_n <= 0 || g_st.workers_n > MAX_WORKERS) g_st.workers_n = AUTO_START_W;
        g_st.auto_conns = json_bool(buf, "auto_conns", 1);
        g_st.target_workers = g_st.auto_conns ? (is_torbox_source(orig) ? TB_AUTO_START_W : RD_AUTO_START_W) : g_st.workers_n;
        g_st.auto_cap = is_torbox_source(orig) ? TB_AUTO_MAX_W : parts_is_list(orig) ? LIST_AUTO_W : RD_AUTO_MAX_W;
        json_str(buf, "source_kind", g_st.source_kind, sizeof(g_st.source_kind));
        json_str(buf, "source_host", g_st.source_host, sizeof(g_st.source_host));
        json_str(buf, "source_origin", g_st.source_origin, sizeof(g_st.source_origin));
        g_st.is_torrent = json_bool(buf, "is_torrent", 0);
        g_st.seeds = (int)json_num(buf, "seeds", 0);
        g_st.peers = (int)json_num(buf, "peers", 0);
        g_st.eta_s = -1;
        log_line("stream: restored paused stream %d (%s, %lld/%lld bytes)",
                 g_st.id, g_st.name, g_st.inst_bytes > 0 ? g_st.inst_bytes : g_st.sent_bytes, g_st.size);
    }
    free(buf);
}

static int alloc_ring_locked(void)
{
    free_ring_locked();
    int got = 0;
    for (int i = 0; i < RING_SLOTS; i++) {
        g_st.slots[i].buf = malloc(RING_CHUNK);
        if (!g_st.slots[i].buf) break;
        g_st.slots[i].state = SL_FREE;
        g_st.slots[i].base = -1;
        g_st.slots[i].len = 0;
        g_st.slots[i].refs = 0;
        got++;
    }
    if (got < MIN_RING_SLOTS) {
        free_ring_locked();
        return 0;
    }
    if (got < RING_SLOTS && got > MIN_RING_SLOTS + 2) {
        for (int i = 0; i < 2; i++) {
            got--;
            free(g_st.slots[got].buf);
            g_st.slots[got].buf = NULL;
        }
    }
    g_st.ring_n = got;
    g_st.alloc_buf_mb = got * (RING_CHUNK / (1024 * 1024));
    g_st.has_ring = 1;
    return 1;
}

static int is_torbox_source(const char *url)
{
    return strstr(url, "/requestdl?") != NULL || strstr(url, ".tb-cdn.") != NULL;
}

static int is_torbox_active_locked(void)
{
    return is_torbox_source(g_st.orig_url) || is_torbox_source(g_st.active_url) ||
           !strcmp(g_st.source_kind, "torbox");
}

static int is_rd_source(const char *url)
{
    return strstr(url, "/relay_unrestrict?") != NULL;
}

static int is_rd_host(const char *host)
{
    if (!host || !host[0]) return 0;
    return strstr(host, "real-debrid.com") != NULL || strstr(host, "rdeb.io") != NULL;
}

static int is_ad_source(const char *url)
{
    return url && strstr(url, "/relay_unlock?") != NULL;
}

static int is_ad_host(const char *host)
{
    if (!host || !host[0]) return 0;
    return strstr(host, "alldebrid.com") != NULL || strstr(host, "debrid.it") != NULL;
}

static void host_from_url(const char *url, char *out, size_t n);

static void record_upstream_route(int stream_id, const char *orig, const char *active)
{
    char h[96] = "", orig_h[64] = "", dl_h[128] = "", kind[24] = "direct";
    int chunks = 0, is_cloud = 0;
    host_from_url(active, h, sizeof(h));
    if (is_torbox_source(orig)) {
        snprintf(kind, sizeof(kind), "torbox");
    } else if (is_rd_source(orig) || is_rd_host(h)) {
        rd_last_route(orig_h, sizeof(orig_h), dl_h, sizeof(dl_h), &chunks, &is_cloud);
        if (strstr(h, "rdeb.io") != NULL) snprintf(kind, sizeof(kind), "rd_cf");
        else if (is_cloud) snprintf(kind, sizeof(kind), "rd_cloud");
        else snprintf(kind, sizeof(kind), "rd_hoster");
    } else if (is_ad_source(orig) || is_ad_host(h)) {
        snprintf(kind, sizeof(kind), "alldebrid");
    }
    pthread_mutex_lock(&g_lock);
    if (g_st.id == stream_id) {
        snprintf(g_st.source_kind, sizeof(g_st.source_kind), "%s", kind);
        snprintf(g_st.source_host, sizeof(g_st.source_host), "%s", h);
        snprintf(g_st.source_origin, sizeof(g_st.source_origin), "%s", orig_h);
        g_st.source_chunks = chunks;
        if (!is_torbox_source(orig) && g_st.auto_conns && chunks >= 4 && chunks < g_st.auto_cap) {
            g_st.auto_cap = chunks;
            if (g_st.target_workers > chunks) g_st.target_workers = chunks;
        }
    }
    pthread_mutex_unlock(&g_lock);
    log_line("stream %d: upstream host %s (%s%s%s)", stream_id, h[0] ? h : "?", kind,
             orig_h[0] ? ", origin=" : "", orig_h);
}

/* An update from Sony: reads the list of its parts, once. out gets the address of the first one. */
static int use_parts(int stream_id, const char *list, char *out, size_t n, char *err, size_t errn)
{
    pthread_mutex_lock(&g_lock);
    int have = g_st.id == stream_id && g_st.parts != NULL;
    if (have) snprintf(out, n, "%s", g_st.parts->part[0].url);
    pthread_mutex_unlock(&g_lock);
    if (have) return 1;
    parts_t *p = parts_fetch(list, err, errn);
    if (!p) return 0;
    log_line("stream %d: the update has %d part(s), %lld bytes", stream_id, p->n, p->total);
    pthread_mutex_lock(&g_lock);
    int ok = g_st.id == stream_id && !g_st.parts;
    if (ok) {
        snprintf(out, n, "%s", p->part[0].url);
        snprintf(g_st.active_url, sizeof(g_st.active_url), "%s", out);
        snprintf(g_st.source_kind, sizeof(g_st.source_kind), "playstation");
        host_from_url(out, g_st.source_host, sizeof(g_st.source_host));
        g_st.size = p->total;
        g_st.last_refresh_ms = now_ms();
        g_st.parts = p;
    }
    pthread_mutex_unlock(&g_lock);
    if (!ok) parts_drop(p);
    return ok;
}

/* Bytes start to end of the package: from one address, or from the parts of an update. */
static http_conn_t *source_get(http_sess_t *sess, parts_t *parts, const char *url, long long start, long long end, http_info_t *info)
{
    if (parts) return http_get_parts(sess, parts->part, parts->n, start, end, info);
    if (sess) return http_get_reuse(sess, url, start, end, 1, &g_st.opts, g_st.opts_site, info, NULL, 0);
    return http_get(url, start, end, 1, &g_st.opts, g_st.opts_site, info, NULL, 0);
}

static int resolve_upstream(int stream_id, char *out, size_t n, char *err, size_t errn)
{
    char *orig = malloc(HTTP_URL_MAX);
    char *raw = malloc(HTTP_URL_MAX);
    char pw[256] = "", skind[24] = "";
    if (!orig || !raw) {
        free(orig); free(raw);
        snprintf(err, errn, "out of memory");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    if (g_st.id != stream_id) {
        pthread_mutex_unlock(&g_lock);
        free(orig); free(raw);
        return 0;
    }
    snprintf(orig, HTTP_URL_MAX, "%s", g_st.orig_url);
    snprintf(raw, HTTP_URL_MAX, "%s", g_st.raw_link);
    snprintf(pw, sizeof(pw), "%s", g_st.raw_pw);
    snprintf(skind, sizeof(skind), "%s", g_st.source_kind);
    pthread_mutex_unlock(&g_lock);

    if (parts_is_list(orig)) {
        int r = use_parts(stream_id, orig, out, n, err, errn);
        memset(pw, 0, sizeof(pw)); free(orig); free(raw);
        return r;
    }
    if (strstr(orig, "/requestdl?") != NULL) {
        int r = tb_file_link(orig, out, n, err, errn);
        if (r == 1) {
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) {
                snprintf(g_st.active_url, sizeof(g_st.active_url), "%s", out);
                g_st.last_refresh_ms = now_ms();
            }
            pthread_mutex_unlock(&g_lock);
            record_upstream_route(stream_id, orig, out);
            memset(pw, 0, sizeof(pw)); free(orig); free(raw);
            return 1;
        }
        memset(pw, 0, sizeof(pw)); free(orig); free(raw);
        return 0;
    }
    if ((strstr(orig, ".tb-cdn.") != NULL || !strcmp(skind, "torbox")) && raw[0]) {
        long long sz = 0;
        if (tb_resolve_direct(raw, pw, out, n, &sz, err, errn)) {
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) {
                snprintf(g_st.active_url, sizeof(g_st.active_url), "%s", out);
                g_st.last_refresh_ms = now_ms();
            }
            pthread_mutex_unlock(&g_lock);
            record_upstream_route(stream_id, orig, out);
            memset(pw, 0, sizeof(pw)); free(orig); free(raw);
            return 1;
        }
        memset(pw, 0, sizeof(pw)); free(orig); free(raw);
        return 0;
    }
    if (is_rd_source(orig)) {
        int r = rd_file_link(orig, out, n, err, errn);
        if (r == 1) {
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) {
                snprintf(g_st.active_url, sizeof(g_st.active_url), "%s", out);
                g_st.last_refresh_ms = now_ms();
            }
            pthread_mutex_unlock(&g_lock);
            record_upstream_route(stream_id, orig, out);
            memset(pw, 0, sizeof(pw)); free(orig); free(raw);
            return 1;
        }
        memset(pw, 0, sizeof(pw)); free(orig); free(raw);
        return 0;
    }
    if (is_ad_source(orig)) {
        int r = ad_file_link(orig, out, n, err, errn);
        if (r == 1) {
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) {
                snprintf(g_st.active_url, sizeof(g_st.active_url), "%s", out);
                g_st.last_refresh_ms = now_ms();
            }
            pthread_mutex_unlock(&g_lock);
            record_upstream_route(stream_id, orig, out);
            memset(pw, 0, sizeof(pw)); free(orig); free(raw);
            return 1;
        }
        memset(pw, 0, sizeof(pw)); free(orig); free(raw);
        return 0;
    }
    snprintf(out, n, "%s", orig);
    pthread_mutex_lock(&g_lock);
    if (g_st.id == stream_id) snprintf(g_st.active_url, sizeof(g_st.active_url), "%s", orig);
    pthread_mutex_unlock(&g_lock);
    record_upstream_route(stream_id, orig, orig);
    memset(pw, 0, sizeof(pw)); free(orig); free(raw);
    return 1;
}

static void wait_rate_limit(int stream_id, int w_idx)
{
    int waited = 0;
    for (;;) {
        pthread_mutex_lock(&g_lock);
        long long until = g_st.rate_limit_until;
        int stop = g_st.id != stream_id || g_st.cancel || !g_running ||
                   (g_st.state != ST_STREAMING && g_st.state != ST_PROBING);
        /* After a refusal one worker asks again. All of them at once only earns another refusal. */
        if (!stop && until <= now_ms() && g_st.rl_active) {
            if (g_st.rl_probe_ms == 0 || now_ms() - g_st.rl_probe_ms > 45000) g_st.rl_probe_ms = now_ms();
            else until = now_ms() + 250;
        }
        pthread_mutex_unlock(&g_lock);
        if (stop || until <= now_ms()) {
            if (!stop && waited && w_idx > 0) sleep_ms((w_idx % 6) * 150);
            return;
        }
        waited = 1;
        sleep_ms(250);
    }
}

/* Any answer but a refusal ends the wait for everyone. */
static void note_answer(int stream_id, int status)
{
    if (status == 429 || status == 503) return;
    pthread_mutex_lock(&g_lock);
    if (g_st.id == stream_id && g_st.rl_active) {
        g_st.rl_active = 0;
        g_st.rl_probe_ms = 0;
        g_st.rate_limit_until = 0;
    }
    pthread_mutex_unlock(&g_lock);
}

/* A half-finished install is kept so Resume can carry on. Only one with nothing to keep has failed. */
/* Asks the PS5 about an install, and logs the answer whenever it changes. */
static int ask_ps5(int stream_id, const char *cid, char *status, size_t stn, long long *got, long long *total, unsigned *ecode)
{
    static int last_id;
    static char last[96];
    int rc = pkg_poll_url(cid, status, stn, got, total, ecode);
    char now[96];
    if (rc) snprintf(now, sizeof(now), "no answer 0x%08x", (unsigned)rc);
    else snprintf(now, sizeof(now), "%s, error 0x%08x, total %lld", status[0] ? status : "(empty)", *ecode, *total);
    pthread_mutex_lock(&g_lock);
    int changed = last_id != stream_id || strcmp(last, now) != 0;
    last_id = stream_id;
    snprintf(last, sizeof(last), "%s", now);
    pthread_mutex_unlock(&g_lock);
    if (changed) log_line("stream %d: the PS5 says %s, has %lld", stream_id, now, rc ? 0LL : *got);
    return rc;
}

/* Seconds until `left` bytes are read, at the pace of the last half minute; -1 while that is not known. `was` is the
 * estimate before. The PS5 takes its time before it reads (25 s for an update), and that says nothing about the pace. */
static double time_left(pace_t *p, long long now, long long bytes, long long left, double was)
{
    if (p->n && (bytes < p->bytes[p->n - 1] || now <= p->at[p->n - 1])) p->n = 0;
    double since = p->n ? (double)(now - p->at[p->n - 1]) / 1000.0 : 0;
    int drop = p->n == PACE_N;
    p->n -= drop;
    memmove(p->at, p->at + drop, (size_t)p->n * sizeof(p->at[0]));
    memmove(p->bytes, p->bytes + drop, (size_t)p->n * sizeof(p->bytes[0]));
    p->at[p->n] = now;
    p->bytes[p->n++] = bytes;
    for (drop = 0; p->n - drop > 2; drop++) {       /* waiting at the front of it */
        int a = drop, z = p->n - 1;
        double first = (double)(p->bytes[a + 1] - p->bytes[a]) / (double)(p->at[a + 1] - p->at[a]);
        double all = (double)(p->bytes[z] - p->bytes[a]) / (double)(p->at[z] - p->at[a]);
        if (all > 0 && first >= all * 0.1) break;
    }
    p->n -= drop;
    memmove(p->at, p->at + drop, (size_t)p->n * sizeof(p->at[0]));
    memmove(p->bytes, p->bytes + drop, (size_t)p->n * sizeof(p->bytes[0]));
    long long span = p->at[p->n - 1] - p->at[0], moved = p->bytes[p->n - 1] - p->bytes[0];
    if (left <= 0 || span < 2500 || moved <= 0) return -1;
    double raw = (double)left * (double)span / 1000.0 / (double)moved;
    was -= since;
    /* It counts down, and is corrected a little at a time, or at once when it was far off. */
    return was > raw / 2 && was < raw * 2 ? was * 0.75 + raw * 0.25 : raw;
}

/* "Game [PPSA00000] v01.000.011.pkg": 1 once the console shows that version, which it does when an update is in. */
static int has_landed(const char *name)
{
    char id[12] = "", version[16] = "";
    const char *at = NULL;
    for (const char *p = name; (p = strstr(p, "] v")) != NULL; p++) at = p;
    if (!at || at - name < 10 || at[-10] != '[') return 0;
    memcpy(id, at - 9, 9);
    size_t n = strspn(at + 3, "0123456789.");
    while (n && at[3 + n - 1] == '.') n--;
    if (!n || n >= sizeof(version)) return 0;
    memcpy(version, at + 3, n);
    return updates_has(id, version);
}

/* Keeps an eye on a paused install, whose coordinator has ended. */
static void *pause_watch(void *arg)
{
    int id = (int)(intptr_t)arg;
    for (;;) {
        char cid[49], status[24] = "";
        long long got = 0, total = 0;
        unsigned ecode = 0;
        pthread_mutex_lock(&g_lock);
        int on = g_running && g_st.id == id && g_st.state == ST_PAUSED && g_st.content_id[0];
        snprintf(cid, sizeof(cid), "%s", g_st.content_id);
        pthread_mutex_unlock(&g_lock);
        if (!on) return NULL;
        int asked = ask_ps5(id, cid, status, sizeof(status), &got, &total, &ecode);
        int lost = asked == 0 && (ecode || !strcasecmp(status, "error"));
        if (asked == 0 && !lost && got > 0) {
            pthread_mutex_lock(&g_lock);
            if (g_st.id == id && g_st.state == ST_PAUSED && got > g_st.inst_bytes && !parts_is_list(g_st.orig_url)) {
                g_st.inst_bytes = got;
                save_stream_locked();
            }
            pthread_mutex_unlock(&g_lock);
        }
        if (lost) {
            /* Its half is gone, so the progress is too. */
            pthread_mutex_lock(&g_lock);
            if (g_st.id == id && g_st.state == ST_PAUSED) {
                g_st.inst_bytes = g_st.sent_bytes = 0;
                save_stream_locked();
            }
            pthread_mutex_unlock(&g_lock);
            log_line("stream %d: the PS5 gave up while paused, resuming starts it over", id);
            return NULL;
        }
        sleep_ms(1000);
    }
}

static void watch_paused(int id)
{
    pthread_t th;
    if (thread_start(&th, pause_watch, (void *)(intptr_t)id, "strm_pause")) pthread_detach(th);
}

static void fail_or_keep_locked(const char *msg)
{
    snprintf(g_st.error, sizeof(g_st.error), "%s", msg);
    g_st.can_fallback = 1;
    g_st.resuming = 0;
    if (g_st.inst_bytes > 0 && g_st.content_id[0]) {
        g_st.state = ST_PAUSED;
        watch_paused(g_st.id);
        save_stream_locked();
    } else {
        g_st.state = ST_FAILED;
    }
}

static void note_rate_limit(int stream_id, int tries, int status)
{
    long long wait_ms = tries <= 0 ? 4000 : tries == 1 ? 8000 : tries == 2 ? 15000 : (long long)tries * 6000;
    if (wait_ms > 30000) wait_ms = 30000;
    long long now = now_ms();
    long long target = now + wait_ms;
    int stepped = 0, extended = 0;
    pthread_mutex_lock(&g_lock);
    if (g_st.id == stream_id) {
        if (target > g_st.rate_limit_until) {
            g_st.rate_limit_until = target;
            extended = 1;
        }
        g_st.retries++;
        g_st.refused_429++;
        g_st.rl_active = 1;
        g_st.rl_probe_ms = 0;
        if (g_st.auto_conns && g_st.target_workers > AUTO_MIN_W && now - g_st.last_step_down_ms >= 3000) {
            int next_w = g_st.target_workers >= 6 ? g_st.target_workers - 2 : AUTO_MIN_W;
            g_st.target_workers = next_w;
            if (next_w < g_st.auto_cap) g_st.auto_cap = next_w;
            int top = next_w > TB_AUTO_START_W ? next_w : TB_AUTO_START_W;
            if (!g_st.tune_top || top < g_st.tune_top) g_st.tune_top = top;
            g_st.last_step_down_ms = now;
            stepped = next_w;
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (stepped) log_line("stream %d: auto conns stepped down to %d after HTTP %d", stream_id, stepped, status);
    if (extended) log_line("stream %d: HTTP %d rate limit, backing off %lld ms (try %d)", stream_id, status, wait_ms, tries + 1);
}

static void host_from_url(const char *url, char *out, size_t n)
{
    out[0] = 0;
    if (!url || !url[0]) return;
    const char *s = strstr(url, "://");
    s = s ? s + 3 : url;
    size_t len = strcspn(s, ":/?#");
    if (len >= n) len = n - 1;
    memcpy(out, s, len);
    out[len] = 0;
}

static void append_failed_cdn_locked(const char *host)
{
    const char *m = host ? strstr(host, ".tb-cdn.") : NULL;
    if (!m || m == host) return;
    const char *s = m;
    while (s > host && s[-1] != '.') s--;
    size_t len = (size_t)(m - s);
    if (len == 0 || len >= 16) return;
    for (const char *p = g_st.failed_cdns; *p;) {
        size_t plen = strcspn(p, ",");
        if (plen == len && !strncasecmp(p, s, len)) return;
        p += plen + (p[plen] == ',' ? 1 : 0);
    }
    size_t cur = strlen(g_st.failed_cdns);
    if (cur + len + 2 >= sizeof(g_st.failed_cdns)) return;
    if (cur > 0) g_st.failed_cdns[cur++] = ',';
    memcpy(g_st.failed_cdns + cur, s, len);
    g_st.failed_cdns[cur + len] = 0;
}

/* 1 if the server's own region is in the list */
static int region_listed(const char *csv, const char *host)
{
    const char *m = strstr(host, ".tb-cdn."), *s = m;
    if (!m) return 0;
    while (s > host && s[-1] != '.') s--;
    size_t len = (size_t)(m - s);
    for (const char *p = csv; *p;) {
        size_t n = strcspn(p, ",");
        if (n == len && !strncasecmp(p, s, len)) return 1;
        p += n + (p[n] == ',' ? 1 : 0);
    }
    return 0;
}

static void append_failed_region_locked(const char *region)
{
    char host[32];
    snprintf(host, sizeof(host), "x.%s.tb-cdn.", region);
    append_failed_cdn_locked(host);
}

static int try_cdn_failover(int stream_id, char *url, size_t n, int is_tb)
{
    if (!is_tb) return 0;
    char fhost[128] = "", skip[128] = "", chosen[16] = "", ferr[192] = "";
    pthread_mutex_lock(&g_lock);
    if (g_st.id != stream_id || g_st.cancel || !g_running || g_st.state != ST_STREAMING) {
        pthread_mutex_unlock(&g_lock);
        return 0;
    }
    if (g_st.failover_in_progress) {
        while (g_st.failover_in_progress && g_st.id == stream_id && !g_st.cancel && g_running && g_st.state == ST_STREAMING) {
            pthread_mutex_unlock(&g_lock);
            sleep_ms(250);
            pthread_mutex_lock(&g_lock);
        }
        int ok = (g_st.id == stream_id && !g_st.cancel && g_st.state == ST_STREAMING && g_st.active_url[0] != 0);
        if (ok && url && n > 0) snprintf(url, n, "%s", g_st.active_url);
        pthread_mutex_unlock(&g_lock);
        return ok;
    }
    long long now = now_ms();
    if (g_st.last_failover_ms > 0 && now - g_st.last_failover_ms < CDN_FAILOVER_COOLDOWN_MS) {
        pthread_mutex_unlock(&g_lock);
        return 0;
    }
    g_st.failover_in_progress = 1;
    g_st.last_failover_ms = now;
    host_from_url(g_st.active_url, fhost, sizeof(fhost));
    snprintf(skip, sizeof(skip), "%s", g_st.failed_cdns);
    pthread_mutex_unlock(&g_lock);

    int switched = 0, resolved = 0;
    char *fresh = malloc(HTTP_URL_MAX);
    if (!fresh) snprintf(ferr, sizeof(ferr), "out of memory");
    for (int hop = 0; fresh && hop < 4 && !resolved; hop++) {
        char rerr[192] = "", nhost[128] = "";
        ferr[0] = 0;
        switched = tb_failover_cdn(fhost, skip, chosen, sizeof(chosen), ferr, sizeof(ferr));
        if (!switched) break;
        if (!resolve_upstream(stream_id, fresh, HTTP_URL_MAX, rerr, sizeof(rerr))) {
            snprintf(ferr, sizeof(ferr), "%s", rerr[0] ? rerr : "requestdl failed after CDN switch");
            break;
        }
        host_from_url(fresh, nhost, sizeof(nhost));
        if (strcasecmp(nhost, fhost) != 0 && !region_listed(skip, nhost)) {
            resolved = 1;
            if (url && n > 0) snprintf(url, n, "%s", fresh);
            break;
        }
        log_line("stream %d: %s leads back to %s, trying another", stream_id, chosen, nhost);
        snprintf(ferr, sizeof(ferr), "every region led to the same server");
        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id) {
            append_failed_region_locked(chosen);
            snprintf(skip, sizeof(skip), "%s", g_st.failed_cdns);
        }
        pthread_mutex_unlock(&g_lock);
    }
    free(fresh);

    pthread_mutex_lock(&g_lock);
    if (g_st.id == stream_id) {
        if (resolved) {
            append_failed_cdn_locked(fhost);
            g_st.net_fail_streak = 0;
            g_st.rl_active = 0;
            g_st.rl_probe_ms = 0;
            g_st.rate_limit_until = 0;
            if (g_st.auto_conns) {
                /* The limit may be the account's and not the server's, so a refused number is not tried again. */
                g_st.auto_cap = g_st.tune_top ? g_st.tune_top : TB_AUTO_MAX_W;
                if (g_st.target_workers < TB_AUTO_START_W) g_st.target_workers = TB_AUTO_START_W;
            }
        } else {
            /* Nowhere new to go. Forget the list and give the servers two minutes. */
            g_st.failed_cdns[0] = 0;
            g_st.last_failover_ms = now_ms() + 85000;
        }
        g_st.failover_in_progress = 0;
    }
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);

    if (switched && resolved) {
        log_line("stream %d: CDN failover (%s -> %s), continuing install", stream_id, fhost[0] ? fhost : "auto", chosen);
    } else {
        log_line("stream %d: CDN failover failed (%s)", stream_id, ferr[0] ? ferr : "unknown error");
    }
    return switched && resolved;
}

static void refresh_link_if_needed(int stream_id, char *url, size_t n, int is_tb, int tries, int status)
{
    if (!is_tb) return;
    long long now = now_ms();
    int do_refresh = 0;
    pthread_mutex_lock(&g_lock);
    if (g_st.id == stream_id) {
        if (now - g_st.last_refresh_ms >= 10000) {
            g_st.last_refresh_ms = now;
            do_refresh = 1;
        } else {
            snprintf(url, n, "%s", g_st.active_url);
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (!do_refresh) return;
    char fresh_err[192] = "";
    if (resolve_upstream(stream_id, url, n, fresh_err, sizeof(fresh_err))) {
        log_line("stream %d: refreshed expired TorBox link (HTTP %d, try %d)", stream_id, status, tries + 1);
    } else {
        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id) g_st.last_refresh_ms = now_ms() - 8000;
        pthread_mutex_unlock(&g_lock);
    }
}

static int fetch_range_exact(int stream_id, long long start, long long end, unsigned char *dst, char *err, size_t errn)
{
    long long want = end - start + 1;
    char *url = malloc(HTTP_URL_MAX);
    if (!url) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    snprintf(url, HTTP_URL_MAX, "%s", g_st.active_url);
    int is_tb = is_torbox_source(g_st.orig_url);
    int is_debrid = is_tb || is_rd_source(g_st.orig_url) || is_ad_source(g_st.orig_url);
    parts_t *parts = g_st.id == stream_id ? parts_hold(g_st.parts) : NULL;
    pthread_mutex_unlock(&g_lock);

    int ok = 0;
    for (int tries = 0; tries < MAX_TRIES && !ok; tries++) {
        wait_rate_limit(stream_id, 0);
        pthread_mutex_lock(&g_lock);
        int stop = g_st.id != stream_id || g_st.cancel || !g_running;
        if (!stop) snprintf(url, HTTP_URL_MAX, "%s", g_st.active_url);
        pthread_mutex_unlock(&g_lock);
        if (stop) break;

        http_info_t info;
        http_conn_t *c = source_get(NULL, parts, url, start, end, &info);
        note_answer(stream_id, info.status);
        if (!c) {
            if (info.status == 429 || info.status == 503) {
                if (info.error[0]) snprintf(err, errn, "%s", info.error);
                else snprintf(err, errn, "HTTP %d", info.status);
                note_rate_limit(stream_id, tries, info.status);
                continue;
            }
            if (info.status == 401 || info.status == 403 || info.status == 410 || (is_debrid && (info.status == 400 || info.status == 404))) {
                if (info.error[0]) snprintf(err, errn, "%s", info.error);
                else snprintf(err, errn, "HTTP %d", info.status);
                pthread_mutex_lock(&g_lock);
                if (g_st.id == stream_id) g_st.retries++;
                pthread_mutex_unlock(&g_lock);
                refresh_link_if_needed(stream_id, url, HTTP_URL_MAX, is_debrid, tries, info.status);
                sleep_ms(1000);
                continue;
            }
            snprintf(err, errn, "%s", info.error[0] ? info.error : "no answer");
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) g_st.retries++;
            pthread_mutex_unlock(&g_lock);
            sleep_ms((tries + 1) * 800 > 5000 ? 5000 : (tries + 1) * 800);
            continue;
        }
        if (info.status != 206 && !(info.status == 200 && start == 0)) {
            snprintf(err, errn, "HTTP %d", info.status);
            http_close_reuse(c, 0);
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) g_st.retries++;
            pthread_mutex_unlock(&g_lock);
            sleep_ms(1000);
            continue;
        }
        long long got = 0;
        while (got < want) {
            pthread_mutex_lock(&g_lock);
            int stop2 = g_st.id != stream_id || g_st.cancel || !g_running;
            pthread_mutex_unlock(&g_lock);
            if (stop2) break;
            int n = http_read(c, (char *)dst + got, (size_t)(want - got));
            if (n <= 0) break;
            got += n;
        }
        int full = (got == want);
        http_close_reuse(c, full);
        if (full) {
            ok = 1;
        } else {
            snprintf(err, errn, "short read (%lld/%lld)", got, want);
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) g_st.retries++;
            pthread_mutex_unlock(&g_lock);
            sleep_ms(800);
        }
    }
    parts_drop(parts);
    free(url);
    return ok;
}

static pthread_mutex_t g_limit_lock = PTHREAD_MUTEX_INITIALIZER;

static void stream_throttle(int stream_id, size_t got)
{
    static long long free_at, for_limit;   /* microseconds */
    long long limit = settings_limit();
    if (limit <= 0 || got == 0) return;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    long long now = (long long)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
    pthread_mutex_lock(&g_limit_lock);
    if (limit != for_limit || free_at < now - 1000000LL) {
        free_at = now;
        for_limit = limit;
    }
    long long take = (long long)((double)got * 1000000.0 / (double)limit);
    free_at += take > 0 ? take : 1;
    long long wait = free_at - now;
    pthread_mutex_unlock(&g_limit_lock);
    while (wait > 0 && g_running && !g_st.cancel && g_st.id == stream_id && settings_limit() == limit) {
        int nap = wait < 100000 ? (int)(wait / 1000) + 1 : 100;
        sleep_ms(nap);
        wait -= (long long)nap * 1000LL;
    }
}

static int fetch_batch_into_slots(http_sess_t *sess, int stream_id, int w_idx, long long base, int *slot_ids,
                                  unsigned char *wbuf, int n_batch, long long file_size, int is_hedge,
                                  int *won_hedge, char *err, size_t errn)
{
    if (won_hedge) *won_hedge = 0;
    char *url = malloc(HTTP_URL_MAX);
    if (!url) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    int is_tb = is_torbox_source(g_st.orig_url);
    int is_debrid = is_tb || is_rd_source(g_st.orig_url) || is_ad_source(g_st.orig_url);
    snprintf(url, HTTP_URL_MAX, "%s", g_st.active_url);
    parts_t *parts = g_st.id == stream_id ? parts_hold(g_st.parts) : NULL;
    pthread_mutex_unlock(&g_lock);

    long long batch_end = base + (long long)n_batch * RING_CHUNK - 1;
    if (batch_end >= file_size) batch_end = file_size - 1;

    int orig_n_batch = n_batch;
    int done_k = 0, tries = 0;
    while (done_k < n_batch && tries < MAX_TRIES) {
        if (__atomic_load_n(&g_st.slots[slot_ids[done_k]].state, __ATOMIC_ACQUIRE) != SL_FETCHING) {
            done_k++;
            continue;
        }
        wait_rate_limit(stream_id, w_idx);
        pthread_mutex_lock(&g_lock);
        int stop = g_st.id != stream_id || g_st.cancel || !g_running || g_st.state != ST_STREAMING;
        if (!stop) {
            snprintf(url, HTTP_URL_MAX, "%s", g_st.active_url);
            is_tb = is_torbox_source(g_st.orig_url);
            is_debrid = is_tb || is_rd_source(g_st.orig_url) || is_ad_source(g_st.orig_url);
        }
        pthread_mutex_unlock(&g_lock);
        if (stop) break;

        long long start_off = base + (long long)done_k * RING_CHUNK;
        http_info_t info;
        http_conn_t *c = source_get(is_hedge ? NULL : sess, parts, url, start_off, batch_end, &info);
        note_answer(stream_id, info.status);
        if (!c) {
            if (__atomic_load_n(&g_st.slots[slot_ids[done_k]].state, __ATOMIC_ACQUIRE) != SL_FETCHING) {
                done_k++;
                continue;
            }
            if (info.status == 429 || info.status == 503) {
                snprintf(err, errn, "%s", info.error[0] ? info.error : "HTTP 429");
                note_rate_limit(stream_id, tries, info.status);
                tries++;
                /* Refused twice: another server is a better bet than a longer wait. */
                if (tries >= 2) try_cdn_failover(stream_id, url, HTTP_URL_MAX, is_tb);
                continue;
            }
            if (info.status == 401 || info.status == 403 || info.status == 410 || (is_debrid && (info.status == 400 || info.status == 404))) {
                if (info.error[0]) snprintf(err, errn, "%s", info.error);
                else snprintf(err, errn, "HTTP %d", info.status);
                pthread_mutex_lock(&g_lock);
                if (g_st.id == stream_id) g_st.retries++;
                pthread_mutex_unlock(&g_lock);
                refresh_link_if_needed(stream_id, url, HTTP_URL_MAX, is_debrid, tries, info.status);
                tries++;
                sleep_ms(1000);
                continue;
            }
            snprintf(err, errn, "%s", info.error[0] ? info.error : "no answer");
            tries++;
            if (is_hedge && tries >= 2) break;
            int streak = 0;
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) {
                g_st.retries++;
                if (info.status == 0 || info.status == 502 || info.status == 504) streak = ++g_st.net_fail_streak;
            }
            pthread_mutex_unlock(&g_lock);
            if (is_tb && (info.status == 0 || info.status == 502 || info.status == 504) && (streak >= 6 || tries >= 3)) {
                if (try_cdn_failover(stream_id, url, HTTP_URL_MAX, is_tb)) {
                    tries = 0;
                    continue;
                }
            }
            sleep_ms(tries * 1000 > 5000 ? 5000 : tries * 1000);
            continue;
        }
        if (info.status != 206 && !(info.status == 200 && start_off == 0)) {
            snprintf(err, errn, "HTTP %d", info.status);
            http_close_reuse(c, 0);
            tries++;
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) g_st.retries++;
            pthread_mutex_unlock(&g_lock);
            sleep_ms(1000);
            continue;
        }

        int broken = 0, superseded = 0, slow_sock = 0;
        for (int k = done_k; k < n_batch && !broken && !superseded && !slow_sock; k++) {
            long long cbase = base + (long long)k * RING_CHUNK;
            long long want_k = batch_end - cbase + 1;
            if (want_k > RING_CHUNK) want_k = RING_CHUNK;
            long long got = 0, chunk_t0 = now_ms();
            if (k > done_k) {
                pthread_mutex_lock(&g_lock);
                if (g_st.id == stream_id && g_st.has_ring && g_st.slots[slot_ids[k]].base == cbase &&
                    g_st.slots[slot_ids[k]].state == SL_FETCHING) g_st.slots[slot_ids[k]].fetch_ms = chunk_t0;
                pthread_mutex_unlock(&g_lock);
            }
            while (got < want_k) {
                if (g_st.cancel || !g_running) {
                    broken = 1;
                    break;
                }
                if (__atomic_load_n(&g_st.slots[slot_ids[k]].state, __ATOMIC_ACQUIRE) != SL_FETCHING) {
                    superseded = 1;
                    break;
                }
                size_t want_read = (size_t)(want_k - got);
                if (settings_limit() > 0 && want_read > STREAM_LIMIT_READ) want_read = STREAM_LIMIT_READ;
                int n = http_read(c, (char *)wbuf + got, want_read);
                if (n <= 0) {
                    if (__atomic_load_n(&g_st.slots[slot_ids[k]].state, __ATOMIC_ACQUIRE) != SL_FETCHING) {
                        superseded = 1;
                        break;
                    }
                    broken = 1;
                    snprintf(err, errn, "short read (%lld/%lld)", got, want_k);
                    break;
                }
                got += n;
                __atomic_fetch_add(&g_st.rx_bytes, (long long)n, __ATOMIC_RELAXED);
                stream_throttle(stream_id, (size_t)n);
            }
            if (superseded) {
                done_k = k + 1;
                break;
            }
            if (!broken) {
                long long chunk_dt = now_ms() - chunk_t0;
                if (settings_limit() <= 0 && chunk_dt > SLOW_CHUNK_MS) slow_sock = 1;
                pthread_mutex_lock(&g_lock);
                if (g_st.id == stream_id && g_st.has_ring && g_st.slots[slot_ids[k]].base == cbase &&
                    g_st.slots[slot_ids[k]].state == SL_FETCHING) {
                    memcpy(g_st.slots[slot_ids[k]].buf, wbuf, (size_t)want_k);
                    g_st.slots[slot_ids[k]].len = want_k;
                    g_st.slots[slot_ids[k]].hedges = 0;
                    g_st.slots[slot_ids[k]].hedge_ms = 0;
                    __atomic_store_n(&g_st.slots[slot_ids[k]].state, SL_READY, __ATOMIC_RELEASE);
                    g_st.net_bytes += want_k;
                    g_st.net_fail_streak = 0;
                    if (is_hedge && won_hedge) *won_hedge = 1;
                }
                /* If this TCP socket took >4.5s for 4 MB, release remaining batched slots so fast workers grab them */
                if (slow_sock && k + 1 < n_batch && g_st.id == stream_id && g_st.has_ring) {
                    for (int r = k + 1; r < n_batch; r++) {
                        long long rbase = base + (long long)r * RING_CHUNK;
                        if (g_st.slots[slot_ids[r]].base == rbase && g_st.slots[slot_ids[r]].state == SL_FETCHING) {
                            __atomic_store_n(&g_st.slots[slot_ids[r]].state, SL_FREE, __ATOMIC_RELEASE);
                            g_st.slots[slot_ids[r]].base = -1;
                            g_st.slots[slot_ids[r]].len = 0;
                            g_st.slots[slot_ids[r]].hedges = 0;
                            g_st.slots[slot_ids[r]].hedge_ms = 0;
                        }
                    }
                    n_batch = k + 1;
                }
                pthread_cond_broadcast(&g_cond);
                pthread_mutex_unlock(&g_lock);
                done_k = k + 1;
                tries = 0;
            }
        }
        int allow_reuse = !is_hedge && !broken && !superseded && !slow_sock && done_k == n_batch;
        if (is_hedge) http_close(c);
        else http_close_reuse(c, allow_reuse);
        if (superseded) continue;
        if (broken && done_k < n_batch) {
            if (is_hedge) break;
            tries++;
            int streak = 0;
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) {
                g_st.retries++;
                streak = ++g_st.net_fail_streak;
            }
            pthread_mutex_unlock(&g_lock);
            if (is_tb && (streak >= 6 || tries >= 3)) {
                if (try_cdn_failover(stream_id, url, HTTP_URL_MAX, is_tb)) {
                    tries = 0;
                    continue;
                }
            }
            sleep_ms(tries * 1000 > 5000 ? 5000 : tries * 1000);
        }
    }
    parts_drop(parts);
    free(url);
    return (done_k >= n_batch) ? orig_n_batch : done_k;
}

static long long diff_ll(long long a, long long b)
{
    return a >= b ? a - b : b - a;
}

static int is_wanted_locked(long long base)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (g_clients[i].used && g_clients[i].want_base == base) return 1;
    }
    return 0;
}

static int has_chunk_locked(long long base)
{
    for (int i = 0; i < g_st.ring_n; i++) {
        if (g_st.slots[i].state != SL_FREE && g_st.slots[i].base == base) return 1;
    }
    return 0;
}

/* Lowest aligned offset still needed by read_cursor or any active parallel loopback reader. */
static long long safe_floor_locked(void)
{
    long long floor = (g_st.read_cursor / RING_CHUNK) * RING_CHUNK;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!g_clients[i].used) continue;
        if (g_clients[i].cur_base >= 0 && g_clients[i].cur_base < floor) floor = g_clients[i].cur_base;
        if (g_clients[i].want_base >= 0 && g_clients[i].want_base < floor) floor = g_clients[i].want_base;
    }
    return floor;
}

/* Read once and left behind: the PS5 starts with the last 180 MB of a big package and then goes to the
 * front. Such a piece is ahead of every reader, but too far for the buffer to get there with it. */
static int is_leftover_locked(const slot_t *s, long long floor)
{
    if (s->state != SL_READY || s->base < floor + (long long)g_st.ring_n * RING_CHUNK) return 0;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (g_clients[i].used && g_clients[i].cur_base >= 0 && s->base >= g_clients[i].cur_base && s->base <= g_clients[i].end_base) return 0;
    }
    return 1;
}

static long long next_chunk_base_locked(void)
{
    /* Priority 1: serve any chunk an active loopback client is blocked waiting for (fixes backward seeks) */
    for (int i = 0; i < MAX_CLIENTS; i++) {
        long long wb = g_clients[i].used ? g_clients[i].want_base : -1;
        if (wb >= 0 && wb < g_st.size && !has_chunk_locked(wb)) return wb;
    }
    /* Priority 2: prefetch remaining chunks of each active client's Range request (e.g. PS5 18 MiB slices) */
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!g_clients[i].used || g_clients[i].cur_base < 0 || g_clients[i].end_base < g_clients[i].cur_base)
            continue;
        long long lim = g_clients[i].cur_base + 5LL * RING_CHUNK;
        if (g_clients[i].end_base < lim) lim = g_clients[i].end_base;
        for (long long b = g_clients[i].cur_base; b <= lim && b < g_st.size; b += RING_CHUNK) {
            if (!has_chunk_locked(b)) return b;
        }
    }
    /* Priority 3: sequential prefetch window starting at safe_floor across all active readers */
    long long base0 = safe_floor_locked();
    for (int step = 0; step < g_st.ring_n; step++) {
        long long base = base0 + (long long)step * RING_CHUNK;
        if (base >= g_st.size) return -1;
        if (!has_chunk_locked(base)) return base;
    }
    return -1;
}

/* Finds a Head-of-Line slot stuck in SL_FETCHING on a slow socket so idle workers can hedge it (up to 3x every 3.5s). */
static int find_stalled_head_locked(long long now, long long *out_base)
{
    for (int i = 0; i < g_st.ring_n; i++) {
        slot_t *s = &g_st.slots[i];
        if (s->state == SL_FETCHING && s->hedges < HOL_MAX_HEDGES && s->base >= 0 && is_wanted_locked(s->base) &&
            s->fetch_ms > 0) {
            int due = (s->hedges == 0) ? (now - s->fetch_ms >= HOL_URGENT_MS)
                                       : (now - s->hedge_ms >= HOL_REHEDGE_MS);
            if (due) {
                s->hedges++;
                s->hedge_ms = now;
                *out_base = s->base;
                return i;
            }
        }
    }
    long long floor = safe_floor_locked();
    for (int i = 0; i < g_st.ring_n; i++) {
        slot_t *s = &g_st.slots[i];
        if (s->state == SL_FETCHING && s->hedges < 2 && s->base >= floor && s->base < floor + 4LL * RING_CHUNK &&
            s->fetch_ms > 0) {
            int due = (s->hedges == 0) ? (now - s->fetch_ms >= HOL_NEAR_MS)
                                       : (now - s->hedge_ms >= HOL_REHEDGE_MS * 2);
            if (due) {
                s->hedges++;
                s->hedge_ms = now;
                *out_base = s->base;
                return i;
            }
        }
    }
    return -1;
}

static int pick_slot_locked(long long target_base, int urgent)
{
    for (int i = 0; i < g_st.ring_n; i++) {
        if (g_st.slots[i].state == SL_FREE) return i;
    }
    long long floor = safe_floor_locked();
    int pick = -1;
    long long best_old = 0;
    for (int i = 0; i < g_st.ring_n; i++) {
        slot_t *s = &g_st.slots[i];
        if (s->state == SL_READY && s->refs == 0 && s->base >= 0 && s->base < floor && !is_wanted_locked(s->base)) {
            if (pick < 0 || s->base < best_old) {
                pick = i;
                best_old = s->base;
            }
        }
    }
    for (int i = 0; pick < 0 && i < g_st.ring_n; i++) {
        slot_t *s = &g_st.slots[i];
        if (s->refs == 0 && is_leftover_locked(s, floor) && !is_wanted_locked(s->base)) pick = i;
    }
    /* Only evict a chunk inside the active window when a client is blocked on an urgent miss */
    if (pick < 0 && urgent) {
        long long best_dist = -1;
        for (int i = 0; i < g_st.ring_n; i++) {
            slot_t *s = &g_st.slots[i];
            if (s->state == SL_READY && s->refs == 0 && s->base >= 0 && !is_wanted_locked(s->base)) {
                long long d = diff_ll(s->base, target_base);
                if (d > best_dist) {
                    pick = i;
                    best_dist = d;
                }
            }
        }
    }
    if (pick >= 0) {
        g_st.slots[pick].state = SL_FREE;
        g_st.slots[pick].base = -1;
        g_st.slots[pick].len = 0;
    }
    return pick;
}

static int has_urgent_outside_locked(long long start_b, long long end_b)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        long long wb = g_clients[i].used ? g_clients[i].want_base : -1;
        if (wb >= 0 && wb < g_st.size && !has_chunk_locked(wb) && (wb < start_b || wb >= end_b)) return 1;
    }
    return 0;
}

static void *worker_fn(void *arg)
{
    worker_arg_t *wa = arg;
    int stream_id = wa->stream_id, w_idx = wa->idx;
    int slot_ids[BATCH_CHUNKS_MAX];
    unsigned char *wbuf = NULL;
    http_sess_t *sess = http_sess_new();
    int my_gen = 0;
    for (;;) {
        int n_batch = 0, max_b = 2, is_hedge = 0, cur_gen = 0;
        long long base = -1, file_size = 0;
        pthread_mutex_lock(&g_lock);
        while (g_running && !g_st.cancel && g_st.id == stream_id && g_st.state == ST_STREAMING && g_st.has_ring) {
            /* One worker past the target does nothing but rescue a stuck piece. */
            if (w_idx <= g_st.target_workers) {
                if (!wbuf) {
                    pthread_mutex_unlock(&g_lock);
                    wbuf = malloc(RING_CHUNK);
                    pthread_mutex_lock(&g_lock);
                    if (!wbuf) break;
                    continue;
                }
                long long now = now_ms();
                /* Priority 0: rescue any Head-of-Line chunk stuck >1.8s on a slow socket before prefetching far ahead */
                int hs = find_stalled_head_locked(now, &base);
                if (hs >= 0) {
                    slot_ids[0] = hs;
                    n_batch = 1;
                    is_hedge = 1;
                    break;
                }
                base = w_idx < g_st.target_workers ? next_chunk_base_locked() : -1;
                if (base >= 0) {
                    int urgent = is_wanted_locked(base);
                    int s0 = pick_slot_locked(base, urgent);
                    if (s0 >= 0) {
                        slot_ids[0] = s0;
                        __atomic_store_n(&g_st.slots[s0].state, SL_FETCHING, __ATOMIC_RELEASE);
                        g_st.slots[s0].base = base;
                        g_st.slots[s0].len = 0;
                        g_st.slots[s0].hedges = 0;
                        g_st.slots[s0].hedge_ms = 0;
                        g_st.slots[s0].fetch_ms = now;
                        n_batch = 1;
                        break;
                    }
                }
            }
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 200000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec++;
                ts.tv_nsec -= 1000000000L;
            }
            pthread_cond_timedwait(&g_cond, &g_lock, &ts);
        }
        if (!g_running || g_st.cancel || g_st.id != stream_id || g_st.state != ST_STREAMING || !g_st.has_ring || n_batch == 0 || !wbuf) {
            pthread_mutex_unlock(&g_lock);
            break;
        }
        cur_gen = g_st.sess_gen;
        file_size = g_st.size;
        if (!is_hedge) {
            /* Several pieces to a request: fewer requests, and none of the wait between them. They arrive one
             * after the other, so the first is there as soon as on its own. One at a time for what the PS5
             * already waits for, and while it still jumps around at the start. */
            max_b = (g_st.ring_n - 8) / (g_st.target_workers > 0 ? g_st.target_workers : 1);
            if (max_b > BATCH_CHUNKS) max_b = BATCH_CHUNKS;
            if (max_b < 1 || is_wanted_locked(base) || g_st.sent_bytes < 8LL * RING_CHUNK) max_b = 1;
            long long batch_t0 = now_ms();
            while (n_batch < max_b) {
                long long next_b = base + (long long)n_batch * RING_CHUNK;
                if (next_b >= file_size || has_chunk_locked(next_b)) break;
                if (has_urgent_outside_locked(base, base + (long long)max_b * RING_CHUNK)) break;
                int si = pick_slot_locked(next_b, 0);
                if (si < 0) break;
                slot_ids[n_batch] = si;
                __atomic_store_n(&g_st.slots[si].state, SL_FETCHING, __ATOMIC_RELEASE);
                g_st.slots[si].base = next_b;
                g_st.slots[si].len = 0;
                g_st.slots[si].hedges = 0;
                g_st.slots[si].hedge_ms = 0;
                g_st.slots[si].fetch_ms = batch_t0 + (long long)n_batch * TURN_MS;   /* when it should have come up */
                n_batch++;
            }
        }
        g_st.active_workers++;
        pthread_mutex_unlock(&g_lock);

        if (cur_gen != my_gen) {
            http_sess_free(sess);
            sess = http_sess_new();
            my_gen = cur_gen;
        }

        char err[192] = "";
        int won_hedge = 0;
        int done_k = fetch_batch_into_slots(sess, stream_id, w_idx, base, slot_ids, wbuf, n_batch, file_size,
                                            is_hedge, &won_hedge, err, sizeof(err));
        if (won_hedge) {
            log_line("stream %d: hedged stalled head chunk at %lld MB on fast worker %d",
                     stream_id, base / (1024 * 1024), w_idx + 1);
        }

        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id) {
            g_st.active_workers--;
            if (is_hedge) {
                if (done_k == 0 && g_st.has_ring && g_st.slots[slot_ids[0]].base == base &&
                    g_st.slots[slot_ids[0]].state == SL_FETCHING && g_st.slots[slot_ids[0]].hedges > 0) {
                    g_st.slots[slot_ids[0]].hedges--;
                }
            } else if (done_k < n_batch && g_st.has_ring) {
                int real_fail = 0;
                for (int k = done_k; k < n_batch; k++) {
                    long long cbase = base + (long long)k * RING_CHUNK;
                    if (g_st.slots[slot_ids[k]].base == cbase && g_st.slots[slot_ids[k]].state == SL_FETCHING) {
                        __atomic_store_n(&g_st.slots[slot_ids[k]].state, SL_FREE, __ATOMIC_RELEASE);
                        g_st.slots[slot_ids[k]].base = -1;
                        g_st.slots[slot_ids[k]].len = 0;
                        g_st.slots[slot_ids[k]].hedges = 0;
                        g_st.slots[slot_ids[k]].hedge_ms = 0;
                        real_fail = 1;
                    }
                }
                if (real_fail && !g_st.cancel && g_st.state == ST_STREAMING) {
                    char why[224];
                    snprintf(why, sizeof(why), "stream fetch failed: %s", err[0] ? err : "connection dropped");
                    fail_or_keep_locked(why);
                    log_line("stream %d: failed at offset %lld: %s", stream_id, base + (long long)done_k * RING_CHUNK, err);
                }
            }
            pthread_cond_broadcast(&g_cond);
        }
        pthread_mutex_unlock(&g_lock);
    }
    free(wbuf);
    http_sess_free(sess);
    return NULL;
}

/* ---------- loopback HTTP server (127.0.0.1:8136) ---------- */

static int send_all(int fd, const void *buf, size_t len)
{
    const char *p = buf;
    while (len > 0) {
        ssize_t w = send(fd, p, len, 0);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return 0;
        p += w;
        len -= (size_t)w;
    }
    return 1;
}

static int parse_range_hdr(const char *hdr, size_t len, long long total, long long *start, long long *end)
{
    char val[128];
    if (!http_header(hdr, len, "Range", val, sizeof(val))) return 0;
    const char *p = val;
    if (strncasecmp(p, "bytes=", 6) != 0) return 0;
    p += 6;
    char *q = NULL;
    long long s = strtoll(p, &q, 10);
    if (q == p || s < 0 || s >= total) return -1;
    long long e = total - 1;
    if (*q == '-') {
        q++;
        if (isdigit((unsigned char)*q)) {
            long long req_e = strtoll(q, NULL, 10);
            if (req_e >= s && req_e < total) e = req_e;
        }
    }
    *start = s;
    *end = e;
    return 1;
}

/* Paused, on the way there, or coming back from it. */
static int parked_locked(int id)
{
    return g_running && g_st.id == id &&
           (g_st.state == ST_PAUSED || g_st.pause_req || (g_st.state == ST_PROBING && g_st.resuming));
}

/* An update after a restart: where its parts are has to be asked again first. */
static int unlisted_locked(int id)
{
    return g_running && g_st.id == id && !g_st.parts && (g_st.state == ST_PROBING || g_st.state == ST_PAUSED) && parts_is_list(g_st.orig_url);
}

/* A refused PS5 tries 6 times in about 3 seconds, then throws its half away. One that hears
 * nothing asks again every 2 minutes and keeps it (held for 15 minutes on 14.42, 30 December).
 * So a pause leaves its connections open and silent. Returns 0 once the PS5 hangs up. */
static int wait_parked_locked(client_t *cl, int id)
{
    while (parked_locked(id) || unlisted_locked(id)) {
        char c;
        cl->want_base = cl->cur_base = cl->end_base = -1;
        if (recv(cl->fd, &c, 1, MSG_PEEK | MSG_DONTWAIT) == 0) return 0;
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 200000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000L;
        }
        pthread_cond_timedwait(&g_cond, &g_lock, &ts);
    }
    return 1;
}

static void serve_client(client_t *cl)
{
    int fd = cl->fd;
    char *head = malloc(8192);
    if (!head) return;
    size_t n = 0;
    char *hdr_end = NULL;
    struct pollfd pfd = { fd, POLLIN, 0 };
    while (n < 8191 && poll(&pfd, 1, 5000) > 0) {
        ssize_t r = read(fd, head + n, 8191 - n);
        if (r <= 0) break;
        n += (size_t)r;
        head[n] = 0;
        if ((hdr_end = strstr(head, "\r\n\r\n")) != NULL) break;
    }
    if (!hdr_end) {
        free(head);
        return;
    }
    char method[8] = "", path[512] = "";
    if (sscanf(head, "%7s %511s", method, path) != 2) {
        free(head);
        return;
    }
    int is_head = !strcmp(method, "HEAD");
    if (!is_head && strcmp(method, "GET") != 0) {
        free(head);
        return;
    }

    int req_id = 0;
    char leaf[64] = "";
    if (sscanf(path, "/stream/%d/%63s", &req_id, leaf) != 2) {
        const char *nf = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(fd, nf, strlen(nf));
        free(head);
        return;
    }

    /* The PS5's installer puts words of its own behind every address, like "?downloadId=..." */
    leaf[strcspn(leaf, "?#")] = 0;

    pthread_mutex_lock(&g_lock);
    int is_paused = parked_locked(req_id);
    int valid = (req_id == g_st.id && g_st.size > 0 && (g_st.state == ST_STREAMING || g_st.state == ST_PROBING || g_st.state == ST_PAUSED));
    int after = req_id == g_st.id && g_st.state == ST_DONE;
    int temp_failed = (req_id == g_st.id && g_st.size > 0 && g_st.state == ST_FAILED);
    long long total = g_st.size;
    pthread_mutex_unlock(&g_lock);
    if (is_paused || temp_failed || after) {
        char rng[96] = "";
        http_header(head, (size_t)(hdr_end - head) + 4, "Range", rng, sizeof(rng));
        log_line("stream %d: the PS5 asked for %s while %s", req_id, rng[0] ? rng : "the whole package", is_paused ? "paused" : after ? "done" : "failed");
    }
    if (!valid) {
        const char *resp = temp_failed
            ? "HTTP/1.1 503 Service Unavailable\r\nRetry-After: 5\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
            : "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(fd, resp, strlen(resp));
        free(head);
        return;
    }

    /* An update from Sony: its list with our addresses, then each part by itself */
    pthread_mutex_lock(&g_lock);
    int is_list = parts_is_list(g_st.orig_url);
    int here = !unlisted_locked(req_id) || wait_parked_locked(cl, req_id);
    parts_t *parts = req_id == g_st.id ? parts_hold(g_st.parts) : NULL;
    pthread_mutex_unlock(&g_lock);
    long long base = 0;
    int part = -1;
    if (parts && (!strcmp(leaf, "pkg.json") || !strcmp(leaf, "chunk.crc"))) {
        jb_t b;
        char hdr[256], err[192] = "", *text = NULL;
        size_t len = 0;
        jb_init(&b);
        if (leaf[0] == 'p') parts_local(parts, g_port, req_id, &b);
        else text = parts_text(parts->crc_url, CRC_MAX, &len, err, sizeof(err));
        if (!text) len = b.len;
        const char *body = text ? text : b.buf, *type = leaf[0] == 'p' ? "application/json" : "application/octet-stream";
        int ok = body && len > 0 && !b.failed, hl;
        long long from = 0, to = (long long)len - 1;
        if (ok && parse_range_hdr(head, (size_t)(hdr_end - head) + 4, (long long)len, &from, &to) == 1)
            hl = snprintf(hdr, sizeof(hdr), "HTTP/1.1 206 Partial Content\r\nContent-Type: %s\r\nContent-Range: bytes %lld-%lld/%zu\r\n"
                          "Content-Length: %lld\r\nConnection: close\r\n\r\n", type, from, to, len, to - from + 1);
        else
            hl = snprintf(hdr, sizeof(hdr), "HTTP/1.1 %s\r\nContent-Type: %s\r\nAccept-Ranges: bytes\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                          ok ? "200 OK" : "502 Bad Gateway", type, ok ? len : (size_t)0);
        log_line("stream %d: the PS5 asked for %s (%zu B, %lld to %lld)%s%s", req_id, leaf, len, from, to, err[0] ? ": " : "", err);
        send_all(fd, hdr, (size_t)hl);
        if (ok && !is_head) send_all(fd, body + from, (size_t)(to - from + 1));
        free(text);
        jb_free(&b);
        parts_drop(parts);
        free(head);
        return;
    }
    if (parts && sscanf(leaf, "p%d.pkg", &part) == 1 && part >= 0 && part < parts->n) {
        base = parts->part[part].at;
        total = parts->part[part].size;
    } else if (is_list) {
        /* Never the wrong bytes: rather none, or none for now */
        const char *none = parts ? "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                                 : "HTTP/1.1 503 Service Unavailable\r\nRetry-After: 5\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        log_line("stream %d: the PS5 asked for \"%s\", which this update %s", req_id, leaf, parts ? "does not have" : "does not have yet");
        if (here) send_all(fd, none, strlen(none));
        parts_drop(parts);
        free(head);
        return;
    }
    parts_drop(parts);

    /* Serve pkg.json manifest */
    if (!strcmp(leaf, "pkg.json")) {
        char body[512], hdr[256];
        int bl = snprintf(body, sizeof(body),
                          "{\"originalFileSize\":%lld,\"packageDigest\":\"\",\"numberOfSplitFiles\":1,"
                          "\"pieces\":[{\"url\":\"http://127.0.0.1:%d/stream/%d/game.pkg\","
                          "\"fileOffset\":0,\"fileSize\":%lld,\"hashValue\":\"\"}]}",
                          total, g_port, req_id, total);
        int hl = snprintf(hdr, sizeof(hdr),
                          "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
                          bl);
        send_all(fd, hdr, (size_t)hl);
        if (!is_head) send_all(fd, body, (size_t)bl);
        free(head);
        return;
    }

    long long start = 0, end = total - 1;
    int rstat = parse_range_hdr(head, (size_t)(hdr_end - head) + 4, total, &start, &end);
    free(head);
    if (rstat < 0) {
        char hdr[160];
        int hl = snprintf(hdr, sizeof(hdr), "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */%lld\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", total);
        send_all(fd, hdr, (size_t)hl);
        return;
    }

    long long clen = end - start + 1;
    char hdr[320];
    int hl;
    if (rstat == 1) {
        hl = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 206 Partial Content\r\nContent-Type: application/octet-stream\r\n"
                      "Accept-Ranges: bytes\r\nContent-Range: bytes %lld-%lld/%lld\r\n"
                      "Content-Length: %lld\r\nConnection: close\r\n\r\n",
                      start, end, total, clen);
    } else {
        hl = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
                      "Accept-Ranges: bytes\r\nContent-Length: %lld\r\nConnection: close\r\n\r\n",
                      total);
    }
    if (!send_all(fd, hdr, (size_t)hl) || is_head) return;
    start += base;      /* from here on: where it is in the whole package */
    end += base;

    pthread_mutex_lock(&g_lock);
    if (!wait_parked_locked(cl, req_id)) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    long long aligned = (g_st.read_cursor / RING_CHUNK) * RING_CHUNK;
    long long win_bytes = (long long)(g_st.ring_n > 0 ? g_st.ring_n : MIN_RING_SLOTS) * RING_CHUNK;
    int out_of_win = (clen <= META_MAX_BYTES && (end < aligned || start >= aligned + win_bytes));
    int log_req = (g_st.id == req_id && (g_st.req_logged < 16 || start < aligned));
    int rn = log_req ? ++g_st.req_logged : 0;
    pthread_mutex_unlock(&g_lock);
    if (log_req) {
        log_line("stream %d: req #%d %s %lld-%lld (%lld B)", req_id, rn, is_head ? "HEAD" : "GET", start, end, clen);
    }
    if (out_of_win && start > 0) {
        if (clen <= META_CACHE_MAX) {
            unsigned char *hit = NULL;
            pthread_mutex_lock(&g_lock);
            if (g_st.id == req_id) {
                for (int i = 0; i < META_CACHE_N; i++) {
                    if (g_st.meta[i].buf && g_st.meta[i].start == start && g_st.meta[i].end == end) {
                        hit = malloc((size_t)clen);
                        if (hit) memcpy(hit, g_st.meta[i].buf, (size_t)clen);
                        break;
                    }
                }
            }
            pthread_mutex_unlock(&g_lock);
            if (hit) {
                send_all(fd, hit, (size_t)clen);
                free(hit);
                return;
            }
        }
        unsigned char *tmp = malloc((size_t)clen);
        char err[128] = "";
        if (tmp && fetch_range_exact(req_id, start, end, tmp, err, sizeof(err))) {
            send_all(fd, tmp, (size_t)clen);
            if (clen <= META_CACHE_MAX) {
                pthread_mutex_lock(&g_lock);
                if (g_st.id == req_id && g_st.has_ring) {
                    int idx = g_st.meta_next++ % META_CACHE_N;
                    free(g_st.meta[idx].buf);
                    g_st.meta[idx].buf = tmp;
                    g_st.meta[idx].start = start;
                    g_st.meta[idx].end = end;
                    tmp = NULL;
                }
                pthread_mutex_unlock(&g_lock);
            }
        }
        free(tmp);
        return;
    }

    long long cur = start;
    while (cur <= end) {
        int slot_i = -1;
        pthread_mutex_lock(&g_lock);
        int gone = !wait_parked_locked(cl, req_id);
        long long cbase = (cur / RING_CHUNK) * RING_CHUNK;
        long long coff = cur - cbase;
        if (gone || g_st.id != req_id || g_st.cancel || !g_running || g_st.state != ST_STREAMING) {
            cl->want_base = -1;
            cl->cur_base = -1;
            cl->end_base = -1;
            pthread_mutex_unlock(&g_lock);
            break;
        }
        cl->cur_base = cbase;
        cl->end_base = (end / RING_CHUNK) * RING_CHUNK;
        while (g_running && !g_st.cancel && g_st.id == req_id && g_st.state == ST_STREAMING && g_st.has_ring) {
            for (int i = 0; i < g_st.ring_n; i++) {
                if (g_st.slots[i].state == SL_READY && g_st.slots[i].base == cbase) {
                    slot_i = i;
                    break;
                }
            }
            if (slot_i >= 0) {
                g_st.slots[slot_i].refs++;
                cl->want_base = -1;
                break;
            }
            /* Cache miss: mark chunk as urgent; only realign sequential cursor if no other reader holds the window */
            cl->want_base = cbase;
            long long cur_aligned = (g_st.read_cursor / RING_CHUNK) * RING_CHUNK;
            long long cur_win = (long long)g_st.ring_n * RING_CHUNK;
            int other_in_win = 0;
            for (int i = 0; i < MAX_CLIENTS; i++) {
                if (&g_clients[i] != cl && g_clients[i].used && g_clients[i].cur_base >= 0 &&
                    g_clients[i].cur_base >= cur_aligned && g_clients[i].cur_base < cur_aligned + cur_win) {
                    other_in_win = 1;
                    break;
                }
            }
            if (!other_in_win && (cur < cur_aligned || cur >= cur_aligned + cur_win)) {
                g_st.read_cursor = cur;
            } else if (cur >= g_st.read_cursor && cur < cur_aligned + cur_win) {
                g_st.read_cursor = cur;
            }
            pthread_cond_broadcast(&g_cond);
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 200000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec++;
                ts.tv_nsec -= 1000000000L;
            }
            long long wt0 = now_ms();
            pthread_cond_timedwait(&g_cond, &g_lock, &ts);
            if (g_st.id == req_id) g_st.cli_wait_ms += now_ms() - wt0;
        }
        if (slot_i < 0) {
            cl->want_base = -1;
            cl->cur_base = -1;
            cl->end_base = -1;
            int parked = parked_locked(req_id);
            pthread_mutex_unlock(&g_lock);
            if (parked) continue;
            break;
        }
        unsigned char *src = g_st.slots[slot_i].buf + coff;
        long long avail = g_st.slots[slot_i].len - coff;
        long long rem = end - cur + 1;
        long long send_n = avail < rem ? avail : rem;
        pthread_mutex_unlock(&g_lock);

        long long st0 = now_ms();
        int sent_ok = send_n > 0 && send_all(fd, src, (size_t)send_n);
        long long sdur = now_ms() - st0;

        pthread_mutex_lock(&g_lock);
        if (g_st.id == req_id && g_st.has_ring) {
            if (sent_ok) {
                g_st.cli_send_ms += sdur;
                g_st.sent_bytes += send_n;
                if (cur + send_n > g_st.read_cursor &&
                    cur + send_n - g_st.read_cursor <= (long long)g_st.ring_n * RING_CHUNK) {
                    g_st.read_cursor = cur + send_n;
                }
            }
            g_st.slots[slot_i].refs--;
            pthread_cond_broadcast(&g_cond);
        }
        pthread_mutex_unlock(&g_lock);

        if (!sent_ok) break;
        cur += send_n;
    }
}

static void *client_thread(void *arg)
{
    client_t *cl = arg;
    serve_client(cl);
    pthread_mutex_lock(&g_lock);
    cl->want_base = -1;
    cl->cur_base = -1;
    cl->end_base = -1;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    close(cl->fd);
    cl->fd = -1;
    __atomic_store_n(&cl->done, 1, __ATOMIC_RELEASE);
    return NULL;
}

static void reap_clients(int wait_all)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!g_clients[i].used) continue;
        if (wait_all || __atomic_load_n(&g_clients[i].done, __ATOMIC_ACQUIRE)) {
            if (g_clients[i].started) pthread_join(g_clients[i].th, NULL);
            if (g_clients[i].fd >= 0) close(g_clients[i].fd);
            memset(&g_clients[i], 0, sizeof(g_clients[i]));
            g_clients[i].fd = -1;
            g_clients[i].want_base = -1;
            g_clients[i].cur_base = -1;
            g_clients[i].end_base = -1;
        }
    }
}

static void *accept_loop(void *arg)
{
    (void)arg;
    while (g_running) {
        reap_clients(0);
        struct pollfd p = { g_listen_fd, POLLIN, 0 };
        int r = poll(&p, 1, 250);
        if (r <= 0) continue;
        int c = accept(g_listen_fd, NULL, NULL);
        if (c < 0) continue;
        int one = 1;
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        int sndbuf = 1024 * 1024;
        setsockopt(c, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
        struct timeval tv = { .tv_sec = 15, .tv_usec = 0 };
        setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        tv.tv_sec = 10;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        int slot = -1;
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (!g_clients[i].used) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            close(c);
            continue;
        }
        pthread_mutex_lock(&g_lock);     /* the workers look at these */
        g_clients[slot].used = 1;
        g_clients[slot].fd = c;
        g_clients[slot].done = 0;
        g_clients[slot].want_base = -1;
        g_clients[slot].cur_base = -1;
        g_clients[slot].end_base = -1;
        pthread_mutex_unlock(&g_lock);
        if (!thread_start(&g_clients[slot].th, client_thread, &g_clients[slot], "strm_cli")) {
            close(c);
            g_clients[slot].used = 0;
            g_clients[slot].fd = -1;
        } else {
            g_clients[slot].started = 1;
        }
    }
    reap_clients(1);
    return NULL;
}

/* ---------- stream coordinator ---------- */

static void count_ring_locked(int *ready_mb, int *fetch_mb)
{
    long long floor = safe_floor_locked();
    int rn = 0, fn = 0;
    for (int i = 0; i < g_st.ring_n; i++) {
        slot_t *sl = &g_st.slots[i];
        if (sl->state == SL_READY && sl->base >= floor && !is_leftover_locked(sl, floor)) rn++;
        else if (sl->state == SL_FETCHING) fn++;
    }
    *ready_mb = rn * (RING_CHUNK / (1024 * 1024));
    *fetch_mb = fn * (RING_CHUNK / (1024 * 1024));
}

/* TorBox connections, by what they bring: a step up is measured, and taken back when it was not faster.
 * Returns the new number, or 0 to stay. */
static int tune_locked(long long now, int need_more, double *speed)
{
    if (g_st.tune_refused != g_st.refused_429 || g_st.rl_active) {
        /* note_rate_limit has already lowered it */
        g_st.tune_refused = g_st.refused_429;
        g_st.tune_prev = 0;
        g_st.tune_t = 0;
        return 0;
    }
    if (!g_st.tune_t) {
        g_st.tune_t = now;
        g_st.tune_measuring = 0;
        return 0;
    }
    if (now - g_st.tune_t < (g_st.tune_measuring ? TUNE_MS : TUNE_SETTLE_MS)) return 0;
    if (!g_st.tune_measuring) {
        g_st.tune_measuring = 1;
        g_st.tune_t = now;
        g_st.tune_bytes = __atomic_load_n(&g_st.rx_bytes, __ATOMIC_RELAXED);
        return 0;
    }
    *speed = (double)(__atomic_load_n(&g_st.rx_bytes, __ATOMIC_RELAXED) - g_st.tune_bytes) * 1000.0 / (double)(now - g_st.tune_t);
    g_st.tune_t = 0;
    if (g_st.tune_prev) {
        int back = g_st.tune_prev;
        g_st.tune_prev = 0;
        if (*speed < g_st.tune_base * TUNE_GAIN) {
            g_st.tune_hold_ms = now + TUNE_HOLD_MS;
            g_st.target_workers = back;
            return back;
        }
    }
    if (!need_more || now < g_st.tune_hold_ms || g_st.target_workers >= g_st.auto_cap || *speed <= 0) return 0;
    g_st.tune_base = *speed;
    g_st.tune_prev = g_st.target_workers;
    g_st.target_workers += TB_AUTO_STEP;
    if (g_st.target_workers > g_st.auto_cap) g_st.target_workers = g_st.auto_cap;
    return g_st.target_workers;
}

static void *coord_thread(void *arg)
{
    int stream_id = (int)(intptr_t)arg;
    char *url = malloc(HTTP_URL_MAX);
    char err[192] = "", cid[49] = "", name[256] = "", uri[256];
    long long size = 0;
    int workers_n = MAX_WORKERS;

    if (!url) {
        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id) {
            snprintf(g_st.error, sizeof(g_st.error), "out of memory");
            g_st.state = ST_FAILED;
            g_st.can_fallback = 1;
        }
        pthread_mutex_unlock(&g_lock);
        return NULL;
    }

    if (!resolve_upstream(stream_id, url, HTTP_URL_MAX, err, sizeof(err))) {
        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id) {
            fail_or_keep_locked(err[0] ? err : "failed to resolve link");
        }
        pthread_mutex_unlock(&g_lock);
        free(url);
        return NULL;
    }

    pthread_mutex_lock(&g_lock);
    size = g_st.size;
    snprintf(name, sizeof(name), "%s", g_st.name);
    workers_n = g_st.workers_n;
    int is_tb_src = is_torbox_source(g_st.orig_url);
    parts_t *parts = parts_hold(g_st.parts);     /* let go of right after the probe */
    int is_list = parts != NULL;
    pthread_mutex_unlock(&g_lock);

    /* Probe file size & range support; failover TorBox CDN if edge cache is warming or size drifts */
    http_info_t info;
    http_conn_t *pc = NULL;
    int ok_range = 0;
    long long expect_size = size;
    char skip_cdns[128] = "";
    char *final_url = malloc(HTTP_URL_MAX);
    if (final_url) final_url[0] = 0;
    int refusals = 0;
    for (int attempt = 0; ; attempt++) {
        memset(&info, 0, sizeof(info));
        if (final_url) final_url[0] = 0;
        if (parts) pc = http_get_parts(NULL, parts->part, parts->n, 0, 0, &info);
        else pc = http_get(url, 0, 0, 1, &g_st.opts, g_st.opts_site, &info, final_url, final_url ? HTTP_URL_MAX : 0);
        if (!pc) {
            /* A TorBox requestdl link can still fail before the normal stream
             * workers start. In that case the old path marked the install
             * failed immediately and never used the configured CDN failover.
             * Switch the account's CDN and resolve requestdl again while the
             * source identity and fresh-link capability are still available. */
            int refused = info.status == 429 || info.status == 503;
            if (refused && refusals < 12) {
                /* Busy, not broken: move to another server when there is one, or wait it out. */
                char fhost[128] = "", nhost[128] = "", chosen[16] = "", ferr[192] = "";
                int moved = 0;
                host_from_url(url, fhost, sizeof(fhost));
                for (int hop = 0; is_tb_src && hop < 5 && !moved; hop++) {
                    if (!tb_failover_cdn(fhost, skip_cdns, chosen, sizeof(chosen), ferr, sizeof(ferr))) {
                        skip_cdns[0] = 0;
                        break;
                    }
                    size_t slen = strlen(skip_cdns), clen = strlen(chosen);
                    if (clen > 0 && slen + (slen ? 1 : 0) + clen + 1 < sizeof(skip_cdns)) {
                        if (slen) skip_cdns[slen++] = ',';
                        memcpy(skip_cdns + slen, chosen, clen + 1);
                    }
                    if (!resolve_upstream(stream_id, url, HTTP_URL_MAX, err, sizeof(err))) break;
                    host_from_url(url, nhost, sizeof(nhost));
                    moved = strcasecmp(nhost, fhost) != 0;
                }
                refusals++;
                log_line("stream %d: %s is busy (HTTP %d), %s", stream_id, fhost, info.status, moved ? "using another server" : "waiting 20 s");
                int stop = 0;
                for (int t = 0; t < (moved ? 1 : 80) && !stop; t++) {
                    sleep_ms(250);
                    pthread_mutex_lock(&g_lock);
                    stop = g_st.id != stream_id || g_st.cancel || !g_running;
                    pthread_mutex_unlock(&g_lock);
                }
                if (!stop) {
                    attempt--;
                    continue;
                }
                pthread_mutex_lock(&g_lock);
                if (g_st.id == stream_id) {
                    if (g_st.pause_req || g_st.inst_bytes > 0) {
                        g_st.state = ST_PAUSED;
                        g_st.resuming = 0;
                        save_stream_locked();
                    } else {
                        g_st.state = ST_CANCELLED;
                    }
                    g_st.pause_req = 0;
                    g_st.can_fallback = 1;
                }
                pthread_mutex_unlock(&g_lock);
                parts_drop(parts);
                free(final_url);
                free(url);
                return NULL;
            }
            if (is_tb_src && info.status == 0 && attempt < 2) {
                char fhost[128] = "", chosen[16] = "", ferr[192] = "";
                host_from_url(url, fhost, sizeof(fhost));
                log_line("stream %d: TorBox CDN %s did not answer during probe; switching CDN (%d/2)",
                         stream_id, fhost[0] ? fhost : "cdn", attempt + 1);
                if (tb_failover_cdn(fhost, skip_cdns, chosen, sizeof(chosen), ferr, sizeof(ferr))) {
                    size_t slen = strlen(skip_cdns), clen = strlen(chosen);
                    if (clen > 0 && slen + (slen ? 1 : 0) + clen + 1 < sizeof(skip_cdns)) {
                        if (slen) skip_cdns[slen++] = ',';
                        memcpy(skip_cdns + slen, chosen, clen + 1);
                    }
                    sleep_ms(1200);
                    if (resolve_upstream(stream_id, url, HTTP_URL_MAX, err, sizeof(err))) continue;
                    snprintf(info.error, sizeof(info.error), "%s", err[0] ? err : "could not resolve a new TorBox CDN link");
                    log_line("stream %d: link resolve failed after probe CDN switch (%s)", stream_id, info.error);
                } else {
                    log_line("stream %d: probe CDN failover failed (%s)", stream_id, ferr[0] ? ferr : "no alternative");
                }
            }
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) {
                fail_or_keep_locked(info.error[0] ? info.error : "no answer from server");
            }
            pthread_mutex_unlock(&g_lock);
            parts_drop(parts);
            free(final_url);
            free(url);
            return NULL;
        }
        ok_range = info.status == 206 && info.range_total > 0;
        int truncated = is_tb_src && expect_size > 0 && ok_range && info.range_total < expect_size - (1024LL * 1024);
        int bad_cdn = info.cache_warming || truncated;
        if (is_tb_src && bad_cdn && attempt < 2) {
            char fhost[128] = "", chosen[16] = "", ferr[192] = "";
            host_from_url(url, fhost, sizeof(fhost));
            log_line("stream %d: TorBox CDN %s %s (got %lld, expect %lld), switching CDN (%d/2)",
                     stream_id, fhost[0] ? fhost : "cdn", info.cache_warming ? "cache warming" : "size mismatch",
                     ok_range ? info.range_total : -1LL, expect_size, attempt + 1);
            http_close(pc);
            pc = NULL;
            if (!tb_failover_cdn(fhost, skip_cdns, chosen, sizeof(chosen), ferr, sizeof(ferr))) {
                log_line("stream %d: TorBox CDN failover failed (%s)", stream_id, ferr[0] ? ferr : "no alternative");
                break;
            }
            size_t slen = strlen(skip_cdns), clen = strlen(chosen);
            if (clen > 0 && slen + (slen ? 1 : 0) + clen + 1 < sizeof(skip_cdns)) {
                if (slen) skip_cdns[slen++] = ',';
                memcpy(skip_cdns + slen, chosen, clen + 1);
            }
            sleep_ms(1200);
            if (!resolve_upstream(stream_id, url, HTTP_URL_MAX, err, sizeof(err))) {
                log_line("stream %d: resolve failed after CDN switch (%s)", stream_id, err[0] ? err : "unknown");
                break;
            }
            continue;
        }
        break;
    }
    parts_drop(parts);
    int truncated = is_tb_src && expect_size > 0 && ok_range && info.range_total < expect_size - (1024LL * 1024);
    if (!pc || info.cache_warming || truncated) {
        if (pc) http_close(pc);
        free(final_url);
        free(url);
        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id) {
            if (info.cache_warming) {
                snprintf(g_st.error, sizeof(g_st.error), "cdn cache warming: server returned incomplete size");
            } else if (truncated) {
                snprintf(g_st.error, sizeof(g_st.error),
                         "resume blocked: the file size changed on the server (was %.2f GB, now %.2f GB)",
                         expect_size / (1024.0 * 1024.0 * 1024.0), info.range_total / (1024.0 * 1024.0 * 1024.0));
            } else {
                snprintf(g_st.error, sizeof(g_st.error), "cdn cache warming: server returned incomplete size");
            }
            g_st.state = ST_FAILED;
            g_st.can_fallback = 1;
        }
        pthread_mutex_unlock(&g_lock);
        return NULL;
    }
    if (expect_size > 0 && ok_range && info.range_total != expect_size) {
        log_line("stream %d: server size %lld differs from expected %lld, using server size",
                 stream_id, info.range_total, expect_size);
    }
    if (ok_range) size = info.range_total;
    if (!name[0] && info.filename[0]) fs_clean_name(info.filename, name, sizeof(name));
    http_close(pc);
    /* Pin post-redirect final URL (e.g. AllDebrid 301 -> edge CDN) so workers reuse keep-alive sockets */
    if (final_url && final_url[0] && strcmp(final_url, url) != 0) {
        char fhost[128] = "";
        host_from_url(final_url, fhost, sizeof(fhost));
        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id) snprintf(g_st.active_url, sizeof(g_st.active_url), "%s", final_url);
        pthread_mutex_unlock(&g_lock);
        log_line("stream %d: pinned post-redirect CDN host %s", stream_id, fhost[0] ? fhost : "cdn");
    }
    free(final_url);
    free(url);

    if (!ok_range || size <= 0) {
        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id) {
            snprintf(g_st.error, sizeof(g_st.error), "server does not support byte ranges for streaming");
            g_st.state = ST_FAILED;
            g_st.can_fallback = 1;
        }
        pthread_mutex_unlock(&g_lock);
        return NULL;
    }

    pthread_mutex_lock(&g_lock);
    if (g_st.id != stream_id || g_st.cancel) {
        pthread_mutex_unlock(&g_lock);
        return NULL;
    }
    g_st.size = size;
    if (name[0]) snprintf(g_st.name, sizeof(g_st.name), "%s", name);
    if (!alloc_ring_locked()) {
        snprintf(g_st.error, sizeof(g_st.error), "not enough RAM for streaming buffer");
        g_st.state = ST_FAILED;
        g_st.can_fallback = 1;
        pthread_mutex_unlock(&g_lock);
        return NULL;
    }
    g_st.state = ST_STREAMING;
    g_st.started_ms = g_st.spd_t = g_st.net_spd_t = g_st.wr_spd_t = now_ms();
    g_st.auto_next_ms = g_st.started_ms + AUTO_STEP_MS;
    g_st.auto_refused_mark = g_st.refused_429;
    g_st.spd_bytes = g_st.net_spd_bytes = g_st.wr_spd_bytes = 0;
    int ring_mb = (g_st.ring_n * (RING_CHUNK / (1024 * 1024)));
    int tgt_w = g_st.target_workers, is_auto = g_st.auto_conns;
    int is_resuming = g_st.resuming;
    char prev_cid[49] = "";
    long long prev_inst = g_st.inst_bytes;
    if (is_resuming) {
        snprintf(prev_cid, sizeof(prev_cid), "%s", g_st.content_id);
        g_st.read_cursor = prev_inst > 0 ? prev_inst : 0;
        g_st.resuming = 0;
    }
    save_stream_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("stream %d: allocated %d MiB RAM ring (%d slots), %s target=%d%s", stream_id, ring_mb, g_st.ring_n,
             is_auto ? "auto" : "fixed", tgt_w, is_resuming ? " (resuming)" : "");

    memset(g_worker_started, 0, sizeof(g_worker_started));
    for (int i = 0; i < workers_n; i++) {
        char wn[12];
        snprintf(wn, sizeof(wn), "strm_w%d", i + 1);
        g_wargs[i].stream_id = stream_id;
        g_wargs[i].idx = i;
        g_worker_started[i] = thread_start(&g_worker_th[i], worker_fn, &g_wargs[i], wn);
    }

    int accepted = 0;
    /* From the bare package the PS5 would keep a store game as a sideloaded one, so an update only goes by its list. */
    snprintf(uri, sizeof(uri), "http://127.0.0.1:%d/stream/%d/%s", g_port, stream_id, is_list ? "pkg.json" : "game.pkg");
    if (is_resuming && prev_cid[0]) {
        char pstat[24] = "";
        long long pgot = 0, ptotal = 0;
        unsigned pecode = 0;
        int asked = ask_ps5(stream_id, prev_cid, pstat, sizeof(pstat), &pgot, &ptotal, &pecode);
        log_line("stream %d: on resume the PS5 says %s, error 0x%08x, has %lld of %lld (0x%08x)", stream_id, pstat, pecode, pgot, ptotal, (unsigned)asked);
        if (asked == 0 && pecode == 0 &&
            (!strcasecmp(pstat, "transferring") || !strcasecmp(pstat, "promoting") || !strcasecmp(pstat, "downloading") || !strcasecmp(pstat, "installing") || !strcasecmp(pstat, "playable"))) {
            accepted = 1;
            snprintf(cid, sizeof(cid), "%s", prev_cid);
            log_line("stream %d: attached to existing PS5 install %s (%s, %lld/%lld B)", stream_id, prev_cid, pstat, pgot, ptotal);
        }
    }
    if (!accepted && is_resuming && is_list && has_landed(name)) {
        accepted = 1;       /* it finished meanwhile */
        snprintf(cid, sizeof(cid), "%s", prev_cid);
    }
    if (!accepted) {
        if (!is_resuming) {
            int existed = 1;
            for (const char *p = is_list ? "" : name; *p; p++) {
                if ((!strncasecmp(p, "PPSA", 4) || !strncasecmp(p, "CUSA", 4)) &&
                    isdigit((unsigned char)p[4]) && isdigit((unsigned char)p[5]) &&
                    isdigit((unsigned char)p[6]) && isdigit((unsigned char)p[7]) && isdigit((unsigned char)p[8])) {
                    char tid[10];
                    memcpy(tid, p, 9);
                    tid[9] = 0;
                    for (int k = 0; k < 4; k++) tid[k] = (char)toupper((unsigned char)tid[k]);
                    existed = pkg_is_title_installed(tid, NULL, 0);
                    break;
                }
            }
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) g_st.existed_before = existed;
            pthread_mutex_unlock(&g_lock);
        }
        if (is_resuming) {
            /* The PS5 dropped its half, so it reads the package from the start. Say so. */
            log_line("stream %d: the PS5 no longer has this install, starting it over", stream_id);
            pthread_mutex_lock(&g_lock);
            if (g_st.id == stream_id) g_st.inst_bytes = g_st.sent_bytes = g_st.read_cursor = 0;
            pthread_mutex_unlock(&g_lock);
            prev_inst = 0;
        }
        long long req_size = (is_resuming && prev_inst > 0 && size > prev_inst) ? size - prev_inst : size;
        accepted = pkg_install_url(uri, name, req_size, cid, sizeof(cid), err, sizeof(err));
        if (!accepted && !is_list && !strstr(err, "space")) {
            log_line("stream %d: direct URI rejected (%s), trying pkg.json manifest", stream_id, err);
            snprintf(uri, sizeof(uri), "http://127.0.0.1:%d/stream/%d/pkg.json", g_port, stream_id);
            accepted = pkg_install_url(uri, name, req_size, cid, sizeof(cid), err, sizeof(err));
        }
        if (!accepted && is_resuming && prev_cid[0]) {
            char pstat[24] = "";
            long long pgot = 0, ptotal = 0;
            unsigned pecode = 0;
            if (pkg_poll_url(prev_cid, pstat, sizeof(pstat), &pgot, &ptotal, &pecode) == 0 &&
                pstat[0] && strcasecmp(pstat, "none") != 0) {
                log_line("stream %d: resume re-register refused (%s), keeping proxy alive for %s (%s)", stream_id, err, prev_cid, pstat);
                snprintf(cid, sizeof(cid), "%s", prev_cid);
                accepted = 1;
            }
        }
    }

    if (!accepted) {
        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id && !g_st.cancel) {
            snprintf(g_st.error, sizeof(g_st.error), "%s%s", is_list ? "The PS5 did not start this update: " : "", err[0] ? err : "installer refused stream");
            g_st.state = ST_FAILED;
            g_st.can_fallback = 1;
        }
        pthread_cond_broadcast(&g_cond);
        pthread_mutex_unlock(&g_lock);
    } else {
        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id) {
            snprintf(g_st.content_id, sizeof(g_st.content_id), "%s", cid);
            g_st.auto_next_ms = now_ms() + AUTO_STEP_MS;
            g_st.diag_last_ms = now_ms();
            g_st.diag_wait_mark = g_st.diag_send_mark = 0;
            g_st.auto_wait_mark = 0;
            g_st.auto_prev_spd = 0;
            snprintf(g_st.bottleneck, sizeof(g_st.bottleneck), "balanced");
            save_stream_locked();
        }
        int log_tgt = g_st.target_workers;
        pthread_mutex_unlock(&g_lock);
        log_line("stream %d: streaming %s (%lld bytes) via %s (target %d / pool %d)", stream_id, name, size, uri, log_tgt, workers_n);

        long long last_net_b = 0, last_net_ms = now_ms(), last_save_ms = now_ms();
        long long read_mark = -1, read_ms = now_ms();
        for (;;) {
            sleep_ms(POLL_INST_MS);
            pthread_mutex_lock(&g_lock);
            int cur_state = g_st.state;
            int cancel = g_st.cancel || !g_running || g_st.id != stream_id;
            long long now = now_ms();
            if (g_st.net_bytes > last_net_b) {
                last_net_b = g_st.net_bytes;
                last_net_ms = now;
            }
            long long prog = g_st.sent_bytes > 0 ? g_st.sent_bytes : g_st.net_bytes;
            if (prog < g_st.spd_bytes) {
                g_st.spd_bytes = prog;
                g_st.spd_t = now;
            }
            long long dt = now - g_st.spd_t;
            if (dt >= 900) {
                double inst = (double)(prog - g_st.spd_bytes) * 1000.0 / (double)dt;
                g_st.speed = g_st.speed > 0 ? g_st.speed * 0.6 + inst * 0.4 : inst;
                g_st.spd_bytes = prog;
                g_st.spd_t = now;
            }
            if (g_st.net_bytes < g_st.net_spd_bytes) {
                g_st.net_spd_bytes = g_st.net_bytes;
                g_st.net_spd_t = now;
            } else {
                long long net_dt = now - g_st.net_spd_t;
                if (net_dt >= 900) {
                    long long dnet = g_st.net_bytes - g_st.net_spd_bytes;
                    if (dnet > 0) {
                        double inst_net = (double)dnet * 1000.0 / (double)net_dt;
                        g_st.net_speed = g_st.net_speed > 0 ? g_st.net_speed * 0.6 + inst_net * 0.4 : inst_net;
                        g_st.net_spd_bytes = g_st.net_bytes;
                        g_st.net_spd_t = now;
                    } else if (net_dt >= 3500) {
                        g_st.net_speed *= 0.5;
                        if (g_st.net_speed < 1024.0) g_st.net_speed = 0;
                        g_st.net_spd_t = now;
                    }
                }
            }
            long long wb = g_st.inst_bytes > 0 ? g_st.inst_bytes : g_st.sent_bytes;
            if (wb < g_st.wr_spd_bytes) {
                g_st.wr_spd_bytes = wb;
                g_st.wr_spd_t = now;
            } else {
                long long wr_dt = now - g_st.wr_spd_t;
                if (wr_dt >= 900) {
                    long long dwr = wb - g_st.wr_spd_bytes;
                    if (dwr > 0) {
                        double inst_wr = (double)dwr * 1000.0 / (double)wr_dt;
                        g_st.write_speed = g_st.write_speed > 0 ? g_st.write_speed * 0.6 + inst_wr * 0.4 : inst_wr;
                        g_st.wr_spd_bytes = wb;
                        g_st.wr_spd_t = now;
                    } else if (wr_dt >= 3500) {
                        g_st.write_speed *= 0.5;
                        if (g_st.write_speed < 1024.0) g_st.write_speed = 0;
                        g_st.wr_spd_t = now;
                    }
                }
            }
            long long elapsed = now - g_st.started_ms;
            if (elapsed > 0) g_st.avg = (double)prog * 1000.0 / (double)elapsed;
            if (dt >= 900) {
                long long done_b = g_st.inst_bytes > 0 ? g_st.inst_bytes : g_st.sent_bytes;
                g_st.eta_s = time_left(&g_st.pace, now, prog, g_st.size - done_b, g_st.eta_s);
            }
            int step_from = 0, step_to = 0;
            double step_spd = 0;
            int need_pool = g_st.workers_n > MAX_WORKERS ? MAX_WORKERS : g_st.workers_n;
            int by_speed = is_torbox_source(g_st.orig_url);
            if (g_st.auto_conns && by_speed && cur_state == ST_STREAMING && !cancel) {
                int rmb = 0, fmb = 0, from = g_st.target_workers;
                count_ring_locked(&rmb, &fmb);
                int to = tune_locked(now, rmb < (g_st.ring_n - 8) * (RING_CHUNK / (1024 * 1024)), &step_spd);
                if (to) {
                    step_from = from;
                    step_to = to;
                    step_spd /= 1048576.0;
                    if (to + 1 > g_st.workers_n) g_st.workers_n = to + 1;     /* and the one that rescues */
                    need_pool = g_st.workers_n > MAX_WORKERS ? MAX_WORKERS : g_st.workers_n;
                    pthread_cond_broadcast(&g_cond);
                }
            } else if (g_st.auto_conns && cur_state == ST_STREAMING && now >= g_st.auto_next_ms) {
                int ready_n = 0;
                long long fl = safe_floor_locked();
                for (int i = 0; i < g_st.ring_n; i++) {
                    if (g_st.slots[i].state == SL_READY && g_st.slots[i].base >= fl && !is_leftover_locked(&g_st.slots[i], fl)) ready_n++;
                }
                long long step_wait = g_st.cli_wait_ms - g_st.auto_wait_mark;
                g_st.auto_wait_mark = g_st.cli_wait_ms;
                int need_more = (ready_n < g_st.ring_n - 8) || (step_wait >= 800);
                if (g_st.sent_bytes >= 16LL * 1024 * 1024 &&
                    g_st.refused_429 == g_st.auto_refused_mark && g_st.target_workers < g_st.auto_cap &&
                    need_more) {
                    int inc = 4;
                    g_st.auto_prev_spd = g_st.net_speed > 0 ? g_st.net_speed : g_st.speed;
                    step_from = g_st.target_workers;
                    g_st.target_workers += inc;
                    if (g_st.target_workers > g_st.auto_cap) g_st.target_workers = g_st.auto_cap;
                    if (g_st.target_workers > g_st.workers_n) g_st.workers_n = g_st.target_workers;
                    need_pool = g_st.workers_n > MAX_WORKERS ? MAX_WORKERS : g_st.workers_n;
                    step_to = g_st.target_workers;
                    step_spd = (g_st.net_speed > 0 ? g_st.net_speed : g_st.speed) / 1048576.0;
                    pthread_cond_broadcast(&g_cond);
                }
                g_st.auto_refused_mark = g_st.refused_429;
                g_st.auto_next_ms = now + AUTO_STEP_MS;
            }
            int is_tb_now = is_torbox_active_locked();
            int is_rd_ad_now = !is_tb_now && (is_rd_source(g_st.orig_url) || is_ad_source(g_st.orig_url) ||
                                              !strncmp(g_st.source_kind, "rd_", 3) || !strcmp(g_st.source_kind, "alldebrid"));
            int need_refresh = (cur_state == ST_STREAMING && !cancel && is_tb_now &&
                                g_st.last_refresh_ms > 0 && now - g_st.last_refresh_ms >= TB_REFRESH_MS);
            int need_rd_refresh = (cur_state == ST_STREAMING && !cancel && is_rd_ad_now &&
                                   g_st.last_refresh_ms > 0 && now - g_st.last_refresh_ms >= RD_REFRESH_MS);
            int need_failover = (cur_state == ST_STREAMING && !cancel && is_tb_now &&
                                 last_net_b > 0 && now - last_net_ms >= CDN_STALL_MS &&
                                 !g_st.failover_in_progress &&
                                 (g_st.last_failover_ms == 0 || now - g_st.last_failover_ms >= CDN_FAILOVER_COOLDOWN_MS));
            int need_rd_stall = (cur_state == ST_STREAMING && !cancel && is_rd_ad_now &&
                                 last_net_b > 0 && now - last_net_ms >= CDN_STALL_MS &&
                                 (g_st.last_failover_ms == 0 || now - g_st.last_failover_ms >= CDN_FAILOVER_COOLDOWN_MS));
            if (need_refresh || need_rd_refresh) g_st.last_refresh_ms = now;
            if (need_rd_stall) g_st.last_failover_ms = now;
            int log_diag = 0, d_rmb = 0, d_fmb = 0, d_buf = 0, d_act = 0, d_tgt = 0;
            long long d_wait = 0, d_send = 0;
            double d_net_mbs = 0, d_wr_mbs = 0;
            char d_bn[16] = "balanced";
            if (cur_state == ST_STREAMING && !cancel && now - g_st.diag_last_ms >= 5000) {
                long long dw = g_st.cli_wait_ms - g_st.diag_wait_mark;
                long long ds = g_st.cli_send_ms - g_st.diag_send_mark;
                int rmb = 0, fmb = 0;
                count_ring_locked(&rmb, &fmb);
                if (dw > ds * 2 && dw >= 1000) snprintf(g_st.bottleneck, sizeof(g_st.bottleneck), "network");
                else if (rmb >= 64 && ds > dw * 2 && ds >= 1000) snprintf(g_st.bottleneck, sizeof(g_st.bottleneck), "ps5");
                else snprintf(g_st.bottleneck, sizeof(g_st.bottleneck), "balanced");
                if (now - g_st.diag_last_ms >= 30000) {
                    log_diag = 1;
                    d_rmb = rmb; d_fmb = fmb;
                    d_buf = g_st.alloc_buf_mb;
                    d_wait = dw; d_send = ds;
                    d_act = g_st.active_workers; d_tgt = g_st.target_workers;
                    d_net_mbs = g_st.net_speed / 1048576.0;
                    d_wr_mbs = g_st.write_speed / 1048576.0;
                    snprintf(d_bn, sizeof(d_bn), "%s", g_st.bottleneck);
                    g_st.diag_last_ms = now;
                    g_st.diag_wait_mark = g_st.cli_wait_ms;
                    g_st.diag_send_mark = g_st.cli_send_ms;
                }
            }
            if (cur_state == ST_STREAMING && !cancel && now - last_save_ms >= 15000) {
                last_save_ms = now;
                save_stream_locked();
            }
            pthread_mutex_unlock(&g_lock);
            while (workers_n < need_pool && workers_n < MAX_WORKERS && !cancel && cur_state == ST_STREAMING) {
                char wn[12];
                snprintf(wn, sizeof(wn), "strm_w%d", workers_n + 1);
                g_wargs[workers_n].stream_id = stream_id;
                g_wargs[workers_n].idx = workers_n;
                g_worker_started[workers_n] = thread_start(&g_worker_th[workers_n], worker_fn, &g_wargs[workers_n], wn);
                workers_n++;
            }
            if (log_diag) {
                log_line("stream %d: diag net=%.1f MB/s write=%.1f MB/s buf=%d/%d MB ready (%d MB fetch) wait=%lldms send=%lldms active=%d/%d (%s)",
                         stream_id, d_net_mbs, d_wr_mbs, d_rmb, d_buf, d_fmb, d_wait, d_send, d_act, d_tgt, d_bn);
            }
            if (step_to != step_from) {
                log_line("stream %d: auto conns %d -> %d (%.1f MB/s)", stream_id, step_from, step_to, step_spd);
            }
            if (cancel || cur_state != ST_STREAMING) break;
            if (need_failover) {
                try_cdn_failover(stream_id, NULL, 0, 1);
                pthread_mutex_lock(&g_lock);
                if (g_st.id == stream_id) g_st.sess_gen++;
                pthread_cond_broadcast(&g_cond);
                pthread_mutex_unlock(&g_lock);
                last_net_ms = now_ms();
            } else if (need_rd_stall) {
                char *fresh = malloc(HTTP_URL_MAX);
                if (fresh) {
                    char rerr[192] = "";
                    int ok_r = resolve_upstream(stream_id, fresh, HTTP_URL_MAX, rerr, sizeof(rerr));
                    pthread_mutex_lock(&g_lock);
                    if (g_st.id == stream_id) {
                        g_st.sess_gen++;
                        g_st.rate_limit_until = 0;
                        g_st.net_fail_streak = 0;
                        if (g_st.auto_conns && g_st.target_workers > 8) {
                            g_st.target_workers = 8;
                            if (g_st.auto_cap > 12) g_st.auto_cap = 12;
                        }
                        pthread_cond_broadcast(&g_cond);
                    }
                    pthread_mutex_unlock(&g_lock);
                    log_line("stream %d: stalled 15s on Debrid, reset sockets & %s (%s)",
                             stream_id, ok_r ? "refreshed link" : "kept link", ok_r ? "ok" : rerr);
                    free(fresh);
                }
                last_net_ms = now_ms();
            } else if (need_refresh || need_rd_refresh) {
                char *fresh = malloc(HTTP_URL_MAX);
                if (fresh) {
                    char rerr[192] = "";
                    if (resolve_upstream(stream_id, fresh, HTTP_URL_MAX, rerr, sizeof(rerr))) {
                        log_line("stream %d: proactively refreshed %s link", stream_id, need_refresh ? "TorBox (7 min)" : "Debrid (20 min)");
                    } else {
                        pthread_mutex_lock(&g_lock);
                        if (g_st.id == stream_id) g_st.last_refresh_ms = now_ms() - (need_refresh ? TB_REFRESH_MS : RD_REFRESH_MS) + 30000;
                        pthread_mutex_unlock(&g_lock);
                        log_line("stream %d: proactive link refresh failed (%s), retrying in 30s", stream_id, rerr);
                    }
                    free(fresh);
                }
            }

            char status[24] = "";
            long long got = 0, total = 0;
            unsigned ecode = 0;
            int asked = ask_ps5(stream_id, cid, status, sizeof(status), &got, &total, &ecode);
            int landed = is_list && has_landed(name);
            if (landed) ecode = 0;
            else if (asked != 0) continue;

            pthread_mutex_lock(&g_lock);
            if (g_st.id != stream_id) {
                pthread_mutex_unlock(&g_lock);
                break;
            }
            /* Of an update the PS5 says "playable" and "all there" from the first second on, as the game is. So what counts
             * is what it has read, and whether it reads on. */
            if (is_list) {
                int reading = g_st.sent_bytes != read_mark;
                for (int i = 0; i < MAX_CLIENTS; i++) reading |= g_clients[i].used && (g_clients[i].cur_base >= 0 || g_clients[i].want_base >= 0);
                if (reading) { read_mark = g_st.sent_bytes; read_ms = now_ms(); }
                got = g_st.sent_bytes < g_st.size ? g_st.sent_bytes : g_st.size;
            }
            if (got > g_st.inst_bytes) g_st.inst_bytes = got;
            if (total > 0 && g_st.size <= 0) g_st.size = total;
            /* It can give up without saying why. */
            if (!landed && (ecode != 0 || !strcasecmp(status, "error"))) {
                if (ecode) snprintf(g_st.error, sizeof(g_st.error), "installer error 0x%08x", ecode);
                else snprintf(g_st.error, sizeof(g_st.error), "installer gave up on this package");
                g_st.state = ST_FAILED;
                g_st.can_fallback = 1;
                pthread_cond_broadcast(&g_cond);
                pthread_mutex_unlock(&g_lock);
                notify_ps5(ui_text(UI_PKG_FAILED), name);
                break;
            }
            int whole = g_st.sent_bytes >= g_st.size - g_st.size / 50;
            if (is_list && !landed && now_ms() - read_ms >= UPDATE_GIVE_UP_MS && (whole || g_st.sent_bytes < UPDATE_HEAD)) {
                snprintf(g_st.error, sizeof(g_st.error), whole ? "installer has the whole update, but the PS5 still shows the old version. Look in its Downloads"
                                                               : "installer stopped reading this update and did not say why");
                g_st.state = ST_FAILED;
                pthread_cond_broadcast(&g_cond);
                pthread_mutex_unlock(&g_lock);
                notify_ps5(ui_text(UI_PKG_FAILED), name);
                break;
            }
            int done = is_list ? landed && now_ms() - read_ms >= PLAYABLE_MS : !strcasecmp(status, "completed");
            int playable = !is_list && !strcasecmp(status, "playable") && total > 0 && got >= total;
            if (playable && !g_st.playable_ms) g_st.playable_ms = now_ms();
            if (done || (playable && now_ms() - g_st.playable_ms >= PLAYABLE_MS)) {
                long long el_s = g_st.started_ms > 0 ? (now_ms() - g_st.started_ms) / 1000 : 0;
                long long fsize = g_st.size > 0 ? g_st.size : got;
                g_st.state = ST_DONE;
                g_st.inst_bytes = fsize;
                g_st.elapsed_s = el_s;
                g_st.eta_s = -1;
                g_st.speed = 0;
                clear_stream_file();
                pthread_cond_broadcast(&g_cond);
                pthread_mutex_unlock(&g_lock);
                history_add_timed(0, name, "", fsize, 1, el_s, 1);
                log_line("stream %d: done (%s, %lld s, the PS5 read %lld of %lld)", stream_id, name, el_s, g_st.sent_bytes, fsize);
                notify_ps5(ui_text(UI_PKG_DONE), name);
                break;
            }
            pthread_mutex_unlock(&g_lock);
        }
    }

    pthread_mutex_lock(&g_lock);
    if (g_st.id == stream_id && g_st.pause_req) {
        g_st.state = ST_PAUSED;
        watch_paused(stream_id);
        g_st.can_fallback = g_st.orig_url[0] != 0;
        g_st.pause_req = 0;
        save_stream_locked();
    } else if (g_st.id == stream_id && g_st.cancel && g_st.state != ST_PAUSED) {
        g_st.state = ST_CANCELLED;
        g_st.can_fallback = g_st.orig_url[0] != 0;
        clear_stream_file();
    }
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);

    for (int i = 0; i < MAX_WORKERS; i++) {
        if (g_worker_started[i]) {
            pthread_join(g_worker_th[i], NULL);
            g_worker_started[i] = 0;
        }
    }
    http_log_pools();
    pthread_mutex_lock(&g_lock);
    /* A connection may still be sending from the buffer. */
    for (int busy = 1, n = 0; busy && n < 160; n++) {
        busy = 0;
        for (int i = 0; i < g_st.ring_n; i++) busy |= g_st.slots[i].refs > 0;
        if (!busy) break;
        pthread_mutex_unlock(&g_lock);
        sleep_ms(100);
        pthread_mutex_lock(&g_lock);
    }
    free_ring_locked();
    g_st.speed = 0;
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

/* ---------- public API ---------- */

int stream_init(int port, const char *state_dir)
{
    g_port = port;
    memset(&g_st, 0, sizeof(g_st));
    g_st.next_id = 1;
    if (state_dir && state_dir[0]) snprintf(g_state_file, sizeof(g_state_file), "%s/stream.json", state_dir);
    else g_state_file[0] = 0;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        g_clients[i].fd = -1;
        g_clients[i].want_base = -1;
        g_clients[i].cur_base = -1;
    }
    pthread_mutex_lock(&g_lock);
    load_stream_locked();
    pthread_mutex_unlock(&g_lock);

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 0;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons((uint16_t)port);
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0 || listen(fd, 16) != 0) {
        log_line("stream: cannot listen on 127.0.0.1:%d (%s)", port, strerror(errno));
        close(fd);
        return 0;
    }
    g_listen_fd = fd;
    g_running = 1;
    g_accept_started = thread_start(&g_accept_th, accept_loop, NULL, "stream");
    if (!g_accept_started) {
        g_running = 0;
        close(g_listen_fd);
        g_listen_fd = -1;
        return 0;
    }
    log_line("stream: loopback proxy ready on 127.0.0.1:%d", port);
    if (g_st.state == ST_PAUSED) watch_paused(g_st.id);
    return 1;
}

static void stop_current_coord(void)
{
    pthread_t th;
    int join = 0;
    pthread_mutex_lock(&g_lock);
    g_st.cancel = 1;
    pthread_cond_broadcast(&g_cond);
    if (g_st.coord_started) {
        th = g_st.coord_th;
        g_st.coord_started = 0;
        join = 1;
    }
    pthread_mutex_unlock(&g_lock);
    if (join) pthread_join(th, NULL);
}

void stream_stop(void)
{
    if (!g_running) return;
    pthread_mutex_lock(&g_lock);
    if (g_st.state == ST_STREAMING || g_st.state == ST_PROBING) g_st.pause_req = 1;
    pthread_mutex_unlock(&g_lock);
    stop_current_coord();
    g_running = 0;
    if (g_accept_started) {
        pthread_join(g_accept_th, NULL);
        g_accept_started = 0;
    }
    if (g_listen_fd >= 0) {
        close(g_listen_fd);
        g_listen_fd = -1;
    }
    pthread_mutex_lock(&g_lock);
    free_ring_locked();
    parts_drop(g_st.parts);
    g_st.parts = NULL;
    pthread_mutex_unlock(&g_lock);
}

int stream_start(const char *url, const char *fallback_dir, const char *name, long long known_size, int conns,
                 char *err, size_t errn)
{
    return stream_start_opts(url, fallback_dir, name, known_size, conns, NULL, err, errn);
}

int stream_start_opts(const char *url, const char *fallback_dir, const char *name, long long known_size, int conns,
                      const http_opts_t *opts, char *err, size_t errn)
{
    if (opts && !http_opts_ok(opts)) {
        snprintf(err, errn, "the link's headers are not valid");
        return 0;
    }
    if (!url || !url[0] || (strncasecmp(url, "http://", 7) && strncasecmp(url, "https://", 8))) {
        snprintf(err, errn, "the link must start with http:// or https://");
        return 0;
    }
    if (!g_running) {
        snprintf(err, errn, "streaming proxy is not running");
        return 0;
    }
    if (stream_is_active()) {
        snprintf(err, errn, "another direct streaming install is already running");
        return 0;
    }
    /* Ensure previous finished coordinator is joined cleanly */
    stop_current_coord();

    char clean_name[256] = "";
    if (name && name[0]) fs_clean_name(name, clean_name, sizeof(clean_name));
    else if (http_url_name(url, clean_name, sizeof(clean_name))) fs_clean_name(clean_name, clean_name, sizeof(clean_name));

    int is_auto = (conns == DL_CONNS_AUTO || conns <= 0);
    int is_tb = is_torbox_source(url);
    int auto_start = is_tb ? TB_AUTO_START_W : RD_AUTO_START_W;
    int is_list = parts_is_list(url);
    int auto_cap = is_tb ? TB_AUTO_MAX_W : is_list ? LIST_AUTO_W : RD_AUTO_MAX_W;
    int pool_n = is_auto ? auto_cap + 1 : (conns > MAX_WORKERS ? MAX_WORKERS : conns);
    pthread_mutex_lock(&g_lock);
    int id = g_st.next_id++;
    g_st.id = id;
    g_st.state = ST_PROBING;
    g_st.cancel = 0;
    g_st.pause_req = 0;
    g_st.resuming = 0;
    g_st.existed_before = 1;
    parts_drop(g_st.parts);
    g_st.parts = NULL;
    clear_stream_file();
    g_st.auto_conns = is_auto;
    g_st.workers_n = pool_n;
    g_st.target_workers = is_auto ? auto_start : pool_n;
    g_st.auto_cap = auto_cap;
    g_st.refused_429 = 0;
    g_st.auto_refused_mark = 0;
    g_st.auto_next_ms = 0;
    g_st.auto_wait_mark = 0;
    g_st.auto_prev_spd = 0;
    g_st.tune_prev = g_st.tune_top = g_st.tune_measuring = g_st.tune_refused = 0;
    g_st.tune_t = g_st.tune_bytes = g_st.tune_hold_ms = 0;
    g_st.tune_base = 0;
    g_st.last_step_down_ms = 0;
    g_st.alloc_buf_mb = 0;
    g_st.source_kind[0] = 0;
    g_st.source_host[0] = 0;
    g_st.source_origin[0] = 0;
    g_st.source_chunks = 0;
    g_st.is_torrent = g_st.seeds = g_st.peers = 0;
    g_st.cli_wait_ms = g_st.cli_send_ms = 0;
    g_st.diag_last_ms = g_st.diag_wait_mark = g_st.diag_send_mark = 0;
    snprintf(g_st.bottleneck, sizeof(g_st.bottleneck), "balanced");
    snprintf(g_st.orig_url, sizeof(g_st.orig_url), "%s", url);
    g_st.active_url[0] = 0;
    /* The last stream's threads are gone, so nothing reads these while they change. */
    if (opts) g_st.opts = *opts;
    else memset(&g_st.opts, 0, sizeof(g_st.opts));
    snprintf(g_st.opts_site, sizeof(g_st.opts_site), "%.*s", (int)strcspn(url, "?#"), url);
    if (is_list) {
        g_st.raw_link[0] = g_st.raw_pw[0] = 0;
    } else if (!extract_sentinel_raw_link(url, g_st.raw_link, sizeof(g_st.raw_link))) {
        if (g_last_raw_link[0]) {
            snprintf(g_st.raw_link, sizeof(g_st.raw_link), "%s", g_last_raw_link);
            snprintf(g_st.raw_pw, sizeof(g_st.raw_pw), "%s", g_last_raw_pw);
        } else if (!is_torbox_source(url) && !is_rd_source(url) && !is_ad_source(url)) {
            snprintf(g_st.raw_link, sizeof(g_st.raw_link), "%s", url);
            g_st.raw_pw[0] = 0;
        } else {
            g_st.raw_link[0] = 0;
            g_st.raw_pw[0] = 0;
        }
    } else {
        snprintf(g_st.raw_pw, sizeof(g_st.raw_pw), "%s", g_last_raw_pw);
    }
    g_last_raw_link[0] = 0;
    memset(g_last_raw_pw, 0, sizeof(g_last_raw_pw));
    snprintf(g_st.dir, sizeof(g_st.dir), "%s", (fallback_dir && fallback_dir[0]) ? fallback_dir : "/data");
    snprintf(g_st.name, sizeof(g_st.name), "%s", clean_name[0] ? clean_name : "package.pkg");
    g_st.content_id[0] = 0;
    g_st.error[0] = 0;
    g_st.can_fallback = 0;
    g_st.size = known_size > 0 ? known_size : 0;
    g_st.read_cursor = 0;
    g_st.net_bytes = 0;
    g_st.sent_bytes = 0;
    g_st.inst_bytes = 0;
    g_st.req_logged = 0;
    g_st.retries = 0;
    g_st.playable_ms = 0;
    g_st.rate_limit_until = 0;
    g_st.rl_active = 0;
    g_st.rl_probe_ms = 0;
    g_st.last_refresh_ms = 0;
    g_st.last_failover_ms = 0;
    g_st.failover_in_progress = 0;
    g_st.net_fail_streak = 0;
    g_st.failed_cdns[0] = 0;
    g_st.speed = g_st.avg = 0;
    g_st.net_speed = g_st.write_speed = 0;
    g_st.net_spd_t = g_st.net_spd_bytes = 0;
    g_st.wr_spd_t = g_st.wr_spd_bytes = 0;
    g_st.eta_s = -1;
    g_st.pace.n = 0;
    g_st.elapsed_s = 0;
    g_st.active_workers = 0;
    g_st.coord_started = thread_start(&g_st.coord_th, coord_thread, (void *)(intptr_t)id, "stream_co");
    int ok = g_st.coord_started;
    if (!ok) {
        g_st.state = ST_FAILED;
        snprintf(g_st.error, sizeof(g_st.error), "could not start streaming thread");
    }
    pthread_mutex_unlock(&g_lock);
    if (!ok) {
        snprintf(err, errn, "could not start streaming thread");
        return 0;
    }
    log_line("stream %d: started for %s (%s, target %d / pool %d)", id, clean_name[0] ? clean_name : "package.pkg",
             is_auto ? "auto" : "fixed", is_auto ? auto_start : pool_n, pool_n);
    return id;
}

int stream_cancel(char *err, size_t errn)
{
    char cid[49] = "";
    int existed = 1;
    pthread_mutex_lock(&g_lock);
    if (g_st.state == ST_PAUSED) {
        snprintf(cid, sizeof(cid), "%s", g_st.content_id);
        existed = g_st.existed_before;
        g_st.state = ST_CANCELLED;
        g_st.can_fallback = g_st.orig_url[0] != 0;
        clear_stream_file();
        pthread_mutex_unlock(&g_lock);
        if (!existed && cid[0]) {
            const char *dash = strchr(cid, '-');
            if (dash && strlen(dash + 1) >= 9) {
                char tid[10];
                memcpy(tid, dash + 1, 9);
                tid[9] = 0;
                pkg_uninstall_partial(tid);
            }
        }
        return 1;
    }
    int active = g_st.state == ST_PROBING || g_st.state == ST_STREAMING;
    if (active) {
        g_st.pause_req = 0;
        snprintf(cid, sizeof(cid), "%s", g_st.content_id);
        existed = g_st.existed_before;
    }
    pthread_mutex_unlock(&g_lock);
    if (!active) {
        snprintf(err, errn, "no streaming install is running");
        return 0;
    }
    stop_current_coord();
    if (!existed && cid[0]) {
        const char *dash = strchr(cid, '-');
        if (dash && strlen(dash + 1) >= 9) {
            char tid[10];
            memcpy(tid, dash + 1, 9);
            tid[9] = 0;
            pkg_uninstall_partial(tid);
        }
    }
    return 1;
}

int stream_pause(char *err, size_t errn)
{
    pthread_mutex_lock(&g_lock);
    int active = g_st.state == ST_PROBING || g_st.state == ST_STREAMING;
    int id = g_st.id;
    long long done = g_st.inst_bytes > 0 ? g_st.inst_bytes : g_st.sent_bytes;
    long long total = g_st.size;
    if (active) g_st.pause_req = 1;
    pthread_mutex_unlock(&g_lock);
    if (!active) {
        snprintf(err, errn, "no streaming install is running");
        return 0;
    }
    stop_current_coord();
    log_line("stream %d: paused at %lld / %lld bytes", id, done, total);
    return 1;
}

int stream_resume(char *err, size_t errn)
{
    if (!g_running) {
        snprintf(err, errn, "streaming proxy is not running");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    if (g_st.state == ST_PAUSED && g_st.coord_started) {
        pthread_mutex_unlock(&g_lock);
        stop_current_coord();
        pthread_mutex_lock(&g_lock);
    }
    if (g_st.state != ST_PAUSED || !g_st.orig_url[0]) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "no paused streaming install to resume");
        return 0;
    }
    int id = g_st.id;
    char name[256];
    snprintf(name, sizeof(name), "%s", g_st.name);
    g_st.state = ST_PROBING;
    g_st.cancel = 0;
    g_st.pause_req = 0;
    g_st.resuming = 1;
    g_st.error[0] = 0;
    g_st.speed = g_st.net_speed = g_st.write_speed = 0;
    g_st.eta_s = -1;
    g_st.pace.n = 0;
    g_st.active_workers = 0;
    g_st.rate_limit_until = 0;
    g_st.rl_active = 0;
    g_st.rl_probe_ms = 0;
    g_st.failover_in_progress = 0;
    g_st.net_fail_streak = 0;
    g_st.coord_started = thread_start(&g_st.coord_th, coord_thread, (void *)(intptr_t)id, "stream_co");
    int ok = g_st.coord_started;
    if (!ok) {
        g_st.state = ST_PAUSED;
        g_st.resuming = 0;
    }
    pthread_mutex_unlock(&g_lock);
    if (!ok) {
        snprintf(err, errn, "could not resume streaming thread");
        return 0;
    }
    log_line("stream %d: resuming %s", id, name);
    return 1;
}

int stream_clear(char *err, size_t errn)
{
    pthread_mutex_lock(&g_lock);
    if (g_st.state == ST_PROBING || g_st.state == ST_STREAMING) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "cancel the active install first");
        return 0;
    }
    if (g_st.state == ST_NONE) {
        pthread_mutex_unlock(&g_lock);
        return 1;
    }
    int id = g_st.id;
    g_st.state = ST_NONE;
    g_st.orig_url[0] = 0;
    g_st.active_url[0] = 0;
    g_st.raw_link[0] = 0;
    memset(&g_st.opts, 0, sizeof(g_st.opts));
    memset(g_st.raw_pw, 0, sizeof(g_st.raw_pw));
    g_st.name[0] = 0;
    g_st.content_id[0] = 0;
    g_st.error[0] = 0;
    g_st.can_fallback = 0;
    g_st.pause_req = 0;
    g_st.resuming = 0;
    g_st.speed = g_st.net_speed = g_st.write_speed = g_st.avg = 0;
    g_st.source_kind[0] = 0;
    g_st.source_host[0] = 0;
    g_st.source_origin[0] = 0;
    g_st.source_chunks = 0;
    g_st.is_torrent = g_st.seeds = g_st.peers = 0;
    g_st.cli_wait_ms = g_st.cli_send_ms = 0;
    g_st.diag_last_ms = g_st.diag_wait_mark = g_st.diag_send_mark = 0;
    g_st.bottleneck[0] = 0;
    g_st.eta_s = -1;
    g_st.pace.n = 0;
    clear_stream_file();
    pthread_mutex_unlock(&g_lock);
    log_line("stream %d: dismissed", id);
    return 1;
}

int stream_retry(char *err, size_t errn)
{
    char *url = malloc(HTTP_URL_MAX);
    char dir[FS_PATH_MAX], name[256];
    long long size = 0;
    int workers = MAX_WORKERS;
    if (!url) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    http_opts_t *opts = malloc(sizeof(*opts));
    if (!opts) {
        free(url);
        snprintf(err, errn, "out of memory");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    int ok = (g_st.state == ST_FAILED || g_st.state == ST_CANCELLED) && g_st.orig_url[0];
    /* Retry carries on from what is installed, unless the PS5's installer itself gave up. */
    if (ok && g_st.state == ST_FAILED && g_st.inst_bytes > 0 && g_st.content_id[0] && strncmp(g_st.error, "installer", 9)) {
        g_st.state = ST_PAUSED;
        pthread_mutex_unlock(&g_lock);
        free(url);
        free(opts);
        return stream_resume(err, errn);
    }
    if (ok) {
        snprintf(url, HTTP_URL_MAX, "%s", g_st.orig_url);
        snprintf(dir, sizeof(dir), "%s", g_st.dir);
        snprintf(name, sizeof(name), "%s", g_st.name);
        size = g_st.size;
        *opts = g_st.opts;
        workers = g_st.auto_conns ? DL_CONNS_AUTO : g_st.workers_n;
    }
    pthread_mutex_unlock(&g_lock);
    if (!ok) {
        free(url);
        free(opts);
        snprintf(err, errn, "nothing to retry");
        return 0;
    }
    int r = stream_start_opts(url, dir, name, size, workers, opts, err, errn);
    memset(opts, 0, sizeof(*opts));
    free(opts);
    free(url);
    return r;
}

int stream_fallback_disk(char *err, size_t errn)
{
    char *url = malloc(HTTP_URL_MAX);
    char dir[FS_PATH_MAX], name[256];
    long long exp_size = -1;
    int workers = 0;
    http_opts_t *opts = malloc(sizeof(*opts));
    int own = 0;
    if (!url || !opts) {
        free(url);
        free(opts);
        snprintf(err, errn, "out of memory");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    int ok = g_st.orig_url[0] != 0 && !parts_is_list(g_st.orig_url) && (g_st.state == ST_FAILED || g_st.state == ST_CANCELLED || g_st.state == ST_PAUSED || g_st.state == ST_STREAMING || g_st.state == ST_PROBING);
    if (ok) {
        snprintf(url, HTTP_URL_MAX, "%s", g_st.orig_url);
        snprintf(dir, sizeof(dir), "%s", g_st.dir);
        snprintf(name, sizeof(name), "%s", g_st.name);
        exp_size = g_st.size;
        *opts = g_st.opts;
        own = http_same_site(g_st.opts_site, url);
        workers = g_st.auto_conns ? DL_CONNS_AUTO : g_st.workers_n;
    }
    pthread_mutex_unlock(&g_lock);
    if (!ok) {
        free(url);
        free(opts);
        snprintf(err, errn, "no stream to move to disk download");
        return 0;
    }
    stop_current_coord();
    int id = dl_add_sized(url, dir, name, exp_size, DL_CONNS_AUTO, 1, own ? opts : NULL, err, errn);
    memset(opts, 0, sizeof(*opts));
    free(opts);
    free(url);
    if (!id) return 0;
    (void)workers;
    pthread_mutex_lock(&g_lock);
    g_st.state = ST_NONE;
    g_st.orig_url[0] = 0;
    g_st.pause_req = 0;
    g_st.resuming = 0;
    clear_stream_file();
    pthread_mutex_unlock(&g_lock);
    log_line("stream: fell back to disk download %d", id);
    return 1;
}

int stream_is_active(void)
{
    pthread_mutex_lock(&g_lock);
    int a = g_st.state == ST_PROBING || g_st.state == ST_STREAMING;
    pthread_mutex_unlock(&g_lock);
    return a;
}

int stream_get_status(char *state_out, size_t sn, char *err_out, size_t en)
{
    pthread_mutex_lock(&g_lock);
    int st = g_st.state;
    if (state_out && sn) snprintf(state_out, sn, "%s", k_state[st]);
    if (err_out && en) snprintf(err_out, en, "%s", st == ST_FAILED ? g_st.error : "");
    pthread_mutex_unlock(&g_lock);
    return st != ST_NONE;
}

void stream_json(jb_t *b)
{
    pthread_mutex_lock(&g_lock);
    if (g_st.state == ST_NONE) {
        jb_printf(b, "\"stream\":null");
        pthread_mutex_unlock(&g_lock);
        return;
    }
    long long eta = (g_st.state == ST_STREAMING && g_st.eta_s > 0) ? (long long)(g_st.eta_s + 0.5) : -1;
    long long elapsed_s = g_st.elapsed_s;
    if (g_st.state == ST_STREAMING && g_st.started_ms > 0) elapsed_s = (now_ms() - g_st.started_ms) / 1000;
    jb_printf(b, "\"stream\":{\"id\":%d,\"name\":", g_st.id);
    jb_str(b, g_st.name);
    int buf_mb = g_st.alloc_buf_mb > 0 ? g_st.alloc_buf_mb : g_st.ring_n * (RING_CHUNK / (1024 * 1024));
    int buf_ready_mb = 0, buf_fetch_mb = 0;
    if (g_st.state == ST_STREAMING && g_st.has_ring) count_ring_locked(&buf_ready_mb, &buf_fetch_mb);
    jb_printf(b, ",\"state\":\"%s\",\"size\":%lld,\"net_bytes\":%lld,\"sent_bytes\":%lld,\"inst_bytes\":%lld,\"speed\":%.0f,\"net_speed\":%.0f,\"write_speed\":%.0f,\"avg\":%.0f,\"eta\":%lld,\"elapsed\":%lld,\"conns\":%d,\"auto_conns\":%s,\"active\":%d,\"refused\":%d,\"buf_mb\":%d,\"buf_ready_mb\":%d,\"buf_fetch_mb\":%d,\"source_chunks\":%d,\"source_kind\":",
              k_state[g_st.state], g_st.size, g_st.net_bytes, g_st.sent_bytes, g_st.inst_bytes, g_st.speed,
              g_st.state == ST_STREAMING ? g_st.net_speed : 0.0,
              g_st.state == ST_STREAMING ? g_st.write_speed : 0.0,
              g_st.avg, eta, elapsed_s,
              g_st.target_workers, g_st.auto_conns ? "true" : "false", g_st.active_workers, g_st.refused_429,
              buf_mb, buf_ready_mb, buf_fetch_mb, g_st.source_chunks);
    jb_str(b, g_st.source_kind);
    jb_printf(b, ",\"source_host\":");
    jb_str(b, g_st.source_host);
    jb_printf(b, ",\"source_origin\":");
    jb_str(b, g_st.source_origin);
    jb_printf(b, ",\"bottleneck\":");
    jb_str(b, g_st.bottleneck[0] ? g_st.bottleneck : "balanced");
    int is_list = parts_is_list(g_st.orig_url);
    int can_sw = !g_st.is_torrent && !is_list && (g_st.raw_link[0] != 0 || strstr(g_st.orig_url, "/relay_unrestrict?") != NULL ||
                                      strstr(g_st.orig_url, "/relay_unlock?") != NULL ||
                                      (!is_torbox_source(g_st.orig_url) && g_st.orig_url[0] != 0));
    jb_printf(b, ",\"update\":%s,\"retries\":%lld,\"can_fallback\":%s,\"can_switch\":%s,\"is_torrent\":%s,\"seeds\":%d,\"peers\":%d,\"error\":",
              is_list ? "true" : "false", g_st.retries, g_st.can_fallback && !is_list ? "true" : "false", can_sw ? "true" : "false",
              g_st.is_torrent ? "true" : "false", g_st.seeds, g_st.peers);
    jb_str(b, g_st.error);
    jb_printf(b, "}");
    pthread_mutex_unlock(&g_lock);
}

void stream_set_torrent_meta(int is_torrent, int seeds, int peers)
{
    pthread_mutex_lock(&g_lock);
    g_st.is_torrent = is_torrent ? 1 : 0;
    g_st.seeds = seeds > 0 ? seeds : 0;
    g_st.peers = peers > 0 ? peers : 0;
    pthread_mutex_unlock(&g_lock);
}

void stream_remember_last_link(const char *raw_link, const char *password)
{
    pthread_mutex_lock(&g_lock);
    if (raw_link && (!strncasecmp(raw_link, "http://", 7) || !strncasecmp(raw_link, "https://", 8))) {
        snprintf(g_last_raw_link, sizeof(g_last_raw_link), "%s", raw_link);
        if (password && password[0]) snprintf(g_last_raw_pw, sizeof(g_last_raw_pw), "%s", password);
        else g_last_raw_pw[0] = 0;
    }
    pthread_mutex_unlock(&g_lock);
}

int stream_set_conns(int conns)
{
    int id = 0, tgt = 0, is_auto = 0;
    pthread_mutex_lock(&g_lock);
    if (g_st.state != ST_PROBING && g_st.state != ST_STREAMING && g_st.state != ST_PAUSED) {
        pthread_mutex_unlock(&g_lock);
        return 0;
    }
    id = g_st.id;
    int is_tb = is_torbox_source(g_st.orig_url);
    if (conns <= 0) {
        is_auto = 1;
        g_st.auto_conns = 1;
        g_st.auto_cap = is_tb ? TB_AUTO_MAX_W : parts_is_list(g_st.orig_url) ? LIST_AUTO_W : RD_AUTO_MAX_W;
        if (!is_tb && g_st.source_chunks >= 4 && g_st.source_chunks < g_st.auto_cap)
            g_st.auto_cap = g_st.source_chunks;
        int min_start = is_tb ? TB_AUTO_START_W : RD_AUTO_START_W;
        if (g_st.target_workers < min_start) g_st.target_workers = min_start;
        if (g_st.target_workers > g_st.auto_cap) g_st.target_workers = g_st.auto_cap;
        if (g_st.auto_cap > g_st.workers_n) g_st.workers_n = g_st.auto_cap;
    } else {
        if (conns > MAX_WORKERS) conns = MAX_WORKERS;
        is_auto = 0;
        g_st.auto_conns = 0;
        g_st.target_workers = conns;
        if (conns > g_st.workers_n) g_st.workers_n = conns;
    }
    tgt = g_st.target_workers;
    if (g_st.state == ST_STREAMING || g_st.state == ST_PAUSED) save_stream_locked();
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    log_line("stream %d: live connections set to %s (%d)", id, is_auto ? "auto" : "manual", tgt);
    return 1;
}

int stream_switch_provider(const char *target_provider, const char *raw_link, const char *password, char *err, size_t errn)
{
    if (!target_provider || !target_provider[0]) {
        snprintf(err, errn, "target provider is required");
        return 0;
    }
    char *link = calloc(1, HTTP_URL_MAX);
    char *resolved = calloc(1, HTTP_URL_MAX);
    char *final_u = calloc(1, HTTP_URL_MAX);
    char *new_orig = calloc(1, HTTP_URL_MAX);
    char *enc = calloc(1, HTTP_URL_MAX);
    char pw[256] = "";
    if (!link || !resolved || !final_u || !new_orig || !enc) {
        free(link); free(resolved); free(final_u); free(new_orig); free(enc);
        snprintf(err, errn, "out of memory");
        return 0;
    }

    int stream_id = 0;
    long long expect_size = 0;
    pthread_mutex_lock(&g_lock);
    int active = (g_st.state == ST_PROBING || g_st.state == ST_STREAMING || g_st.state == ST_PAUSED || g_st.state == ST_FAILED) &&
                 !parts_is_list(g_st.orig_url);
    if (active) {
        stream_id = g_st.id;
        expect_size = g_st.size;
        if (raw_link && raw_link[0]) snprintf(link, HTTP_URL_MAX, "%s", raw_link);
        else if (g_st.raw_link[0]) snprintf(link, HTTP_URL_MAX, "%s", g_st.raw_link);
        else if (!extract_sentinel_raw_link(g_st.orig_url, link, HTTP_URL_MAX) &&
                 !is_torbox_source(g_st.orig_url) && !is_rd_source(g_st.orig_url) && !is_ad_source(g_st.orig_url)) {
            snprintf(link, HTTP_URL_MAX, "%s", g_st.orig_url);
        }
        if (password && password[0]) snprintf(pw, sizeof(pw), "%s", password);
        else if (g_st.raw_pw[0]) snprintf(pw, sizeof(pw), "%s", g_st.raw_pw);
    }
    pthread_mutex_unlock(&g_lock);

    if (!active) {
        snprintf(err, errn, "no active or paused stream to switch");
        goto fail;
    }
    if (!link[0] || (strncasecmp(link, "http://", 7) && strncasecmp(link, "https://", 8))) {
        snprintf(err, errn, "original hoster link is not available for live provider switch");
        goto fail;
    }

    long long got_size = 0;
    if (!strcmp(target_provider, "torbox")) {
        if (!tb_resolve_direct(link, pw, resolved, HTTP_URL_MAX, &got_size, err, errn)) goto fail;
        snprintf(new_orig, HTTP_URL_MAX, "%s", resolved);
    } else if (!strcmp(target_provider, "realdebrid")) {
        if (!rd_resolve_direct(link, pw, resolved, HTTP_URL_MAX, &got_size, err, errn)) goto fail;
        if (!pw[0]) {
            url_encode_param(link, enc, HTTP_URL_MAX);
            snprintf(new_orig, HTTP_URL_MAX, "https://api.real-debrid.com/rest/1.0/relay_unrestrict?link=%s", enc);
        } else {
            snprintf(new_orig, HTTP_URL_MAX, "%s", resolved);
        }
    } else if (!strcmp(target_provider, "alldebrid")) {
        if (!ad_resolve_direct(link, pw, resolved, HTTP_URL_MAX, &got_size, err, errn)) goto fail;
        if (!pw[0]) {
            url_encode_param(link, enc, HTTP_URL_MAX);
            snprintf(new_orig, HTTP_URL_MAX, "https://api.alldebrid.com/v4/relay_unlock?link=%s", enc);
        } else {
            snprintf(new_orig, HTTP_URL_MAX, "%s", resolved);
        }
    } else if (!strcmp(target_provider, "direct")) {
        snprintf(resolved, HTTP_URL_MAX, "%s", link);
        snprintf(new_orig, HTTP_URL_MAX, "%s", link);
    } else {
        snprintf(err, errn, "unsupported provider");
        goto fail;
    }

    /* Probe byte-range support, pin post-redirect CDN URL, and verify identical byte size */
    http_info_t info;
    memset(&info, 0, sizeof(info));
    http_conn_t *pc = http_get(resolved, 0, 0, 1, NULL, NULL, &info, final_u, HTTP_URL_MAX);
    if (!pc) {
        snprintf(err, errn, "%s", info.error[0] ? info.error : "target provider server did not answer");
        goto fail;
    }
    int ok_range = (info.status == 206 && info.range_total > 0);
    long long probe_size = ok_range ? info.range_total : got_size;
    http_close(pc);
    if (!ok_range) {
        snprintf(err, errn, "target provider link does not support byte-range streaming");
        goto fail;
    }
    if (expect_size > 0 && probe_size > 0 && probe_size != expect_size) {
        snprintf(err, errn, "file size differs on %s (%lld vs %lld bytes)", target_provider, probe_size, expect_size);
        goto fail;
    }
    const char *pin = final_u[0] ? final_u : resolved;

    pthread_mutex_lock(&g_lock);
    if (g_st.id == stream_id) {
        snprintf(g_st.orig_url, sizeof(g_st.orig_url), "%s", new_orig);
        snprintf(g_st.active_url, sizeof(g_st.active_url), "%s", pin);
        snprintf(g_st.raw_link, sizeof(g_st.raw_link), "%s", link);
        if (pw[0]) snprintf(g_st.raw_pw, sizeof(g_st.raw_pw), "%s", pw);
        g_st.rate_limit_until = 0;
        g_st.refused_429 = 0;
        g_st.auto_refused_mark = 0;
        g_st.net_fail_streak = 0;
        g_st.sess_gen++;
        g_st.last_refresh_ms = now_ms();
        g_st.error[0] = 0;
        int is_tb = !strcmp(target_provider, "torbox");
        if (g_st.auto_conns) {
            g_st.auto_cap = is_tb ? TB_AUTO_MAX_W : RD_AUTO_MAX_W;
            if (g_st.target_workers < (is_tb ? TB_AUTO_START_W : RD_AUTO_START_W))
                g_st.target_workers = is_tb ? TB_AUTO_START_W : RD_AUTO_START_W;
            if (g_st.target_workers > g_st.auto_cap) g_st.target_workers = g_st.auto_cap;
            if (g_st.auto_cap > g_st.workers_n) g_st.workers_n = g_st.auto_cap;
        }
        if (g_st.state == ST_STREAMING || g_st.state == ST_PAUSED) save_stream_locked();
        pthread_cond_broadcast(&g_cond);
    }
    pthread_mutex_unlock(&g_lock);

    record_upstream_route(stream_id, new_orig, pin);
    if (!strcmp(target_provider, "torbox")) {
        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id) snprintf(g_st.source_kind, sizeof(g_st.source_kind), "torbox");
        pthread_mutex_unlock(&g_lock);
    } else if (!strcmp(target_provider, "alldebrid")) {
        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id) snprintf(g_st.source_kind, sizeof(g_st.source_kind), "alldebrid");
        pthread_mutex_unlock(&g_lock);
    } else if (!strcmp(target_provider, "realdebrid")) {
        pthread_mutex_lock(&g_lock);
        if (g_st.id == stream_id && !strncmp(g_st.source_kind, "direct", 6))
            snprintf(g_st.source_kind, sizeof(g_st.source_kind), "rd_cloud");
        pthread_mutex_unlock(&g_lock);
    }
    log_line("stream %d: hot-swapped live provider to %s", stream_id, target_provider);
    memset(pw, 0, sizeof(pw));
    free(link); free(resolved); free(final_u); free(new_orig); free(enc);
    return 1;

fail:
    memset(pw, 0, sizeof(pw));
    free(link); free(resolved); free(final_u); free(new_orig); free(enc);
    return 0;
}
