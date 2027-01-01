#ifndef PRECHECK_H
#define PRECHECK_H

#include "json.h"

typedef struct {
    int probed;              /* 1 when remote header/magic probe succeeded */
    int pkg_valid;           /* 1 when valid PS4/PS5 PKG header (CNT/FIH/LIH) verified */
    int fw_ok;               /* 1 when min_fw <= console_fw or min_fw unknown, 0 when too high */
    int fw_checked;          /* 1 when both min_fw and console_fw were compared */
    int from_filename;       /* 1 when title_id/region/version came from filename hints (e.g. archive) */
    int already_installed;   /* 1 when DLC entitlement is already installed on the PS5 */
    long long size;          /* total bytes from Content-Range / Content-Length, -1 if unknown */
    char file_kind[16];      /* "pkg", "archive", "invalid", "unknown" */
    char pkg_type[16];       /* "base", "update", "dlc", "" */
    char content_id[49];
    char title_id[16];
    char region[16];         /* "USA", "EUR", "JPN", "ASIA", "" */
    char version[24];
    char name[128];
    char min_fw[16];         /* e.g. "9.00", "14.20", "" */
    char console_fw[16];     /* from platform_firmware() */
    char filename[256];
    char note[192];          /* human-readable reason when probed==0 or invalid */
} precheck_info_t;

/* Probes a single URL using only HTTP Range reads (no full download). Never blocks on error. */
void precheck_url(const char *url, const char *password, precheck_info_t *out);

/* Parses {"items":[{"url":"...","role":"base|update|dlc","password":"..."}]} and writes
 * {"ok":true,"console_fw":"...","items":[...]} with cross-validation hints. */
void precheck_batch_json(const char *body, jb_t *b);

#endif /* PRECHECK_H */
