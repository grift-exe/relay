#include "precheck.h"
#include "alldebrid.h"
#include "http.h"
#include "log.h"
#include "pkg.h"
#include "platform.h"
#include "realdebrid.h"
#include "settings.h"
#include "util.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PC_MAX_ITEMS    32
#define PC_TABLE_MAX    (64 * 1024)
#define PC_PARAM_MAX    (256 * 1024)

static uint32_t pc_be32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t pc_le32(const unsigned char *p)
{
    return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
}

static void pc_field(const unsigned char *p, size_t len, char *out, size_t n)
{
    size_t o = 0;
    for (size_t i = 0; i < len && p[i] && o + 1 < n; i++)
        out[o++] = p[i] < 0x20 ? ' ' : (char)p[i];
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = 0;
}

static int has_ext_ci(const char *s, const char *ext)
{
    if (!s || !ext) return 0;
    size_t sl = strlen(s), el = strlen(ext);
    return sl >= el && !strcasecmp(s + sl - el, ext);
}

static int is_archive_name(const char *s)
{
    return has_ext_ci(s, ".rar") || has_ext_ci(s, ".7z") || has_ext_ci(s, ".zip") ||
           has_ext_ci(s, ".tar") || has_ext_ci(s, ".tar.gz") || has_ext_ci(s, ".tar.xz") ||
           has_ext_ci(s, ".001");
}

static int is_pkg_name(const char *s)
{
    return has_ext_ci(s, ".pkg") || has_ext_ci(s, ".fpkg");
}

static void derive_region(const char *content_id, char *region, size_t rn)
{
    region[0] = 0;
    if (!content_id || strlen(content_id) < 2) return;
    if (!strncmp(content_id, "UP", 2) || !strncmp(content_id, "US", 2)) snprintf(region, rn, "USA");
    else if (!strncmp(content_id, "EP", 2) || !strncmp(content_id, "EU", 2)) snprintf(region, rn, "EUR");
    else if (!strncmp(content_id, "JP", 2)) snprintf(region, rn, "JPN");
    else if (!strncmp(content_id, "HP", 2) || !strncmp(content_id, "KP", 2)) snprintf(region, rn, "ASIA");
}

static void format_bcd_fw(uint32_t v, char *out, size_t n)
{
    unsigned maj = ((v >> 28) & 0xF) * 10u + ((v >> 24) & 0xF);
    unsigned min = ((v >> 20) & 0xF) * 10u + ((v >> 16) & 0xF);
    if (maj == 0 && min == 0) {
        out[0] = 0;
        return;
    }
    if (((v >> 28) & 0xF) > 9 || ((v >> 24) & 0xF) > 9 || ((v >> 20) & 0xF) > 9 || ((v >> 16) & 0xF) > 9) {
        /* Fallback in case value is plain hex instead of BCD */
        maj = (v >> 24) & 0xFF;
        min = (v >> 16) & 0xFF;
    }
    if (maj > 0 && maj < 99 && min < 100) snprintf(out, n, "%u.%02u", maj, min);
    else out[0] = 0;
}

static int parse_fw_num(const char *s)
{
    int maj = 0, min = 0;
    if (!s || !s[0]) return 0;
    if (sscanf(s, "%d.%d", &maj, &min) < 1 || maj <= 0) return 0;
    if (min < 0) min = 0;
    if (min > 99) min = 99;
    return maj * 100 + min;
}

static int range_read(http_sess_t *sess, const char *url, long long start, size_t want,
                      unsigned char *buf, http_info_t *info, char *final_url, size_t final_n)
{
    if (want == 0) return 0;
    long long end = start + (long long)want - 1;
    http_conn_t *c = http_get_reuse(sess, url, start, end, 1, NULL, url, info, final_url, final_n);
    if (!c) return -1;
    if (info->status == 200 && start > 0) {
        http_close_reuse(c, 0);
        return -1;
    }
    size_t got = 0;
    while (got < want) {
        int r = http_read(c, buf + got, want - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    http_close_reuse(c, got == want && info->status == 206);
    return (int)got;
}

static void parse_sfo(const unsigned char *s, size_t n, precheck_info_t *out, char *category, size_t catn)
{
    if (n < 20 || memcmp(s, "\0PSF", 4)) return;
    uint32_t keys = pc_le32(s + 8), data = pc_le32(s + 12), count = pc_le32(s + 16);
    if (keys >= n || data >= n || count > 1024) return;
    for (uint32_t i = 0; i < count && 20 + (size_t)(i + 1) * 16 <= n; i++) {
        const unsigned char *e = s + 20 + (size_t)i * 16;
        size_t k = (size_t)keys + e[0] + ((size_t)e[1] << 8);
        size_t v = (size_t)data + pc_le32(e + 12);
        size_t len = pc_le32(e + 4);
        if (k >= n || v >= n || len > n - v || !memchr(s + k, 0, n - k)) continue;
        const char *key = (const char *)s + k;
        if (!strcmp(key, "TITLE")) pc_field(s + v, len, out->name, sizeof(out->name));
        else if (!strcmp(key, "TITLE_ID")) pc_field(s + v, len, out->title_id, sizeof(out->title_id));
        else if (!strcmp(key, "CATEGORY")) pc_field(s + v, len, category, catn);
        else if (!strcmp(key, "APP_VER")) pc_field(s + v, len, out->version, sizeof(out->version));
        else if (!strcmp(key, "VERSION") && !out->version[0]) pc_field(s + v, len, out->version, sizeof(out->version));
        else if (!strcmp(key, "SYSTEM_VER") && len >= 4) format_bcd_fw(pc_le32(s + v), out->min_fw, sizeof(out->min_fw));
    }
}

static void parse_param_json(const char *s, precheck_info_t *out, int *has_base_meta, int *is_dlc_meta, int *is_upd_meta)
{
    const char *p = strchr(s, '{');
    if (!p) return;
    const char *lp = json_get(p, "localizedParameters");
    if (lp) {
        static const char *const k_langs[] = { "en-US", "pt-BR", "en-GB", "es-ES", "es-419", "fr-FR", "de-DE" };
        for (size_t i = 0; i < sizeof(k_langs) / sizeof(k_langs[0]) && !out->name[0]; i++) {
            const char *lo = json_get(lp, k_langs[i]);
            if (lo) json_str(lo, "titleName", out->name, sizeof(out->name));
        }
    }
    if (!out->name[0]) {
        const char *name = strstr(s, "\"titleName\"");
        if (name && (name = strchr(name + 11, '"')) != NULL) json_str_at(name, out->name, sizeof(out->name));
    }
    json_str(p, "titleId", out->title_id, sizeof(out->title_id));
    json_str(p, "contentVersion", out->version, sizeof(out->version));
    if (json_get(p, "applicationDrmType") || json_get(p, "applicationCategoryType")) *has_base_meta = 1;
    long long cat = json_num(p, "applicationCategoryType", -1);
    if (cat == 0x10000) *is_upd_meta = 1;
    else if (cat == 0x20000) *is_dlc_meta = 1;
    char req[32] = "";
    if (!json_str(p, "requiredSystemSoftwareVersion", req, sizeof(req)) || !req[0])
        json_str(p, "sdkVersion", req, sizeof(req));
    if (req[0]) {
        unsigned long v = strtoul(req, NULL, 16);
        if (v > 0) format_bcd_fw((uint32_t)v, out->min_fw, sizeof(out->min_fw));
    }
}

static int is_direct_candidate(const char *url)
{
    if (!url) return 0;
    /* Known hoster page URLs that normally require Debrid before direct Range reads */
    static const char *const k_hosters[] = {
        "1fichier.com", "rapidgator.net", "rg.to", "mega.nz", "katfile.com",
        "nitroflare.com", "turbobit.net", "ddownload.com", "hexupload.net",
        "usersdrive.com", "clicknupload.", "vikingfile.com", "vik1ngf1le.",
        "filekeeper.net", "mocha.my", "gofile.io", "buzzheavier.com", "bzzhr."
    };
    for (size_t i = 0; i < sizeof(k_hosters) / sizeof(k_hosters[0]); i++) {
        if (strstr(url, k_hosters[i])) return 0;
    }
    return 1;
}

static int is_delim(char c)
{
    return c == 0 || !isalnum((unsigned char)c);
}

static int has_token_ci(const char *s, const char *tok)
{
    size_t tl = strlen(tok);
    for (const char *p = s; *p; p++) {
        if ((p == s || is_delim(p[-1])) && !strncasecmp(p, tok, tl) && is_delim(p[tl]))
            return 1;
    }
    return 0;
}

static void parse_filename_hints(const char *name, precheck_info_t *out)
{
    if (!name || !name[0]) return;
    int got_any = 0;

    /* Title ID: PPSA12345 or CUSA12345 */
    if (!out->title_id[0]) {
        for (const char *p = name; *p; p++) {
            if ((p == name || is_delim(p[-1])) &&
                (!strncasecmp(p, "PPSA", 4) || !strncasecmp(p, "CUSA", 4)) &&
                isdigit((unsigned char)p[4]) && isdigit((unsigned char)p[5]) &&
                isdigit((unsigned char)p[6]) && isdigit((unsigned char)p[7]) &&
                isdigit((unsigned char)p[8]) && is_delim(p[9])) {
                for (int k = 0; k < 4; k++) out->title_id[k] = (char)toupper((unsigned char)p[k]);
                memcpy(out->title_id + 4, p + 4, 5);
                out->title_id[9] = 0;
                got_any = 1;
                break;
            }
        }
    }

    /* Region token */
    if (!out->region[0]) {
        if (has_token_ci(name, "USA") || has_token_ci(name, "US")) {
            snprintf(out->region, sizeof(out->region), "USA");
            got_any = 1;
        } else if (has_token_ci(name, "EUR") || has_token_ci(name, "EU")) {
            snprintf(out->region, sizeof(out->region), "EUR");
            got_any = 1;
        } else if (has_token_ci(name, "JPN") || has_token_ci(name, "JP")) {
            snprintf(out->region, sizeof(out->region), "JPN");
            got_any = 1;
        } else if (has_token_ci(name, "ASIA")) {
            snprintf(out->region, sizeof(out->region), "ASIA");
            got_any = 1;
        }
    }

    /* Version: v01.310.000 or v1.05 */
    if (!out->version[0]) {
        for (const char *p = name; *p; p++) {
            if ((p == name || is_delim(p[-1])) && (p[0] == 'v' || p[0] == 'V') && isdigit((unsigned char)p[1])) {
                const char *q = p + 1;
                int dots = 0;
                while (isdigit((unsigned char)*q) || *q == '.') {
                    if (*q == '.') dots++;
                    q++;
                }
                size_t len = (size_t)(q - (p + 1));
                if (dots >= 1 && len >= 3 && len < sizeof(out->version) && isdigit((unsigned char)q[-1]) && is_delim(*q)) {
                    memcpy(out->version, p + 1, len);
                    out->version[len] = 0;
                    got_any = 1;
                    break;
                }
            }
        }
    }

    /* Package type hint when not already determined */
    if (!out->pkg_type[0]) {
        if (has_token_ci(name, "DLC") || has_token_ci(name, "DLCs") || has_token_ci(name, "AddOn")) {
            snprintf(out->pkg_type, sizeof(out->pkg_type), "dlc");
            got_any = 1;
        } else if (has_token_ci(name, "Update") || has_token_ci(name, "Patch") || has_token_ci(name, "Upd")) {
            snprintf(out->pkg_type, sizeof(out->pkg_type), "update");
            got_any = 1;
        }
    }

    if (got_any && !out->pkg_valid) out->from_filename = 1;
}

static int cmp_ver_str(const char *a, const char *b)
{
    if (!a || !a[0] || !b || !b[0]) return -2;
    const char *pa = (*a == 'v' || *a == 'V') ? a + 1 : a;
    const char *pb = (*b == 'v' || *b == 'V') ? b + 1 : b;
    if (!isdigit((unsigned char)*pa) || !isdigit((unsigned char)*pb)) return -2;
    while (*pa || *pb) {
        unsigned long va = 0, vb = 0;
        while (isdigit((unsigned char)*pa)) { va = va * 10 + (unsigned long)(*pa - '0'); pa++; }
        while (isdigit((unsigned char)*pb)) { vb = vb * 10 + (unsigned long)(*pb - '0'); pb++; }
        if (va != vb) return va < vb ? -1 : 1;
        if (*pa == '.') pa++;
        if (*pb == '.') pb++;
        if (*pa && !isdigit((unsigned char)*pa)) break;
        if (*pb && !isdigit((unsigned char)*pb)) break;
    }
    return 0;
}

static void check_fw(precheck_info_t *out)
{
    if (!out->min_fw[0] || !out->console_fw[0]) return;
    int m = parse_fw_num(out->min_fw);
    int c = parse_fw_num(out->console_fw);
    if (m <= 0 || c <= 0) return;
    out->fw_checked = 1;
    /* PS4 packages (CUSA*) run via backward compatibility on PS5 14.x */
    if (!strncmp(out->title_id, "CUSA", 4) && m <= 1299 && c >= 1400) out->fw_ok = 1;
    else out->fw_ok = (m <= c);
}

void precheck_url(const char *url, const char *password, precheck_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->size = -1;
    out->fw_ok = 1;
    snprintf(out->file_kind, sizeof(out->file_kind), "unknown");
    platform_firmware(out->console_fw, sizeof(out->console_fw));

    if (!url || !url[0]) {
        snprintf(out->note, sizeof(out->note), "empty link");
        return;
    }
    if (!strncasecmp(url, "magnet:?", 8) || has_ext_ci(url, ".torrent")) {
        snprintf(out->note, sizeof(out->note), "torrent/magnet link — verified after metadata loads");
        return;
    }
    if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) {
        snprintf(out->note, sizeof(out->note), "unsupported link format");
        return;
    }

    char *probe_url = malloc(HTTP_URL_MAX);
    char *final_url = malloc(HTTP_URL_MAX);
    unsigned char *hdr = malloc(256);
    if (!probe_url || !final_url || !hdr) {
        free(probe_url); free(final_url); free(hdr);
        snprintf(out->note, sizeof(out->note), "out of memory");
        return;
    }
    snprintf(probe_url, HTTP_URL_MAX, "%s", url);
    final_url[0] = 0;

    long long rd_size = 0;
    int db_ok = 0;
    if (!is_direct_candidate(url) && settings_rd_licensed()) {
        char rerr[192] = "";
        char *resolved = malloc(HTTP_URL_MAX);
        if (resolved) {
            if (rd_resolve_direct(url, password, resolved, HTTP_URL_MAX, &rd_size, rerr, sizeof(rerr))) {
                snprintf(probe_url, HTTP_URL_MAX, "%s", resolved);
                if (rd_size > 0) out->size = rd_size;
                db_ok = 1;
            }
            free(resolved);
        }
    }
    if (!db_ok && !is_direct_candidate(url) && settings_ad_licensed()) {
        char aerr[192] = "";
        char *resolved = malloc(HTTP_URL_MAX);
        if (resolved) {
            if (ad_resolve_direct(url, password, resolved, HTTP_URL_MAX, &rd_size, aerr, sizeof(aerr))) {
                snprintf(probe_url, HTTP_URL_MAX, "%s", resolved);
                if (rd_size > 0) out->size = rd_size;
            }
            free(resolved);
        }
    }

    http_sess_t *sess = http_sess_new();
    http_info_t info;
    memset(&info, 0, sizeof(info));
    int got = range_read(sess, probe_url, 0, 256, hdr, &info, final_url, HTTP_URL_MAX);
    if (got <= 0) {
        if (info.status == 404 || info.status == 410) {
            snprintf(out->note, sizeof(out->note), "link unavailable or expired (HTTP %d)", info.status);
        } else if (info.status > 0) {
            snprintf(out->note, sizeof(out->note), "could not probe link (HTTP %d)", info.status);
        } else {
            snprintf(out->note, sizeof(out->note), "%s", info.error[0] ? info.error : "could not reach server");
        }
        http_sess_free(sess);
        free(probe_url); free(final_url); free(hdr);
        return;
    }

    if (info.range_total > 0) out->size = info.range_total;
    else if (info.length > 0 && out->size < 0) out->size = info.length;

    if (info.filename[0]) snprintf(out->filename, sizeof(out->filename), "%s", info.filename);
    else if (final_url[0]) http_url_name(final_url, out->filename, sizeof(out->filename));
    else http_url_name(probe_url, out->filename, sizeof(out->filename));

    if (info.page || http_looks_like_page((const char *)hdr, (size_t)got)) {
        snprintf(out->note, sizeof(out->note), "hoster or web page — cannot verify before debrid resolves");
        http_sess_free(sess);
        free(probe_url); free(final_url); free(hdr);
        return;
    }

    /* Check archive magic bytes first (archives are valid for extract->install flow) */
    if ((got >= 6 && !memcmp(hdr, "Rar!\x1a\x07", 6)) ||
        (got >= 6 && !memcmp(hdr, "7z\xbc\xaf\x27\x1c", 6)) ||
        (got >= 4 && !memcmp(hdr, "PK\x03\x04", 4)) ||
        is_archive_name(out->filename)) {
        out->probed = 1;
        snprintf(out->file_kind, sizeof(out->file_kind), "archive");
        parse_filename_hints(out->filename, out);
        char l_tid[16] = "", l_kind[16] = "";
        if (pkg_check_installed_link(url, out->filename, out->size, l_tid, sizeof(l_tid), l_kind, sizeof(l_kind))) {
            out->already_installed = 1;
            if (!out->title_id[0] && l_tid[0]) snprintf(out->title_id, sizeof(out->title_id), "%s", l_tid);
            if (!out->pkg_type[0] && l_kind[0]) snprintf(out->pkg_type, sizeof(out->pkg_type), "%s", l_kind);
        }
        snprintf(out->note, sizeof(out->note), "archive file — will download, extract, and install");
        log_line("precheck: archive tid=%s reg=%s ver=%s type=%s installed=%d size=%lld",
                 out->title_id, out->region, out->version, out->pkg_type, out->already_installed, out->size);
        http_sess_free(sess);
        free(probe_url); free(final_url); free(hdr);
        return;
    }

    /* Check PS4/PS5 PKG header magics */
    long long cnt = -1;
    if (got >= 4 && !memcmp(hdr, "\x7f" "CNT", 4)) {
        cnt = 0;
    } else if (got >= 0x60 && !memcmp(hdr, "\x7f" "FIH", 4)) {
        cnt = (long long)(((uint64_t)pc_le32(hdr + 0x5c) << 32) | pc_le32(hdr + 0x58));
    } else if (got >= 0x38 && !memcmp(hdr, "\x7f" "LIH", 4)) {
        cnt = (long long)(((uint64_t)pc_le32(hdr + 0x34) << 32) | pc_le32(hdr + 0x30));
    }

    if (cnt < 0) {
        if (is_pkg_name(out->filename) || is_pkg_name(probe_url)) {
            out->probed = 1;
            out->pkg_valid = 0;
            snprintf(out->file_kind, sizeof(out->file_kind), "invalid");
            snprintf(out->note, sizeof(out->note), "not a valid PS4/PS5 PKG header (corrupt or fake file)");
        } else {
            snprintf(out->note, sizeof(out->note), "could not verify file type from header");
        }
        http_sess_free(sess);
        free(probe_url); free(final_url); free(hdr);
        return;
    }

    /* Valid PKG magic confirmed */
    out->probed = 1;
    out->pkg_valid = 1;
    snprintf(out->file_kind, sizeof(out->file_kind), "pkg");
    snprintf(out->pkg_type, sizeof(out->pkg_type), "base");

    const char *use_url = final_url[0] ? final_url : probe_url;
    unsigned char cnt_hdr[0x100];
    int cgot = 0;
    if (cnt == 0 && got >= 0x100) {
        memcpy(cnt_hdr, hdr, 0x100);
        cgot = 0x100;
    } else {
        cgot = range_read(sess, use_url, cnt, sizeof(cnt_hdr), cnt_hdr, &info, NULL, 0);
    }

    if (cgot < 0x80 || memcmp(cnt_hdr, "\x7f" "CNT", 4) != 0) {
        snprintf(out->note, sizeof(out->note), "PKG header found, metadata table unreadable");
        http_sess_free(sess);
        free(probe_url); free(final_url); free(hdr);
        return;
    }

    pc_field(cnt_hdr + 0x40, 36, out->content_id, sizeof(out->content_id));
    derive_region(out->content_id, out->region, sizeof(out->region));
    uint32_t count = pc_be32(cnt_hdr + 0x10);
    uint32_t table = pc_be32(cnt_hdr + 0x18);
    int delta = cnt_hdr[7] == 0x1e || (pc_be32(cnt_hdr + 0x78) & 0x40100000u) != 0;
    int base_meta = 0, is_dlc_meta = 0, is_upd_meta = 0;
    char category[16] = "";

    if (count > 0 && count <= 2048) {
        size_t tbytes = (size_t)count * 32;
        if (tbytes > PC_TABLE_MAX) tbytes = PC_TABLE_MAX;
        unsigned char *tbl = malloc(tbytes);
        if (tbl) {
            int tgot = range_read(sess, use_url, cnt + table, tbytes, tbl, &info, NULL, 0);
            uint32_t sfo_off = 0, sfo_sz = 0, js_off = 0, js_sz = 0;
            uint32_t entries = tgot > 0 ? (uint32_t)(tgot / 32) : 0;
            for (uint32_t i = 0; i < entries; i++) {
                const unsigned char *e = tbl + (size_t)i * 32;
                uint32_t id = pc_be32(e), off = pc_be32(e + 16), sz = pc_be32(e + 20);
                if (id == 0x407 || id == 0x408) delta = 1;
                if (id == 0x1000 && sz > 0 && sz <= PC_PARAM_MAX) { sfo_off = off; sfo_sz = sz; }
                if (id == 0x2000 && sz > 0 && sz <= PC_PARAM_MAX) { js_off = off; js_sz = sz; }
            }
            free(tbl);

            if (sfo_sz > 0) {
                unsigned char *b = calloc(1, (size_t)sfo_sz + 1);
                if (b && range_read(sess, use_url, cnt + sfo_off, sfo_sz, b, &info, NULL, 0) == (int)sfo_sz) {
                    parse_sfo(b, sfo_sz, out, category, sizeof(category));
                }
                free(b);
            }
            if (js_sz > 0) {
                unsigned char *b = calloc(1, (size_t)js_sz + 1);
                if (b && range_read(sess, use_url, cnt + js_off, js_sz, b, &info, NULL, 0) == (int)js_sz) {
                    parse_param_json((const char *)b, out, &base_meta, &is_dlc_meta, &is_upd_meta);
                }
                free(b);
            }
        }
    }

    if (!out->title_id[0] && strlen(out->content_id) >= 16) {
        snprintf(out->title_id, sizeof(out->title_id), "%.9s", out->content_id + 7);
    }
    if (!strncmp(category, "gp", 2) || is_upd_meta || (!category[0] && delta)) {
        snprintf(out->pkg_type, sizeof(out->pkg_type), "update");
    } else if (!strncmp(category, "ac", 2) || !strncmp(category, "al", 2) || is_dlc_meta ||
               (!category[0] && cnt > 0 && !base_meta && cnt_hdr[7] == 1)) {
        snprintf(out->pkg_type, sizeof(out->pkg_type), "dlc");
    }
    parse_filename_hints(out->filename, out);

    if (out->pkg_valid && !strcmp(out->pkg_type, "dlc") && out->title_id[0] && out->content_id[0]) {
        out->already_installed = pkg_is_content_installed(out->title_id, out->content_id);
    } else if (out->pkg_valid && !strcmp(out->pkg_type, "base") && out->title_id[0]) {
        out->already_installed = pkg_is_title_installed(out->title_id, NULL, 0);
    }
    if (!out->already_installed) {
        char l_tid[16] = "", l_kind[16] = "";
        if (pkg_check_installed_link(url, out->filename, out->size, l_tid, sizeof(l_tid), l_kind, sizeof(l_kind)))
            out->already_installed = 1;
    }

    check_fw(out);

    log_line("precheck: %s valid=%d type=%s tid=%s reg=%s ver=%s min_fw=%s size=%lld",
             out->file_kind, out->pkg_valid, out->pkg_type, out->title_id, out->region,
             out->version, out->min_fw, out->size);

    http_sess_free(sess);
    free(probe_url); free(final_url); free(hdr);
}

void precheck_batch_json(const char *body, jb_t *b)
{
    char console_fw[16] = "";
    platform_firmware(console_fw, sizeof(console_fw));
    const char *arr = json_get(body, "items"), *item;
    if (!arr || *arr != '[') {
        jb_printf(b, "{\"ok\":false,\"error\":\"items array is required\"}");
        return;
    }

    precheck_info_t *res = calloc(PC_MAX_ITEMS, sizeof(*res));
    char (*roles)[16] = calloc(PC_MAX_ITEMS, sizeof(*roles));
    if (!res || !roles) {
        free(res); free(roles);
        jb_printf(b, "{\"ok\":false,\"error\":\"out of memory\"}");
        return;
    }

    int n = 0;
    char *url = malloc(HTTP_URL_MAX);
    char pw[256];
    const char *p = arr;
    while (url && n < PC_MAX_ITEMS && (p = json_next(p, &item)) != NULL) {
        url[0] = 0;
        pw[0] = 0;
        roles[n][0] = 0;
        json_str(item, "url", url, HTTP_URL_MAX);
        json_str(item, "role", roles[n], sizeof(roles[n]));
        json_str(item, "password", pw, sizeof(pw));
        precheck_url(url, pw, &res[n]);
        memset(pw, 0, sizeof(pw));
        n++;
    }
    free(url);

    /* Use supplied base_title_id/region/version (installed PS5 game) when provided, otherwise derive from Base item */
    char base_tid[16] = "", base_reg[16] = "", base_ver[24] = "";
    int external_base = 0;
    if (json_str(body, "base_title_id", base_tid, sizeof(base_tid)) && base_tid[0]) {
        external_base = 1;
        json_str(body, "base_region", base_reg, sizeof(base_reg));
        json_str(body, "base_version", base_ver, sizeof(base_ver));
    } else {
        for (int i = 0; i < n; i++) {
            if ((!strcmp(roles[i], "base") || i == 0) && res[i].title_id[0]) {
                snprintf(base_tid, sizeof(base_tid), "%s", res[i].title_id);
                snprintf(base_reg, sizeof(base_reg), "%s", res[i].region);
                snprintf(base_ver, sizeof(base_ver), "%s", res[i].version);
                break;
            }
        }
    }

    jb_printf(b, "{\"ok\":true,\"console_fw\":");
    jb_str(b, console_fw);
    jb_printf(b, ",\"base_title_id\":");
    jb_str(b, base_tid);
    jb_printf(b, ",\"base_region\":");
    jb_str(b, base_reg);
    jb_printf(b, ",\"base_version\":");
    jb_str(b, base_ver);
    jb_printf(b, ",\"items\":[");
    for (int i = 0; i < n; i++) {
        const precheck_info_t *r = &res[i];
        int is_addon = external_base || strcmp(roles[i], "base") != 0;
        int check_tid = base_tid[0] && r->title_id[0] && is_addon;
        int tid_mismatch = check_tid && strcasecmp(base_tid, r->title_id) != 0;
        int tid_match = check_tid && !strcasecmp(base_tid, r->title_id);
        int check_reg = base_reg[0] && r->region[0] && is_addon;
        int reg_mismatch = check_reg && strcasecmp(base_reg, r->region) != 0;
        int reg_match = check_reg && !strcasecmp(base_reg, r->region);
        const char *ver_cmp = "";
        int is_upd = !strcmp(roles[i], "update") || !strcmp(r->pkg_type, "update");
        if (is_addon && is_upd && base_ver[0] && r->version[0]) {
            int vc = cmp_ver_str(r->version, base_ver);
            if (vc > 0) ver_cmp = "newer";
            else if (vc == 0) ver_cmp = "same";
            else if (vc == -1) ver_cmp = "older";
        }
        const char *compat = "";
        if (is_addon && base_tid[0]) {
            if (tid_mismatch || reg_mismatch || !strcmp(r->file_kind, "invalid") || (r->fw_checked && !r->fw_ok))
                compat = "bad";
            else if (r->already_installed || !strcmp(ver_cmp, "same") || !strcmp(ver_cmp, "older") || !r->title_id[0])
                compat = "warn";
            else if (tid_match)
                compat = "ok";
        }
        jb_printf(b, "%s{\"index\":%d,\"role\":", i ? "," : "", i);
        jb_str(b, roles[i][0] ? roles[i] : "base");
        jb_printf(b, ",\"probed\":%s,\"pkg_valid\":%s,\"from_filename\":%s,\"already_installed\":%s,\"fw_checked\":%s,\"fw_ok\":%s,\"title_mismatch\":%s,\"title_match\":%s,\"region_mismatch\":%s,\"region_match\":%s,\"size\":%lld,\"file_kind\":",
                  r->probed ? "true" : "false", r->pkg_valid ? "true" : "false",
                  r->from_filename ? "true" : "false",
                  r->already_installed ? "true" : "false",
                  r->fw_checked ? "true" : "false", r->fw_ok ? "true" : "false",
                  tid_mismatch ? "true" : "false", tid_match ? "true" : "false",
                  reg_mismatch ? "true" : "false", reg_match ? "true" : "false", r->size);
        jb_str(b, r->file_kind);
        jb_printf(b, ",\"pkg_type\":"); jb_str(b, r->pkg_type);
        jb_printf(b, ",\"version_cmp\":"); jb_str(b, ver_cmp);
        jb_printf(b, ",\"compat\":"); jb_str(b, compat);
        jb_printf(b, ",\"content_id\":"); jb_str(b, r->content_id);
        jb_printf(b, ",\"title_id\":"); jb_str(b, r->title_id);
        jb_printf(b, ",\"region\":"); jb_str(b, r->region);
        jb_printf(b, ",\"version\":"); jb_str(b, r->version);
        jb_printf(b, ",\"name\":"); jb_str(b, r->name);
        jb_printf(b, ",\"min_fw\":"); jb_str(b, r->min_fw);
        jb_printf(b, ",\"console_fw\":"); jb_str(b, r->console_fw);
        jb_printf(b, ",\"filename\":"); jb_str(b, r->filename);
        jb_printf(b, ",\"note\":"); jb_str(b, r->note);
        jb_printf(b, "}");
    }
    jb_printf(b, "]}");
    free(res);
    free(roles);
}
