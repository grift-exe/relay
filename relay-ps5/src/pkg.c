#include "pkg.h"
#include "fs.h"
#include "library.h"
#include "log.h"
#include "ui_text.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef __PROSPERO__
#include <dlfcn.h>
#include <ps5/kernel.h>
#endif

#define MAX_JOBS       60
#define MAX_FOUND      200
#define SCAN_DEPTH     4
#define SCAN_ENTRIES   30000
#define JOBS_MAX_BYTES (512 * 1024)
#define PARAM_MAX      (256 * 1024)
#define ICON_MAX       (4 * 1024 * 1024)
#define GAMES_MAX      500       /* game folders said in one folder */
#define POLL_MS        1500
#define SILENT_POLLS   20        /* this many without an answer, and how it went is not known */
#define PLAYABLE_MS    5000      /* "playable" at 100% stayed so for 30 s on PS5 14.42 (26 Dec); 5 s confirms completion promptly */
#define ROOM_MARGIN    (512LL * 1024 * 1024)  /* left free on the console after an installation */

#define ERR_SPACE      0x80b21104u
#define ERR_SPACE_2    0x80a30002u
#define ERR_REFUSED    0x80b2116fu

enum { P_WAITING, P_INSTALLING, P_DONE, P_FAILED, P_UNKNOWN, P_COUNT };
static const char *const k_state[P_COUNT] = { "waiting", "installing", "done", "failed", "unknown" };

typedef struct {
    int id, state;
    char path[FS_PATH_MAX];
    pkg_info_t info;
    long long time, got, total;
    unsigned code;
    char error[192];
    int silent;                  /* polls in a row without an answer */
    long long playable;          /* since when, 0 for not yet */
    int delete_after, deleted;   /* remove the file after P_DONE */
} job_t;

typedef struct {
    char path[FS_PATH_MAX];
    pkg_info_t info;
} found_t;

typedef struct {
    char status[17];
    long long got, total;
    unsigned error;
} progress_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_inst_lock = PTHREAD_MUTEX_INITIALIZER;
static job_t g_jobs[MAX_JOBS];   /* oldest first */
static int g_n;
static found_t g_found[MAX_FOUND];
static int g_nfound;
static volatile int g_scanning, g_scanned, g_running;
static char g_file[FS_PATH_MAX + 32], g_dir[FS_PATH_MAX];
static pthread_t g_thread, g_scan_thread;
static int g_has_scan;
static void (*g_changed)(const char *from, const char *to);

void pkg_set_changed(void (*fn)(const char *from, const char *to))
{
    g_changed = fn;
}

/* ---------- what a package says about itself ---------- */

static uint32_t be32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t le32(const unsigned char *p)
{
    return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
}

static int read_at(FILE *f, long long off, void *buf, size_t n)
{
    return off >= 0 && fseeko(f, (off_t)off, SEEK_SET) == 0 && fread(buf, 1, n, f) == n;
}

/* Where the CNT header is: at the start (PS4), or where the PS5's wrapper says. -1 when it is not
 * found, -2 when the file is no package. */
static long long cnt_at(FILE *f)
{
    unsigned char h[0x100], m[4];
    if (!read_at(f, 0, h, sizeof(h))) return -2;
    if (!memcmp(h, "\x7f" "CNT", 4)) return 0;
    size_t where = !memcmp(h, "\x7f" "FIH", 4) ? 0x58 : !memcmp(h, "\x7f" "LIH", 4) ? 0x30 : 0;
    if (!where) return -2;
    long long at = (long long)(((uint64_t)le32(h + where + 4) << 32) | le32(h + where));
    return at > 0 && read_at(f, at, m, 4) && !memcmp(m, "\x7f" "CNT", 4) ? at : -1;
}

/* A fixed field, without what pads it */
static void field(const unsigned char *p, size_t len, char *out, size_t n)
{
    size_t o = 0;
    for (size_t i = 0; i < len && p[i] && o + 1 < n; i++) out[o++] = p[i] < 0x20 ? ' ' : (char)p[i];
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = 0;
}

/* param.sfo, the PS4's: a table of keys and one of values */
static void read_sfo(const unsigned char *s, size_t n, pkg_info_t *info, char *category, size_t catn)
{
    if (n < 20 || memcmp(s, "\0PSF", 4)) return;
    uint32_t keys = le32(s + 8), data = le32(s + 12), count = le32(s + 16);
    if (keys >= n || data >= n || count > 1024) return;
    for (uint32_t i = 0; i < count && 20 + (size_t)(i + 1) * 16 <= n; i++) {
        const unsigned char *e = s + 20 + (size_t)i * 16;
        size_t k = (size_t)keys + e[0] + ((size_t)e[1] << 8), v = (size_t)data + le32(e + 12), len = le32(e + 4);
        if (k >= n || v >= n || len > n - v || !memchr(s + k, 0, n - k)) continue;
        const char *key = (const char *)s + k;
        if (!strcmp(key, "TITLE")) field(s + v, len, info->name, sizeof(info->name));
        else if (!strcmp(key, "TITLE_ID")) field(s + v, len, info->title_id, sizeof(info->title_id));
        else if (!strcmp(key, "CONTENT_ID")) field(s + v, len, info->content_id, sizeof(info->content_id));
        else if (!strcmp(key, "CATEGORY")) field(s + v, len, category, catn);
        else if (!strcmp(key, "APP_VER")) field(s + v, len, info->version, sizeof(info->version));
        else if (!strcmp(key, "VERSION") && !info->version[0]) field(s + v, len, info->version, sizeof(info->version));
    }
}

/* param.json, the PS5's. Prefer en-US / pt-BR / en-GB over alphabetical first (e.g. ar-AE). */
static void read_param_json(const char *s, pkg_info_t *info)
{
    const char *p = strchr(s, '{');
    if (!p) return;
    const char *lp = json_get(p, "localizedParameters");
    if (lp) {
        static const char *const k_langs[] = { "en-US", "pt-BR", "en-GB", "es-ES", "es-419", "fr-FR", "de-DE" };
        for (size_t i = 0; i < sizeof(k_langs) / sizeof(k_langs[0]) && !info->name[0]; i++) {
            const char *lo = json_get(lp, k_langs[i]);
            if (lo) json_str(lo, "titleName", info->name, sizeof(info->name));
        }
    }
    if (!info->name[0]) {
        const char *name = strstr(s, "\"titleName\"");
        if (name && (name = strchr(name + 11, '"')) != NULL) json_str_at(name, info->name, sizeof(info->name));
    }
    json_str(p, "titleId", info->title_id, sizeof(info->title_id));
    if (!info->content_id[0]) json_str(p, "contentId", info->content_id, sizeof(info->content_id));
    json_str(p, "contentVersion", info->version, sizeof(info->version));
}

/* pkg_read, and where the package keeps its icon0.png (*icon_len 0 for nowhere) */
static int read_pkg(const char *path, pkg_info_t *info, long long *icon_at, long long *icon_len, char *err, size_t errn)
{
    unsigned char h[0x100];
    char category[8] = "";
    struct stat st;
    memset(info, 0, sizeof(*info));
    *icon_at = *icon_len = 0;
    snprintf(info->kind, sizeof(info->kind), "game");
    FILE *f = fopen(path, "rb");
    if (!f || fstat(fileno(f), &st) != 0) {
        snprintf(err, errn, "the file cannot be read");
        if (f) fclose(f);
        return 0;
    }
    info->size = (long long)st.st_size;
    long long cnt = cnt_at(f);
    if (cnt == -2) {
        snprintf(err, errn, "this is not a PKG: the file is incomplete, or it is something else with that name");
        fclose(f);
        return 0;
    }
    /* A wrapper laid out in another way is still a package: the PS5 reads it by itself */
    if (cnt < 0 || !read_at(f, cnt, h, sizeof(h))) {
        fclose(f);
        return 1;
    }
    field(h + 0x40, 36, info->content_id, sizeof(info->content_id));
    uint32_t count = be32(h + 0x10), table = be32(h + 0x18);
    int delta = h[7] == 0x1e || (be32(h + 0x78) & 0x40100000u) != 0, base_meta = 0;
    char *names = NULL;
    size_t names_len = 0;
    /* First the names of the entries, when they have any, then the entries */
    for (int pass = 0; count <= 2048 && pass < 2; pass++) {
        for (uint32_t i = 0; i < count; i++) {
            unsigned char e[32];
            if (!read_at(f, cnt + table + (long long)i * 32, e, sizeof(e))) break;
            uint32_t id = be32(e), at = be32(e + 4), off = be32(e + 16), size = be32(e + 20);
            if (pass == 0) {
                if (id != 0x200 || size == 0 || size > 65536 || names) continue;
                names = calloc(1, (size_t)size + 1);
                if (names && read_at(f, cnt + off, names, size)) names_len = size;
                continue;
            }
            const char *nm = at < names_len ? names + at : "";
            if (id == 0x407 || id == 0x408 || !strcmp(nm, "target-deltainfo.dat") || !strcmp(nm, "origin-deltainfo.dat")) delta = 1;
            if ((id == 0x1200 || !strcmp(nm, "icon0.png")) && size > 8 && size <= ICON_MAX && !*icon_len) {
                *icon_at = cnt + off;
                *icon_len = size;
                info->icon = 1;
            }
            int sfo = id == 0x1000 || !strcmp(nm, "param.sfo"), js = id == 0x2000 || !strcmp(nm, "param.json");
            if ((!sfo && !js) || size == 0 || size > PARAM_MAX) continue;
            unsigned char *b = calloc(1, (size_t)size + 1);
            if (b && read_at(f, cnt + off, b, size)) {
                if (sfo) read_sfo(b, size, info, category, sizeof(category));
                if (js) {
                    read_param_json((const char *)b, info);
                    base_meta |= strstr((const char *)b, "applicationDrmType") || strstr((const char *)b, "applicationCategoryType");
                }
            }
            free(b);
        }
    }
    free(names);
    fclose(f);
    if (!info->title_id[0] && strlen(info->content_id) >= 16)
        snprintf(info->title_id, sizeof(info->title_id), "%.9s", info->content_id + 7);
    /* A PS4 package says what it is; a PS5 one is told by what is in it */
    if (!strncmp(category, "gp", 2) || (!category[0] && delta)) snprintf(info->kind, sizeof(info->kind), "update");
    else if (!strncmp(category, "ac", 2) || !strncmp(category, "al", 2) || (!category[0] && cnt > 0 && !base_meta && h[7] == 1))
        snprintf(info->kind, sizeof(info->kind), "dlc");
    return 1;
}

int pkg_read(const char *path, pkg_info_t *info, char *err, size_t errn)
{
    long long at, len;
    return read_pkg(path, info, &at, &len, err, errn);
}

/* ---------- pictures and games on the drives ---------- */

static void info_json(jb_t *b, const char *path, const pkg_info_t *i);

/* PPSA01234, CUSA01234: four capitals and five digits */
static int title_id_ok(const char *id)
{
    for (int i = 0; i < 9; i++)
        if (i < 4 ? id[i] < 'A' || id[i] > 'Z' : id[i] < '0' || id[i] > '9') return 0;
    return id[9] == 0;
}

/* len bytes at `at` of a file, when they are a PNG. malloc'd, or NULL. */
static unsigned char *read_png(const char *path, long long at, long long len)
{
    if (len <= 8 || len > ICON_MAX) return NULL;
    FILE *f = fopen(path, "rb");
    unsigned char *b = f ? malloc((size_t)len) : NULL;
    int ok = b && read_at(f, at, b, (size_t)len) && !memcmp(b, "\x89PNG\r\n\x1a\n", 8);
    if (f) fclose(f);
    if (!ok) {
        free(b);
        return NULL;
    }
    return b;
}

static unsigned char *read_png_file(const char *path, size_t *len)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return NULL;
    unsigned char *b = read_png(path, 0, (long long)st.st_size);
    if (b) *len = (size_t)st.st_size;
    return b;
}

/* Where the PS5 keeps the picture of an installed game or app. 0 when it has none. */
static int title_icon_path(const char *title_id, char *out, size_t n)
{
    static const char *const places[] = { "/user/appmeta/%s/icon0.png", "/user/appmeta/external/%s/icon0.png",
                                          "/system_data/priv/appmeta/%s/icon0.png", "/user/app/%s/sce_sys/icon0.png" };
    struct stat st;
    if (!title_id_ok(title_id)) return 0;
    for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
        snprintf(out, n, places[i], title_id);
        if (stat(out, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 8) return 1;
    }
    return 0;
}

static unsigned char *title_icon(const char *title_id, size_t *len)
{
    char path[96];
    return title_icon_path(title_id, path, sizeof(path)) ? read_png_file(path, len) : NULL;
}

/* What a game folder says about itself in sce_sys/param.json (PS5) or param.sfo (PS4). 0 when it is no game. */
static int read_game_dir(const char *dir, pkg_info_t *info)
{
    static const char *const names[] = { "param.json", "param.sfo" };
    char path[FS_PATH_MAX + 32], category[8];
    struct stat st;
    memset(info, 0, sizeof(*info));
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof(path), "%s/sce_sys/%s", dir, names[i]);
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > PARAM_MAX) continue;
        FILE *f = fopen(path, "rb");
        unsigned char *b = f ? calloc(1, (size_t)st.st_size + 1) : NULL;
        if (b && read_at(f, 0, b, (size_t)st.st_size)) {
            if (i == 0) read_param_json((const char *)b, info);
            else read_sfo(b, (size_t)st.st_size, info, category, sizeof(category));
        }
        free(b);
        if (f) fclose(f);
        if (info->title_id[0]) break;
    }
    if (!info->title_id[0]) return 0;
    snprintf(path, sizeof(path), "%s/sce_sys/icon0.png", dir);
    info->icon = stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 8;
    return 1;
}

int pkg_read_dir(const char *dir, pkg_info_t *info)
{
    return read_game_dir(dir, info);
}

/* 1 when the game is installed on the PS5 (its own storage or an extended drive), with its version when it says */
static int installed_title(const char *title_id, char *version, size_t n)
{
    static const char *const bases[] = { "/user/app/", "/system_ex/app/", "/mnt/ext0/user/app/", "/mnt/ext1/user/app/" };
    char dir[64], path[96];
    struct stat st;
    version[0] = 0;
    if (!title_id_ok(title_id)) return 0;
    for (size_t i = 0; i < sizeof(bases) / sizeof(bases[0]); i++) {
        pkg_info_t info;
        snprintf(dir, sizeof(dir), "%s%s", bases[i], title_id);
        snprintf(path, sizeof(path), "%s/eboot.bin", dir);
        if (read_game_dir(dir, &info)) {
            snprintf(version, n, "%s", info.version);
            return 1;
        }
        if (stat(path, &st) == 0) return 1;
        snprintf(path, sizeof(path), "%s/app.pkg", dir);
        if (stat(path, &st) == 0) return 1;
    }
    return 0;
}

unsigned char *pkg_icon(const char *path, size_t *len)
{
    char real[FS_PATH_MAX], icon[FS_PATH_MAX + 32], err[160];
    pkg_info_t info;
    long long at, n;
    struct stat st;
    *len = 0;
    if (!fs_resolve(path, real, sizeof(real)) || stat(real, &st) != 0) return NULL;
    unsigned char *b = NULL;
    if (S_ISDIR(st.st_mode)) {
        if (!read_game_dir(real, &info)) return NULL;
        snprintf(icon, sizeof(icon), "%s/sce_sys/icon0.png", real);
        b = read_png_file(icon, len);
    } else if (S_ISREG(st.st_mode) && read_pkg(real, &info, &at, &n, err, sizeof(err))) {
        b = read_png(real, at, n);
        if (b) *len = (size_t)n;
    } else {
        return NULL;
    }
    return b ? b : title_icon(info.title_id, len);
}

unsigned char *pkg_title_icon(const char *title_id, size_t *len)
{
    *len = 0;
    return title_id ? title_icon(title_id, len) : NULL;
}

int pkg_is_title_installed(const char *title_id, char *ver_out, size_t vn)
{
    char tmp[16] = "";
    int ok = installed_title(title_id, tmp, sizeof(tmp));
    if (ver_out && vn) snprintf(ver_out, vn, "%s", tmp);
    return ok;
}

int pkg_is_content_installed(const char *title_id, const char *content_id)
{
#ifndef __PROSPERO__
    (void)title_id; (void)content_id;
    return 0;
#else
    if (!title_id || !title_id_ok(title_id) || !content_id || !content_id[0]) return 0;
    /* Content ID format: EP0102-PPSA31246_00-REREQUIEMDLC0001 -> entitlement label after 2nd '-' */
    const char *d1 = strchr(content_id, '-');
    const char *label = d1 ? strchr(d1 + 1, '-') : NULL;
    if (label && label[1]) label++;
    else label = NULL;

    static const char *const addcont_bases[] = {
        "/user/addcont", "/mnt/ext0/user/addcont", "/mnt/ext1/user/addcont"
    };
    char path[FS_PATH_MAX];
    struct stat st;
    for (size_t i = 0; i < sizeof(addcont_bases) / sizeof(addcont_bases[0]); i++) {
        if (label) {
            snprintf(path, sizeof(path), "%s/%s/%s", addcont_bases[i], title_id, label);
            if (stat(path, &st) == 0) return 1;
        }
        snprintf(path, sizeof(path), "%s/%s/%s", addcont_bases[i], title_id, content_id);
        if (stat(path, &st) == 0) return 1;
    }
    return 0;
#endif
}

#ifdef __PROSPERO__
typedef struct {
    char title_id[16];
    char name[128];
    char version[16];
    char region[16];
    char platform[8];
    char content_id[49];
    char min_fw[16];
    int has_patch;
    int dlc_count;
    int icon;
} inst_game_t;

static void inst_region_of(const char *content_id, char *region, size_t rn)
{
    region[0] = 0;
    if (!content_id || strlen(content_id) < 2) return;
    if (!strncmp(content_id, "UP", 2) || !strncmp(content_id, "US", 2)) snprintf(region, rn, "USA");
    else if (!strncmp(content_id, "EP", 2) || !strncmp(content_id, "EU", 2)) snprintf(region, rn, "EUR");
    else if (!strncmp(content_id, "JP", 2)) snprintf(region, rn, "JPN");
    else if (!strncmp(content_id, "HP", 2) || !strncmp(content_id, "KP", 2)) snprintf(region, rn, "ASIA");
}

static void inst_format_bcd_fw(uint32_t v, char *out, size_t n)
{
    unsigned maj = ((v >> 28) & 0xF) * 10u + ((v >> 24) & 0xF);
    unsigned min = ((v >> 20) & 0xF) * 10u + ((v >> 16) & 0xF);
    if (maj == 0 && min == 0) return;
    if (((v >> 28) & 0xF) > 9 || ((v >> 24) & 0xF) > 9 || ((v >> 20) & 0xF) > 9 || ((v >> 16) & 0xF) > 9) {
        maj = (v >> 24) & 0xFF;
        min = (v >> 16) & 0xFF;
    }
    if (maj > 0 && maj < 99 && min < 100) snprintf(out, n, "%u.%02u", maj, min);
}

static int inst_cmp_ver(const char *a, const char *b)
{
    if (!a || !a[0]) return (b && b[0]) ? -1 : 0;
    if (!b || !b[0]) return 1;
    const char *pa = (*a == 'v' || *a == 'V') ? a + 1 : a;
    const char *pb = (*b == 'v' || *b == 'V') ? b + 1 : b;
    while (*pa || *pb) {
        unsigned long va = 0, vb = 0;
        while (*pa >= '0' && *pa <= '9') { va = va * 10 + (unsigned long)(*pa - '0'); pa++; }
        while (*pb >= '0' && *pb <= '9') { vb = vb * 10 + (unsigned long)(*pb - '0'); pb++; }
        if (va != vb) return va < vb ? -1 : 1;
        if (*pa == '.') pa++;
        if (*pb == '.') pb++;
        if (*pa && !(*pa >= '0' && *pa <= '9')) break;
        if (*pb && !(*pb >= '0' && *pb <= '9')) break;
    }
    return 0;
}

static int cmp_inst_game(const void *a, const void *b)
{
    const inst_game_t *x = (const inst_game_t *)a, *y = (const inst_game_t *)b;
    const char *nx = x->name[0] ? x->name : x->title_id;
    const char *ny = y->name[0] ? y->name : y->title_id;
    return strcasecmp(nx, ny);
}

static int read_meta_dir(const char *dir, pkg_info_t *info, char *min_fw, size_t fwn)
{
    static const char *const names[] = { "param.json", "param.sfo" };
    char path[FS_PATH_MAX + 32], category[8] = "";
    struct stat st;
    memset(info, 0, sizeof(*info));
    if (min_fw && fwn) min_fw[0] = 0;
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > PARAM_MAX) continue;
        FILE *f = fopen(path, "rb");
        unsigned char *b = f ? calloc(1, (size_t)st.st_size + 1) : NULL;
        if (b && read_at(f, 0, b, (size_t)st.st_size)) {
            if (i == 0) {
                const char *p = strchr((const char *)b, '{');
                read_param_json((const char *)b, info);
                if (p && !info->content_id[0]) json_str(p, "contentId", info->content_id, sizeof(info->content_id));
                if (p && min_fw && fwn && !min_fw[0]) {
                    char req[32] = "";
                    if (!json_str(p, "requiredSystemSoftwareVersion", req, sizeof(req)) || !req[0])
                        json_str(p, "sdkVersion", req, sizeof(req));
                    if (req[0]) {
                        unsigned long v = strtoul(req, NULL, 16);
                        if (v > 0) inst_format_bcd_fw((uint32_t)v, min_fw, fwn);
                    }
                }
            } else {
                read_sfo(b, (size_t)st.st_size, info, category, sizeof(category));
            }
        }
        free(b);
        if (f) fclose(f);
        if (info->title_id[0] || info->name[0] || info->version[0] || info->content_id[0]) return 1;
    }
    return 0;
}

static void merge_inst_info(inst_game_t *g, const pkg_info_t *info, const char *min_fw, int is_patch)
{
    if (info->name[0] && (!g->name[0] || !strcmp(g->name, g->title_id)))
        snprintf(g->name, sizeof(g->name), "%s", info->name);
    if (info->content_id[0] && !g->content_id[0]) {
        snprintf(g->content_id, sizeof(g->content_id), "%s", info->content_id);
        inst_region_of(g->content_id, g->region, sizeof(g->region));
    }
    if (info->version[0]) {
        if (!g->version[0] || (is_patch && inst_cmp_ver(info->version, g->version) > 0) ||
            inst_cmp_ver(info->version, g->version) > 0)
            snprintf(g->version, sizeof(g->version), "%s", info->version);
    }
    if (min_fw && min_fw[0] && !g->min_fw[0])
        snprintf(g->min_fw, sizeof(g->min_fw), "%s", min_fw);
}

static int count_addcont_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    int cnt = 0;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        cnt++;
    }
    closedir(d);
    return cnt;
}

static void enrich_installed_game(inst_game_t *g)
{
    static const char *const meta_dirs[] = {
        "/system_data/priv/appmeta/%s",
        "/system_data/priv/appmeta/external/%s",
        "/user/appmeta/%s",
        "/user/appmeta/external/%s",
        "/user/app/%s/sce_sys",
        "/mnt/ext0/user/app/%s/sce_sys",
        "/mnt/ext1/user/app/%s/sce_sys"
    };
    static const char *const patch_pkgs[] = {
        "/user/patch/%s/patch.pkg",
        "/mnt/ext0/user/patch/%s/patch.pkg",
        "/mnt/ext1/user/patch/%s/patch.pkg"
    };
    static const char *const app_pkgs[] = {
        "/user/app/%s/app.pkg",
        "/mnt/ext0/user/app/%s/app.pkg",
        "/mnt/ext1/user/app/%s/app.pkg"
    };
    static const char *const dlc_dirs[] = {
        "/user/addcont/%s",
        "/mnt/ext0/user/addcont/%s",
        "/mnt/ext1/user/addcont/%s"
    };
    char path[FS_PATH_MAX], fw[16], err[128];
    pkg_info_t info;
    struct stat st;

    for (size_t i = 0; i < sizeof(meta_dirs) / sizeof(meta_dirs[0]); i++) {
        snprintf(path, sizeof(path), meta_dirs[i], g->title_id);
        if (read_meta_dir(path, &info, fw, sizeof(fw))) merge_inst_info(g, &info, fw, 0);
    }
    for (size_t i = 0; i < sizeof(patch_pkgs) / sizeof(patch_pkgs[0]); i++) {
        snprintf(path, sizeof(path), patch_pkgs[i], g->title_id);
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
            g->has_patch = 1;
            if (pkg_read(path, &info, err, sizeof(err))) merge_inst_info(g, &info, NULL, 1);
            break;
        }
    }
    if (!g->name[0] || !strcmp(g->name, g->title_id) || !g->version[0] || !g->region[0]) {
        for (size_t i = 0; i < sizeof(app_pkgs) / sizeof(app_pkgs[0]); i++) {
            snprintf(path, sizeof(path), app_pkgs[i], g->title_id);
            if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
                if (pkg_read(path, &info, err, sizeof(err))) merge_inst_info(g, &info, NULL, 0);
                break;
            }
        }
    }
    for (size_t i = 0; i < sizeof(dlc_dirs) / sizeof(dlc_dirs[0]); i++) {
        snprintf(path, sizeof(path), dlc_dirs[i], g->title_id);
        g->dlc_count += count_addcont_dir(path);
    }
    if (!g->name[0]) snprintf(g->name, sizeof(g->name), "%s", g->title_id);
}

static int has_inst_game(const inst_game_t *list, int n, const char *tid)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(list[i].title_id, tid)) return 1;
    return 0;
}
#endif

void pkg_installed_json(jb_t *b)
{
#ifndef __PROSPERO__
    jb_printf(b, "{\"games\":[]}");
#else
    static const char *const meta_bases[] = {
        "/system_data/priv/appmeta", "/system_data/priv/appmeta/external",
        "/user/appmeta", "/user/appmeta/external"
    };
    static const char *const app_bases[] = { "/user/app", "/mnt/ext0/user/app", "/mnt/ext1/user/app" };
    const int MAX_INST = 256;
    inst_game_t *list = calloc((size_t)MAX_INST, sizeof(*list));
    int n = 0;
    if (!list) {
        jb_printf(b, "{\"games\":[]}");
        return;
    }
    char icon[96], ver_chk[16];
    struct dirent *e;

    for (size_t i = 0; i < sizeof(meta_bases) / sizeof(meta_bases[0]) && n < MAX_INST; i++) {
        DIR *d = opendir(meta_bases[i]);
        while (d && n < MAX_INST && (e = readdir(d)) != NULL) {
            if (!title_id_ok(e->d_name) || (strncmp(e->d_name, "PPSA", 4) && strncmp(e->d_name, "CUSA", 4))) continue;
            if (has_inst_game(list, n, e->d_name)) continue;
            if (!installed_title(e->d_name, ver_chk, sizeof(ver_chk))) continue;
            inst_game_t *g = &list[n++];
            snprintf(g->title_id, sizeof(g->title_id), "%s", e->d_name);
            if (ver_chk[0]) snprintf(g->version, sizeof(g->version), "%s", ver_chk);
            snprintf(g->platform, sizeof(g->platform), "%s", !strncmp(e->d_name, "CUSA", 4) ? "PS4" : "PS5");
            g->icon = title_icon_path(e->d_name, icon, sizeof(icon));
            enrich_installed_game(g);
        }
        if (d) closedir(d);
    }

    for (size_t i = 0; i < sizeof(app_bases) / sizeof(app_bases[0]) && n < MAX_INST; i++) {
        DIR *d = opendir(app_bases[i]);
        while (d && n < MAX_INST && (e = readdir(d)) != NULL) {
            if (!title_id_ok(e->d_name) || (strncmp(e->d_name, "PPSA", 4) && strncmp(e->d_name, "CUSA", 4))) continue;
            if (has_inst_game(list, n, e->d_name)) continue;
            inst_game_t *g = &list[n++];
            snprintf(g->title_id, sizeof(g->title_id), "%s", e->d_name);
            snprintf(g->platform, sizeof(g->platform), "%s", !strncmp(e->d_name, "CUSA", 4) ? "PS4" : "PS5");
            g->icon = title_icon_path(e->d_name, icon, sizeof(icon));
            enrich_installed_game(g);
        }
        if (d) closedir(d);
    }

    int named = 0, versioned = 0, regioned = 0;
    for (int i = 0; i < n; i++) {
        if (list[i].name[0] && strcmp(list[i].name, list[i].title_id) != 0) named++;
        if (list[i].version[0]) versioned++;
        if (list[i].region[0]) regioned++;
    }
    log_line("pkg: installed games %d (named %d, version %d, region %d)", n, named, versioned, regioned);

    qsort(list, (size_t)n, sizeof(*list), cmp_inst_game);
    jb_printf(b, "{\"games\":[");
    for (int i = 0; i < n; i++) {
        const inst_game_t *g = &list[i];
        jb_printf(b, "%s{\"title_id\":", i ? "," : "");
        jb_str(b, g->title_id);
        jb_printf(b, ",\"name\":"); jb_str(b, g->name);
        jb_printf(b, ",\"version\":"); jb_str(b, g->version);
        jb_printf(b, ",\"region\":"); jb_str(b, g->region);
        jb_printf(b, ",\"platform\":"); jb_str(b, g->platform);
        jb_printf(b, ",\"content_id\":"); jb_str(b, g->content_id);
        jb_printf(b, ",\"min_fw\":"); jb_str(b, g->min_fw);
        long long size;
        lib_kind_t kind = library_look(g->title_id, icon, 0, &size);
        jb_printf(b, ",\"kind\":\"%s\",\"size\":%lld", library_kind_name(kind), size);
        jb_printf(b, ",\"has_patch\":%s,\"dlc_count\":%d,\"icon\":%s}",
                  g->has_patch ? "true" : "false", g->dlc_count, g->icon ? "true" : "false");
    }
    jb_printf(b, "]}");
    free(list);
#endif
}

void pkg_games_json(const char *dir, jb_t *b)
{
    char real[FS_PATH_MAX], path[FS_PATH_MAX];
    struct stat st;
    int n = 0;
    jb_printf(b, "{\"games\":[");
    DIR *d = fs_resolve(dir, real, sizeof(real)) ? opendir(real) : NULL;
    struct dirent *e;
    while (d && n < GAMES_MAX && (e = readdir(d)) != NULL) {
        pkg_info_t info;
        if (e->d_name[0] == '.') continue;
        int k = snprintf(path, sizeof(path), "%s/%s", real, e->d_name);
        if (k < 0 || (size_t)k >= sizeof(path) || stat(path, &st) != 0 || !S_ISDIR(st.st_mode) || !read_game_dir(path, &info)) continue;
        /* A folder without its own picture shows the installed game's, when there is one */
        char icon[96];
        if (!info.icon) info.icon = title_icon_path(info.title_id, icon, sizeof(icon));
        jb_printf(b, "%s{", n++ ? "," : "");
        info_json(b, path, &info);
        jb_printf(b, "}");
    }
    if (d) closedir(d);
    jb_printf(b, "]}");
}

/* ---------- the PS5's installer ---------- */

/* Removes the parent folder of a deleted PKG if it is a nested extraction subfolder and now empty. */
static void remove_empty_parent(const char *file_path)
{
    if (!file_path || !file_path[0]) return;
    char dir[FS_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", file_path);
    char *sl = strrchr(dir, '/');
    if (!sl || sl == dir) return;
    *sl = 0;
    int slashes = 0;
    for (const char *p = dir; *p; p++)
        if (*p == '/') slashes++;
    if (slashes < 3) return;
    if (rmdir(dir) == 0) {
        log_line("pkg: removed empty folder %s", dir);
        if (g_changed) g_changed(dir, NULL);
    }
}

#ifdef __PROSPERO__

#define AUTHID_SYSTEM    0x4801000000000013ULL
#define AUTHID_SHELLCORE 0x3800000000000010ULL

/* The layouts the homebrew community found for libSceAppInstUtil */
typedef struct {
    const char *uri, *ex_uri, *scenario, *content_id, *name, *icon;
    uint64_t rest[8];
} inst_meta_t;

typedef struct {
    char content_id[48];
    int type, platform;
} inst_info_t;

typedef struct {
    char bytes[0x2700];
} inst_playgo_t;

typedef struct {
    char status[16], source[8];
    uint32_t remaining;
    uint64_t got, first_chunk, total;
    uint32_t promote;
    struct {
        int32_t code, version;
        char text[512], type[9];
    } error;
    int32_t local_percent;
    _Bool copy_only;
    char rest[256];
} inst_status_t;

static int (*g_init)(void), (*g_term)(void), (*g_install)(inst_meta_t *, inst_info_t *, inst_playgo_t *);
static int (*g_status)(const char *, inst_status_t *);
static int (*g_uninstall)(const char *, void *, void *);
static int g_ready;

/* Looked up at run time: a function missing on a firmware must not keep the payload from starting */
static void *symbol(const char *name)
{
    uint32_t handle;
    void *p = dlsym(RTLD_DEFAULT, name);
    if (!p && kernel_dynlib_handle(-1, "libSceAppInstUtil.sprx", &handle) == 0) p = (void *)kernel_dynlib_dlsym(-1, handle, name);
    return p;
}

static int installer_ready(void)
{
    if (g_ready) return 0;
    if (!g_init) {
        g_init = (int (*)(void))symbol("sceAppInstUtilInitialize");
        g_term = (int (*)(void))symbol("sceAppInstUtilTerminate");
        g_install = (int (*)(inst_meta_t *, inst_info_t *, inst_playgo_t *))symbol("sceAppInstUtilInstallByPackage");
        g_status = (int (*)(const char *, inst_status_t *))symbol("sceAppInstUtilGetInstallStatus");
        g_uninstall = (int (*)(const char *, void *, void *))symbol("sceAppInstUtilAppUnInstall");
        log_line("pkg: installer functions: initialize %s, terminate %s, install %s, status %s", g_init ? "found" : "missing",
                 g_term ? "found" : "missing", g_install ? "found" : "missing", g_status ? "found" : "missing");
    }
    if (!g_init || !g_install || !g_status) return -1;
    int err = g_init();
    log_line("pkg: installer started (0x%08x)", (unsigned)err);
    g_ready = err == 0;
    return err;
}

static void installer_close(void)
{
    if (g_ready && g_term) log_line("pkg: installer stopped (0x%08x)", (unsigned)g_term());
    g_ready = 0;
}

/* One try, with the process's rights as authid while it lasts (0 for the ones it has) */
static int install_once(const job_t *j, uint64_t authid, char *content_id, size_t n)
{
    /* static: the system may read these after the call returned */
    static char uri[FS_PATH_MAX + 8], name[128];
    static inst_meta_t meta;
    static inst_info_t info;
    static inst_playgo_t playgo;
    int err = installer_ready();
    if (err) return err;
    memset(&meta, 0, sizeof(meta));
    memset(&info, 0, sizeof(info));
    memset(&playgo, 0, sizeof(playgo));
    /* The installer sees the payload's /data as /user/data */
    if (!strncmp(j->path, "http://", 7) || !strncmp(j->path, "https://", 8)) snprintf(uri, sizeof(uri), "%s", j->path);
    else snprintf(uri, sizeof(uri), "%s%s", strncmp(j->path, "/data/", 6) ? "" : "/user", j->path);
    snprintf(name, sizeof(name), "%s", j->info.name[0] ? j->info.name : strrchr(j->path, '/') + 1);
    meta.uri = uri;
    meta.ex_uri = meta.scenario = meta.content_id = meta.icon = "";
    meta.name = name;
    uint64_t mine = authid ? kernel_get_ucred_authid(-1) : 0;
    if (mine) kernel_set_ucred_authid(-1, authid);
    err = g_install(&meta, &info, &playgo);
    if (mine) kernel_set_ucred_authid(-1, mine);
    log_line("pkg: install asked for with %s rights: 0x%08x", authid == AUTHID_SYSTEM ? "system" : authid ? "ShellCore" : "our own",
             (unsigned)err);
    if (!err) snprintf(content_id, n, "%.47s", info.content_id);
    return err;
}

static int installer_submit(const job_t *j, char *content_id, size_t n)
{
    /* The firmware is in decimal digits: 0x1360.... is 13.60. The older ones only take a local
     * package under ShellCore's rights (ProsperoMgr). */
    unsigned fw = (unsigned)kernel_get_fw_version() >> 24;
    int err = install_once(j, (fw >> 4) * 10 + (fw & 15) >= 11 ? AUTHID_SYSTEM : AUTHID_SHELLCORE, content_id, n);
    if (!err) return 0;
    /* A refusal leaves the library useless in this process until it is started again (ProsperoMgr) */
    installer_close();
    if ((unsigned)err == ERR_SPACE || (unsigned)err == ERR_SPACE_2) return err;
    err = install_once(j, 0, content_id, n);
    if (err) installer_close();
    return err;
}

static int installer_submit_locked(const job_t *j, char *content_id, size_t n)
{
    pthread_mutex_lock(&g_inst_lock);
    int err = installer_submit(j, content_id, n);
    pthread_mutex_unlock(&g_inst_lock);
    return err;
}

static int installer_poll(const char *content_id, progress_t *p)
{
    static inst_status_t s;
    memset(p, 0, sizeof(*p));
    int err = installer_ready();
    if (err) return err;
    memset(&s, 0, sizeof(s));
    err = g_status(content_id, &s);
    if (err) return err;
    snprintf(p->status, sizeof(p->status), "%.16s", s.status);
    p->got = (long long)s.got;
    p->total = (long long)s.total;
    p->error = (unsigned)s.error.code;
    return 0;
}

static int installer_poll_locked(const char *content_id, progress_t *p)
{
    pthread_mutex_lock(&g_inst_lock);
    int err = installer_poll(content_id, p);
    pthread_mutex_unlock(&g_inst_lock);
    return err;
}

#else

/* On a PC: a stand-in that takes every package and finishes it in a few polls */
static int g_polls;

static int installer_submit(const job_t *j, char *content_id, size_t n)
{
    g_polls = 0;
    snprintf(content_id, n, "%s", j->info.content_id[0] ? j->info.content_id : "TEST00000_STREAM");
    return 0;
}

static int installer_submit_locked(const job_t *j, char *content_id, size_t n)
{
    pthread_mutex_lock(&g_inst_lock);
    int err = installer_submit(j, content_id, n);
    pthread_mutex_unlock(&g_inst_lock);
    return err;
}

static int installer_poll(const char *content_id, progress_t *p)
{
    (void)content_id;
    memset(p, 0, sizeof(*p));
    g_polls++;
    p->total = 4;
    p->got = g_polls < 4 ? g_polls : 4;
    snprintf(p->status, sizeof(p->status), "%s", g_polls < 4 ? "installing" : "completed");
    return 0;
}

static int installer_poll_locked(const char *content_id, progress_t *p)
{
    pthread_mutex_lock(&g_inst_lock);
    int err = installer_poll(content_id, p);
    pthread_mutex_unlock(&g_inst_lock);
    return err;
}

#endif

/* ---------- the queue ---------- */

static void info_json(jb_t *b, const char *path, const pkg_info_t *i)
{
    jb_printf(b, "\"path\":");
    jb_str(b, path);
    jb_printf(b, ",\"name\":");
    jb_str(b, i->name);
    jb_printf(b, ",\"title_id\":");
    jb_str(b, i->title_id);
    jb_printf(b, ",\"content_id\":");
    jb_str(b, i->content_id);
    jb_printf(b, ",\"version\":");
    jb_str(b, i->version);
    jb_printf(b, ",\"kind\":\"%s\",\"size\":%lld,\"icon\":%s", i->kind, i->size, i->icon ? "true" : "false");
}

/* Free bytes where games are installed: the console's own storage. -1 when it is not known. */
static long long install_free(void)
{
#ifdef __PROSPERO__
    long long f = fs_free_bytes("/user");
    return f >= 0 ? f : fs_free_bytes("/data");
#else
    return fs_free_bytes(g_dir);
#endif
}

/* 0, with the reason in err, when the package does not fit on the console */
static int room_for(long long size, char *err, size_t errn)
{
    long long have = install_free();
    if (have < 0 || size + ROOM_MARGIN <= have) return 1;
    snprintf(err, errn, "not enough space on the PS5: needs %.2f GB, %.2f GB free", (double)size / 1073741824.0,
             (double)have / 1073741824.0);
    return 0;
}

static void jobs_json(jb_t *b, int newest_first)
{
    jb_printf(b, "\"installs\":[");
    for (int i = 0; i < g_n; i++) {
        const job_t *j = &g_jobs[newest_first ? g_n - 1 - i : i];
        jb_printf(b, "%s{\"id\":%d,\"state\":\"%s\",", i ? "," : "", j->id, k_state[j->state]);
        info_json(b, j->path, &j->info);
        jb_printf(b, ",\"time\":%lld,\"got\":%lld,\"total\":%lld,\"code\":%lld,\"delete_after\":%s,\"deleted\":%s,\"error\":", j->time, j->got,
                  j->total, (long long)j->code, j->delete_after ? "true" : "false", j->deleted ? "true" : "false");
        jb_str(b, j->error);
        jb_printf(b, "}");
    }
    jb_printf(b, "]");
}

static void save_locked(void)
{
    char tmp[FS_PATH_MAX + 40];
    jb_t b;
    jb_init(&b);
    jb_printf(&b, "{");
    jobs_json(&b, 0);
    jb_printf(&b, "}\n");
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_file);
    FILE *f = b.failed ? NULL : fopen(tmp, "wb");
    int ok = f && fwrite(b.buf, 1, b.len, f) == b.len;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, g_file) != 0) log_line("pkg: list not saved");
    jb_free(&b);
}

static void load_locked(void)
{
    g_n = 0;
    FILE *f = fopen(g_file, "rb");
    char *s = f ? calloc(1, JOBS_MAX_BYTES) : NULL;
    if (s && fread(s, 1, JOBS_MAX_BYTES - 1, f) > 0) {
        const char *p = json_get(s, "installs"), *item;
        char v[16];
        while (p && g_n < MAX_JOBS && (p = json_next(p, &item)) != NULL) {
            job_t *j = &g_jobs[g_n++];
            memset(j, 0, sizeof(*j));
            j->id = (int)json_num(item, "id", 0);
            json_str(item, "path", j->path, sizeof(j->path));
            json_str(item, "name", j->info.name, sizeof(j->info.name));
            json_str(item, "title_id", j->info.title_id, sizeof(j->info.title_id));
            json_str(item, "content_id", j->info.content_id, sizeof(j->info.content_id));
            json_str(item, "version", j->info.version, sizeof(j->info.version));
            json_str(item, "kind", j->info.kind, sizeof(j->info.kind));
            j->info.size = json_num(item, "size", 0);
            j->info.icon = json_bool(item, "icon", 0);
            j->time = json_num(item, "time", 0);
            j->got = json_num(item, "got", 0);
            j->total = json_num(item, "total", 0);
            j->code = (unsigned)json_num(item, "code", 0);
            j->delete_after = json_bool(item, "delete_after", 0);
            j->deleted = json_bool(item, "deleted", 0);
            json_str(item, "error", j->error, sizeof(j->error));
            json_str(item, "state", v, sizeof(v));
            for (int k = 0; k < P_COUNT; k++)
                if (!strcmp(v, k_state[k])) j->state = k;
            if (j->path[0] != '/') g_n--;
        }
    }
    free(s);
    if (f) fclose(f);
    log_line("pkg: %d record(s)", g_n);
}

static const char *file_name(const job_t *j)
{
    return strrchr(j->path, '/') + 1;
}

static job_t *find_locked(int id)
{
    for (int i = 0; i < g_n; i++)
        if (g_jobs[i].id == id) return &g_jobs[i];
    return NULL;
}

static int open_job(const job_t *j)
{
    return j->state == P_WAITING || j->state == P_INSTALLING;
}

static int rank(const job_t *j)
{
    return !strcmp(j->info.kind, "game") ? 0 : !strcmp(j->info.kind, "update") ? 1 : 2;
}

/* The one being installed, or else the next: the oldest waiting, but a game goes before its own
 * updates, and these before its DLC */
static job_t *current_locked(void)
{
    job_t *next = NULL;
    for (int i = 0; i < g_n; i++) {
        job_t *j = &g_jobs[i];
        if (j->state == P_INSTALLING) return j;
        if (j->state != P_WAITING) continue;
        if (!next || (j->info.title_id[0] && !strcmp(j->info.title_id, next->info.title_id) && rank(j) < rank(next))) next = j;
    }
    return next;
}

static void finish_locked(job_t *j, int state, const char *error, unsigned code)
{
    j->state = state;
    j->code = code;
    snprintf(j->error, sizeof(j->error), "%s", error);
    log_line("pkg: %s: %s%s%s (0x%08x)", file_name(j), k_state[state], error[0] ? ": " : "", error, code);
    if (state == P_DONE || state == P_FAILED)
        notify_ps5(ui_text(state == P_DONE ? UI_PKG_DONE : UI_PKG_FAILED), j->info.name[0] ? j->info.name : file_name(j));
    save_locked();
}

static const char *why(unsigned code)
{
    return code == ERR_SPACE || code == ERR_SPACE_2 ? "space" : code == ERR_REFUSED ? "refused" : "installer";
}

static void submit(const job_t *copy)
{
    char cid[49] = "";
    char err[160];
    struct stat st;
    /* Another installation may have taken the room since this one was queued */
    int gone = stat(copy->path, &st) != 0, full = !gone && !room_for(copy->info.size, err, sizeof(err));
    int code = gone || full ? 0 : installer_submit_locked(copy, cid, sizeof(cid));
    if (full) log_line("pkg: %s: %s", file_name(copy), err);
    pthread_mutex_lock(&g_lock);
    job_t *j = find_locked(copy->id);
    if (j && (gone || full || code)) {
        finish_locked(j, P_FAILED, gone ? "gone" : full ? "space" : why((unsigned)code), (unsigned)code);
    } else if (j) {
        if (cid[0]) snprintf(j->info.content_id, sizeof(j->info.content_id), "%s", cid);
        j->silent = 0;
        j->playable = 0;
        log_line("pkg: the PS5 took %s (%s)", file_name(j), j->info.content_id);
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
}

static void follow(const job_t *copy)
{
    static char said[17];
    progress_t p;
    char del_path[FS_PATH_MAX] = "";
    int del_id = 0;
    int err = installer_poll_locked(copy->info.content_id, &p);
    if (!err && strcmp(said, p.status)) {
        snprintf(said, sizeof(said), "%s", p.status);
        log_line("pkg: status %s, %lld of %lld bytes, error 0x%08x", p.status, p.got, p.total, p.error);
    }
    pthread_mutex_lock(&g_lock);
    job_t *j = find_locked(copy->id);
    if (!j || j->state != P_INSTALLING) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    if (err || !p.status[0] || !strcmp(p.status, "none")) {
        if (++j->silent >= SILENT_POLLS) finish_locked(j, P_UNKNOWN, "unknown", (unsigned)err);
    } else {
        j->silent = 0;
        j->got = p.got;
        j->total = p.total;
        /* A package can be "playable" before its installation ended */
        int played = !strcmp(p.status, "playable") && p.total > 0 && p.got >= p.total;
        if (!played) j->playable = 0;
        else if (!j->playable) j->playable = now_ms();
        if (p.error || !strcmp(p.status, "error")) {
            finish_locked(j, P_FAILED, why(p.error), p.error);
        } else if (!strcmp(p.status, "completed") || (j->playable && now_ms() - j->playable >= PLAYABLE_MS)) {
            finish_locked(j, P_DONE, "", 0);
            if (j->delete_after) {
                snprintf(del_path, sizeof(del_path), "%s", j->path);
                del_id = j->id;
            }
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (del_path[0]) {
        char real[FS_PATH_MAX];
        struct stat st;
        if (fs_resolve(del_path, real, sizeof(real)) && stat(real, &st) == 0 && S_ISREG(st.st_mode)) {
            if (unlink(real) == 0) {
                pthread_mutex_lock(&g_lock);
                job_t *dj = find_locked(del_id);
                if (dj) {
                    dj->deleted = 1;
                    save_locked();
                }
                pthread_mutex_unlock(&g_lock);
                log_line("pkg: deleted %s after install", strrchr(real, '/') + 1);
                if (g_changed) g_changed(real, NULL);
                remove_empty_parent(real);
            } else {
                log_line("pkg: could not delete %s after install (%s)", strrchr(del_path, '/') + 1, strerror(errno));
            }
        }
    }
}

static void *worker(void *arg)
{
    static job_t copy;
    (void)arg;
    while (g_running) {
        int fresh = 0, have = 0;
        pthread_mutex_lock(&g_lock);
        job_t *j = current_locked();
        if (j) {
            have = 1;
            fresh = j->state == P_WAITING;
            if (fresh) {
                j->state = P_INSTALLING;
                save_locked();
            }
            copy = *j;
        }
        pthread_mutex_unlock(&g_lock);
        if (have && fresh) submit(&copy);
        else if (have) follow(&copy);
        for (int i = 0; i < (have ? POLL_MS : 500) / 100 && g_running; i++) sleep_ms(100);
    }
    return NULL;
}

#define MAX_INST_LINKS 200
#define MAX_LINK_CIDS  16
#define LINKS_FILE_MAX (512 * 1024)

typedef struct {
    char orig_url[1024];
    char filename[256];
    long long size;
    char title_id[16];
    char kind[16];
    char version[24];
    char cids[MAX_LINK_CIDS][49];
    int ncids;
    long long time;
} inst_link_t;

static inst_link_t *g_ilinks;
static int g_nilinks;
static char g_ilinks_file[FS_PATH_MAX + 40];

static void norm_link_url(const char *in, char *out, size_t n)
{
    if (!in || !in[0]) { if (n) out[0] = 0; return; }
    size_t i = 0;
    while (in[i] && in[i] != '#' && i + 1 < n) { out[i] = in[i]; i++; }
    out[i] = 0;
}

static void save_ilinks_locked(void)
{
    if (!g_ilinks_file[0] || !g_ilinks) return;
    jb_t b;
    char tmp[FS_PATH_MAX + 48];
    jb_init(&b);
    jb_printf(&b, "{\"links\":[");
    for (int i = 0; i < g_nilinks; i++) {
        const inst_link_t *r = &g_ilinks[i];
        jb_printf(&b, "%s{\"url\":", i ? "," : ""); jb_str(&b, r->orig_url);
        jb_printf(&b, ",\"filename\":"); jb_str(&b, r->filename);
        jb_printf(&b, ",\"size\":%lld,\"title_id\":", r->size); jb_str(&b, r->title_id);
        jb_printf(&b, ",\"kind\":"); jb_str(&b, r->kind);
        jb_printf(&b, ",\"version\":"); jb_str(&b, r->version);
        jb_printf(&b, ",\"time\":%lld,\"cids\":[", r->time);
        for (int k = 0; k < r->ncids; k++) {
            if (k) jb_printf(&b, ",");
            jb_str(&b, r->cids[k]);
        }
        jb_printf(&b, "]}");
    }
    jb_printf(&b, "]}\n");
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_ilinks_file);
    FILE *f = b.failed ? NULL : fopen(tmp, "wb");
    int ok = f && fwrite(b.buf, 1, b.len, f) == b.len;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, g_ilinks_file) != 0) log_line("pkg: failed to save installed_links.json");
    jb_free(&b);
}

static void load_ilinks_locked(const char *state_dir)
{
    snprintf(g_ilinks_file, sizeof(g_ilinks_file), "%s/installed_links.json", state_dir);
    if (!g_ilinks) g_ilinks = calloc(MAX_INST_LINKS, sizeof(*g_ilinks));
    g_nilinks = 0;
    if (!g_ilinks) return;
    FILE *f = fopen(g_ilinks_file, "rb");
    if (!f) return;
    char *s = calloc(1, LINKS_FILE_MAX);
    if (s && fread(s, 1, LINKS_FILE_MAX - 1, f) > 0) {
        const char *p = json_get(s, "links"), *item, *q, *ci;
        while (p && g_nilinks < MAX_INST_LINKS && (p = json_next(p, &item)) != NULL) {
            inst_link_t *r = &g_ilinks[g_nilinks++];
            memset(r, 0, sizeof(*r));
            json_str(item, "url", r->orig_url, sizeof(r->orig_url));
            json_str(item, "filename", r->filename, sizeof(r->filename));
            r->size = json_num(item, "size", 0);
            json_str(item, "title_id", r->title_id, sizeof(r->title_id));
            json_str(item, "kind", r->kind, sizeof(r->kind));
            json_str(item, "version", r->version, sizeof(r->version));
            r->time = json_num(item, "time", 0);
            for (q = json_get(item, "cids"); q && r->ncids < MAX_LINK_CIDS && (q = json_next(q, &ci)) != NULL;)
                if (json_str_at(ci, r->cids[r->ncids], sizeof(r->cids[0])) && r->cids[r->ncids][0]) r->ncids++;
        }
    }
    free(s);
    fclose(f);
}

void pkg_record_installed_link(const char *orig_url, const char *filename, long long size,
                               const char *title_id, const char *kind, const char *version,
                               const char cids[][49], int ncids)
{
    if ((!orig_url || !orig_url[0]) && (!filename || !filename[0])) return;
    if (!title_id || !title_id[0]) return;
    char u[1024];
    norm_link_url(orig_url, u, sizeof(u));
    const char *fn = filename ? filename : "";
    const char *sl = strrchr(fn, '/');
    if (sl && sl[1]) fn = sl + 1;

    pthread_mutex_lock(&g_lock);
    if (!g_ilinks) g_ilinks = calloc(MAX_INST_LINKS, sizeof(*g_ilinks));
    if (!g_ilinks) { pthread_mutex_unlock(&g_lock); return; }
    int idx = -1;
    for (int i = 0; i < g_nilinks; i++) {
        if ((u[0] && g_ilinks[i].orig_url[0] && !strcmp(g_ilinks[i].orig_url, u)) ||
            (fn[0] && size > 0 && g_ilinks[i].size == size && !strcasecmp(g_ilinks[i].filename, fn))) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        if (g_nilinks >= MAX_INST_LINKS) {
            memmove(&g_ilinks[0], &g_ilinks[1], sizeof(g_ilinks[0]) * (MAX_INST_LINKS - 1));
            g_nilinks = MAX_INST_LINKS - 1;
        }
        idx = g_nilinks++;
    }
    inst_link_t *r = &g_ilinks[idx];
    memset(r, 0, sizeof(*r));
    snprintf(r->orig_url, sizeof(r->orig_url), "%s", u);
    snprintf(r->filename, sizeof(r->filename), "%s", fn);
    r->size = size > 0 ? size : 0;
    snprintf(r->title_id, sizeof(r->title_id), "%s", title_id);
    snprintf(r->kind, sizeof(r->kind), "%s", kind && kind[0] ? kind : "dlc");
    snprintf(r->version, sizeof(r->version), "%s", version ? version : "");
    r->time = (long long)time(NULL);
    for (int k = 0; k < ncids && k < MAX_LINK_CIDS; k++) {
        if (cids[k][0]) snprintf(r->cids[r->ncids++], sizeof(r->cids[0]), "%s", cids[k]);
    }
    save_ilinks_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("pkg: recorded installed link (%s, tid=%s, kind=%s, cids=%d)", fn[0] ? fn : "url", title_id, r->kind, r->ncids);
}

int pkg_check_installed_link(const char *orig_url, const char *filename, long long size,
                             char *title_id_out, size_t tn, char *kind_out, size_t kn)
{
    char u[1024];
    norm_link_url(orig_url, u, sizeof(u));
    const char *fn = filename ? filename : "";
    const char *sl = strrchr(fn, '/');
    if (sl && sl[1]) fn = sl + 1;

    inst_link_t match;
    int found = 0;
    pthread_mutex_lock(&g_lock);
    if (g_ilinks) {
        for (int i = g_nilinks - 1; i >= 0; i--) {
            const inst_link_t *r = &g_ilinks[i];
            int url_ok = u[0] && r->orig_url[0] && !strcmp(r->orig_url, u);
            int fn_ok = fn[0] && r->filename[0] && !strcasecmp(r->filename, fn) &&
                        (size <= 0 || r->size <= 0 || r->size == size);
            if (url_ok || fn_ok) {
                match = *r;
                found = 1;
                break;
            }
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (!found || !match.title_id[0]) return 0;

    /* Live PS5 verification: never false-positive if the user uninstalled the game or DLC! */
    int live = 0;
    if (!strcmp(match.kind, "dlc") && match.ncids > 0) {
        live = 1;
        for (int k = 0; k < match.ncids; k++) {
            if (!pkg_is_content_installed(match.title_id, match.cids[k])) { live = 0; break; }
        }
    } else if (!strcmp(match.kind, "game") || !strcmp(match.kind, "base")) {
        char ver[16] = "";
        live = installed_title(match.title_id, ver, sizeof(ver));
    } else if (!strcmp(match.kind, "update")) {
        char ver[16] = "";
        if (installed_title(match.title_id, ver, sizeof(ver)) && ver[0] && match.version[0]) {
#ifdef __PROSPERO__
            live = inst_cmp_ver(ver, match.version) >= 0;
#else
            live = strcmp(ver, match.version) >= 0;
#endif
        }
    }
    if (!live) return 0;
    if (title_id_out && tn) snprintf(title_id_out, tn, "%s", match.title_id);
    if (kind_out && kn) snprintf(kind_out, kn, "%s", match.kind);
    return 1;
}

int pkg_init(const char *state_dir)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_file, sizeof(g_file), "%s/pkg.json", state_dir);
    snprintf(g_dir, sizeof(g_dir), "%s", state_dir);
    load_locked();
    load_ilinks_locked(state_dir);
    pthread_mutex_unlock(&g_lock);
    g_running = 1;
    if (thread_start(&g_thread, worker, NULL, "pkg")) return 1;
    g_running = 0;
    return 0;
}

void pkg_stop(void)
{
    if (!g_running) return;
    g_running = 0;
    pthread_join(g_thread, NULL);
    if (g_has_scan) pthread_join(g_scan_thread, NULL);
    g_has_scan = 0;
}

int pkg_check(const char *path, jb_t *b, char *err, size_t errn)
{
    char real[FS_PATH_MAX];
    pkg_info_t info;
    struct stat st;
    if (!fs_resolve(path, real, sizeof(real)) || stat(real, &st) != 0 || !S_ISREG(st.st_mode)) {
        snprintf(err, errn, "the package was not found in the allowed drives");
        return 0;
    }
    if (!pkg_read(real, &info, err, errn)) return 0;
    char version[16], icon[96];
    int there = installed_title(info.title_id, version, sizeof(version));
    int dlc_there = (!strcmp(info.kind, "dlc") && info.title_id[0] && info.content_id[0])
                        ? pkg_is_content_installed(info.title_id, info.content_id) : 0;
    if (!info.icon) info.icon = title_icon_path(info.title_id, icon, sizeof(icon));
    jb_printf(b, "{");
    info_json(b, real, &info);
    jb_printf(b, ",\"installed\":%s,\"dlc_installed\":%s,\"installed_version\":",
              there ? "true" : "false", dlc_there ? "true" : "false");
    jb_str(b, version);
    jb_printf(b, ",\"free\":%lld,\"margin\":%lld}", install_free(), ROOM_MARGIN);
    return 1;
}

int pkg_install_ex(const char *path, int delete_after, int skip_installed, int *skipped_out, char *err, size_t errn)
{
    char real[FS_PATH_MAX];
    pkg_info_t info;
    struct stat st;
    if (skipped_out) *skipped_out = 0;
    if (!fs_resolve(path, real, sizeof(real)) || stat(real, &st) != 0 || !S_ISREG(st.st_mode)) {
        snprintf(err, errn, "the package was not found in the allowed drives");
        return 0;
    }
    if (!pkg_read(real, &info, err, errn)) return 0;
    if (skip_installed && !strcmp(info.kind, "dlc") && info.title_id[0] && info.content_id[0] &&
        pkg_is_content_installed(info.title_id, info.content_id)) {
        const char *base = strrchr(real, '/');
        base = base ? base + 1 : real;
        log_line("pkg: skipping already-installed DLC %s (%s)", base, info.content_id);
        if (delete_after && unlink(real) == 0) {
            log_line("pkg: deleted skipped DLC %s", base);
            if (g_changed) g_changed(real, NULL);
            remove_empty_parent(real);
        }
        notify_ps5(ui_text(UI_DLC_SKIPPED), info.name[0] ? info.name : base);
        if (skipped_out) *skipped_out = 1;
        return 1;
    }
    if (!room_for(info.size, err, errn)) {
        log_line("pkg: %s refused: %s", strrchr(real, '/') + 1, err);
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    int max = 0, there = 0;
    for (int i = 0; i < g_n; i++) {
        if (g_jobs[i].id > max) max = g_jobs[i].id;
        there |= open_job(&g_jobs[i]) && !strcmp(g_jobs[i].path, real);
    }
    /* Full: the oldest one that ended makes room */
    for (int i = 0; !there && g_n == MAX_JOBS && i < g_n; i++) {
        if (open_job(&g_jobs[i])) continue;
        g_n--;
        memmove(&g_jobs[i], &g_jobs[i + 1], sizeof(g_jobs[0]) * (size_t)(g_n - i));
    }
    int ok = !there && g_n < MAX_JOBS;
    if (ok) {
        job_t *j = &g_jobs[g_n++];
        memset(j, 0, sizeof(*j));
        j->id = max + 1;
        snprintf(j->path, sizeof(j->path), "%s", real);
        j->info = info;
        j->time = (long long)time(NULL);
        j->delete_after = delete_after ? 1 : 0;
        log_line("pkg: queued %s (%s, %s, %lld bytes%s)", file_name(j), info.kind, info.content_id, info.size,
                 j->delete_after ? ", delete after" : "");
        save_locked();
    } else {
        snprintf(err, errn, there ? "this package is already being installed" : "the list is full");
    }
    pthread_mutex_unlock(&g_lock);
    return ok;
}

int pkg_install(const char *path, int delete_after, char *err, size_t errn)
{
    return pkg_install_ex(path, delete_after, 0, NULL, err, errn);
}

int pkg_prune(int max_days)
{
    if (max_days <= 0) return 0;
    long long cutoff = (long long)time(NULL) - (long long)max_days * 86400LL;
    int removed = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = g_n - 1; i >= 0; i--) {
        if (!open_job(&g_jobs[i]) && g_jobs[i].time > 0 && g_jobs[i].time < cutoff) {
            g_n--;
            if (i < g_n) memmove(&g_jobs[i], &g_jobs[i + 1], sizeof(g_jobs[0]) * (size_t)(g_n - i));
            removed++;
        }
    }
    if (removed > 0) save_locked();
    pthread_mutex_unlock(&g_lock);
    if (removed > 0) log_line("pkg: pruned %d record(s) older than %d day(s)", removed, max_days);
    return removed;
}

int pkg_remove(int id)
{
    pthread_mutex_lock(&g_lock);
    job_t *j = find_locked(id);
    int ok = j && j->state != P_INSTALLING;
    if (ok) {
        g_n--;
        memmove(j, j + 1, sizeof(*j) * (size_t)(g_n - (j - g_jobs)));
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    return ok;
}

int pkg_is_active(void)
{
    pthread_mutex_lock(&g_lock);
    int on = current_locked() != NULL;
    pthread_mutex_unlock(&g_lock);
    return on;
}

int pkg_install_status(const char *path, char *state_out, size_t sn, char *err_out, size_t en)
{
    int found = 0;
    if (!path || !path[0]) return 0;
    pthread_mutex_lock(&g_lock);
    for (int i = g_n - 1; i >= 0; i--) {
        if (strcmp(g_jobs[i].path, path) != 0) continue;
        found = 1;
        if (state_out && sn) snprintf(state_out, sn, "%s", k_state[g_jobs[i].state]);
        if (err_out && en) snprintf(err_out, en, "%s", g_jobs[i].state == P_FAILED ? g_jobs[i].error : "");
        break;
    }
    pthread_mutex_unlock(&g_lock);
    return found;
}

static int inside(const char *path, const char *dir)
{
    size_t n = strlen(dir);
    return strncmp(path, dir, n) == 0 && (path[n] == 0 || path[n] == '/');
}

int pkg_busy_path(const char *path)
{
    int busy = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_n && !busy; i++) busy = open_job(&g_jobs[i]) && inside(g_jobs[i].path, path);
    pthread_mutex_unlock(&g_lock);
    return busy;
}

/* Returns 1 when the path is still there, at its new place */
static int moved_path(char *path, const char *from, const char *to)
{
    char now[FS_PATH_MAX * 2];
    if (!to) return 0;
    snprintf(now, sizeof(now), "%s%s", to, path + strlen(from));
    if (strlen(now) >= FS_PATH_MAX) return 0;
    memcpy(path, now, strlen(now) + 1);
    return 1;
}

int pkg_install_url(const char *uri, const char *name, long long size, char *content_id, size_t cidn, char *err, size_t errn)
{
    if (!uri || (strncmp(uri, "http://", 7) && strncmp(uri, "https://", 8))) {
        snprintf(err, errn, "invalid package URI");
        return 0;
    }
    if (size > 0 && !room_for(size, err, errn)) {
        log_line("pkg: stream %s: %s", name ? name : uri, err);
        return 0;
    }
    job_t *j = calloc(1, sizeof(*j));
    if (!j) {
        snprintf(err, errn, "out of memory");
        return 0;
    }
    snprintf(j->path, sizeof(j->path), "%s", uri);
    snprintf(j->info.name, sizeof(j->info.name), "%s", name ? name : "package.pkg");
    j->info.size = size;
    content_id[0] = 0;
    int code = installer_submit_locked(j, content_id, cidn);
    free(j);
    if (code) {
        snprintf(err, errn, "installer refused URI (0x%08x)", (unsigned)code);
        return 0;
    }
    log_line("pkg: the PS5 accepted stream URI %s (%s)", uri, content_id);
    return 1;
}

int pkg_poll_url(const char *content_id, char *status, size_t stn, long long *got, long long *total, unsigned *err_code)
{
    progress_t p;
    int err = installer_poll_locked(content_id, &p);
    if (err) return err;
    if (status && stn) snprintf(status, stn, "%s", p.status);
    if (got) *got = p.got;
    if (total) *total = p.total;
    if (err_code) *err_code = p.error;
    return 0;
}

int pkg_uninstall(const char *title_id)
{
    if (!title_id || strlen(title_id) != 9) return 0;
#ifdef __PROSPERO__
    pthread_mutex_lock(&g_inst_lock);
    if (installer_ready() != 0 || !g_uninstall) {
        pthread_mutex_unlock(&g_inst_lock);
        return 0;
    }
    uint64_t mine = kernel_get_ucred_authid(-1);
    if (mine) kernel_set_ucred_authid(-1, AUTHID_SYSTEM);
    int err = g_uninstall(title_id, NULL, NULL);
    if (mine) kernel_set_ucred_authid(-1, mine);
    pthread_mutex_unlock(&g_inst_lock);
    log_line("pkg: uninstalled %s (0x%08x)", title_id, (unsigned)err);
    return err == 0;
#else
    return 0;
#endif
}

int pkg_uninstall_partial(const char *title_id)
{
    return pkg_uninstall(title_id);
}

void pkg_path_changed(const char *from, const char *to)
{
    pthread_mutex_lock(&g_lock);
    for (int i = g_nfound - 1; i >= 0; i--) {
        if (!inside(g_found[i].path, from) || moved_path(g_found[i].path, from, to)) continue;
        g_nfound--;
        memmove(&g_found[i], &g_found[i + 1], sizeof(g_found[0]) * (size_t)(g_nfound - i));
    }
    int changed = 0;
    for (int i = 0; i < g_n; i++)
        if (inside(g_jobs[i].path, from)) changed |= moved_path(g_jobs[i].path, from, to);
    if (changed) save_locked();
    pthread_mutex_unlock(&g_lock);
}

void pkg_json(jb_t *b)
{
    pthread_mutex_lock(&g_lock);
    jb_printf(b, "{");
    jobs_json(b, 1);
    jb_printf(b, ",\"free\":%lld,\"margin\":%lld", install_free(), ROOM_MARGIN);
    jb_printf(b, ",\"scanning\":%s,\"scanned\":%s,\"found\":[", g_scanning ? "true" : "false", g_scanned ? "true" : "false");
    for (int i = 0; i < g_nfound; i++) {
        jb_printf(b, "%s{", i ? "," : "");
        info_json(b, g_found[i].path, &g_found[i].info);
        jb_printf(b, "}");
    }
    jb_printf(b, "]}");
    pthread_mutex_unlock(&g_lock);
}

/* ---------- looking for packages ---------- */

static int is_pkg_name(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".pkg") || !strcasecmp(dot, ".fpkg"));
}

static int (*g_skip)(const char *path);

void pkg_set_skip(int (*skip)(const char *path))
{
    g_skip = skip;
}

static void scan_dir(const char *dir, int depth, int *left)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    char path[FS_PATH_MAX], err[160];
    struct stat st;
    while (d && g_running && *left > 0 && (e = readdir(d)) != NULL) {
        (*left)--;
        if (e->d_name[0] == '.') continue;
        int k = snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        if (k < 0 || (size_t)k >= sizeof(path) || lstat(path, &st) != 0) continue;
        /* "user" is where the PS5 keeps the games installed on an extended drive */
        if (S_ISDIR(st.st_mode) && depth < SCAN_DEPTH && !(depth == 1 && !strcmp(e->d_name, "user"))) {
            scan_dir(path, depth + 1, left);
        } else if (S_ISREG(st.st_mode) && is_pkg_name(e->d_name)) {
            pkg_info_t info;
            if (!pkg_read(path, &info, err, sizeof(err))) continue;
            if (g_skip && g_skip(path)) continue;
            pthread_mutex_lock(&g_lock);
            if (g_nfound < MAX_FOUND) {
                snprintf(g_found[g_nfound].path, FS_PATH_MAX, "%s", path);
                g_found[g_nfound++].info = info;
            }
            pthread_mutex_unlock(&g_lock);
        }
    }
    if (d) closedir(d);
}

static void *scan_main(void *arg)
{
    jb_t b;
    char root[FS_PATH_MAX];
    const char *p, *item;
    int left = SCAN_ENTRIES;
    long long start = now_ms();
    (void)arg;
    jb_init(&b);
    fs_roots_json(&b);
    for (p = b.failed ? NULL : json_get(b.buf, "roots"); p && (p = json_next(p, &item)) != NULL;)
        if (json_str(item, "path", root, sizeof(root))) scan_dir(root, 1, &left);
    jb_free(&b);
    log_line("pkg: %d package(s) found in %lld ms, %d entries looked at", g_nfound, now_ms() - start, SCAN_ENTRIES - left);
    g_scanned = 1;
    g_scanning = 0;
    return NULL;
}

void pkg_scan(void)
{
    if (g_scanning) return;
    if (g_has_scan) pthread_join(g_scan_thread, NULL);
    g_scanning = 1;
    pthread_mutex_lock(&g_lock);
    g_nfound = 0;
    pthread_mutex_unlock(&g_lock);
    g_has_scan = thread_start(&g_scan_thread, scan_main, NULL, "pkg scan");
    if (!g_has_scan) g_scanning = 0;
}
