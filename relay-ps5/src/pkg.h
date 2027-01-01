#ifndef PKG_H
#define PKG_H

#include "json.h"

#include <stddef.h>

typedef struct {
    char content_id[49];
    char title_id[16];
    char name[128];      /* the game's own name, "" when the package does not say */
    char version[16];
    char kind[8];        /* "game", "update" or "dlc" */
    long long size;
    int icon;            /* 1 when the package holds its icon0.png */
} pkg_info_t;

/* Reads what a package says about itself. Returns 0 with err set when it is not a package. */
int pkg_read(const char *path, pkg_info_t *info, char *err, size_t errn);

/* The same for an unpacked game or app: the folder that holds sce_sys. Returns 0 when it is none. */
int pkg_read_dir(const char *dir, pkg_info_t *info);

/* Loads state_dir/pkg.json and starts the thread that hands packages to the PS5. Returns 1 on success. */
int pkg_init(const char *state_dir);

/* Stops that thread. */
void pkg_stop(void);

/* The picture of a package or of a game folder (its sce_sys/icon0.png), or else the installed game's own.
 * path must be in the allowed drives. A malloc'd PNG the caller frees, or NULL. */
unsigned char *pkg_icon(const char *path, size_t *len);

/* 1 if the given Title ID (game) is currently installed on the PS5 (with optional version). */
int pkg_is_title_installed(const char *title_id, char *ver_out, size_t vn);

/* 1 if the given DLC/content (by title_id + content_id) is already installed on the PS5. */
int pkg_is_content_installed(const char *title_id, const char *content_id);

/* Records an original link/archive -> installed PKG/DLC mapping so future pre-checks detect duplicates. */
void pkg_record_installed_link(const char *orig_url, const char *filename, long long size,
                               const char *title_id, const char *kind, const char *version,
                               const char cids[][49], int ncids);

/* Checks if orig_url (or filename+size) was previously installed AND is still live on the PS5 right now. */
int pkg_check_installed_link(const char *orig_url, const char *filename, long long size,
                             char *title_id_out, size_t tn, char *kind_out, size_t kn);

/* The picture of an installed game by Title ID (e.g. PPSA01234). A malloc'd PNG the caller frees, or NULL. */
unsigned char *pkg_title_icon(const char *title_id, size_t *len);

/* {"games":[{title_id,name,version,region,platform,icon}]}: installed PS5/PS4 games on the console. */
void pkg_installed_json(jb_t *b);

/* {"games":[{path,name,title_id,version,icon}]}: the folders in dir that hold a game or an app (sce_sys/param.*). */
void pkg_games_json(const char *dir, jb_t *b);

/* Writes what the package at path is, whether its game is on the PS5 already, and the free space for it, for the
 * page to confirm. Returns 0 with err set. */
int pkg_check(const char *path, jb_t *b, char *err, size_t errn);

/* Queues a package for the PS5's own installer. delete_after=1 removes the file after completion. Returns 0 with err set. */
int pkg_install(const char *path, int delete_after, char *err, size_t errn);

/* Like pkg_install; when skip_installed=1 and path is an already-installed DLC, deletes it (if delete_after)
 * and sets *skipped_out=1 without reinstalling. */
int pkg_install_ex(const char *path, int delete_after, int skip_installed, int *skipped_out, char *err, size_t errn);

/* Submits an HTTP package URI (or pkg.json manifest) straight to sceAppInstUtilInstallByPackage.
 * Checks 1x free space before submitting. Returns 1 with content_id set, or 0 with err set. */
int pkg_install_url(const char *uri, const char *name, long long size, char *content_id, size_t cidn, char *err, size_t errn);

/* Polls an active URL installation by content_id. Returns 0 on success, non-zero on error. */
int pkg_poll_url(const char *content_id, char *status, size_t stn, long long *got, long long *total, unsigned *err_code);

/* Uninstalls a title through the PS5. Returns 1 when it agreed. */
int pkg_uninstall(const char *title_id);

/* Removes a cancelled/partial installation by Title ID (e.g. PPSA08338) so the PS5 frees its space. */
int pkg_uninstall_partial(const char *title_id);

/* Called after a package file is deleted on completion (same callback as fs_set_changed). */
void pkg_set_changed(void (*fn)(const char *from, const char *to));

/* Tells who knows the packages that are not whole yet: the search leaves them out. */
void pkg_set_skip(int (*skip)(const char *path));

/* Looks for packages on the drives, in the background. */
void pkg_scan(void);

/* Drops finished records older than max_days (0 disables auto-clean). Returns how many were removed. */
int pkg_prune(int max_days);

/* Drops a record that is not being installed; the file stays. Returns 1 if it did. */
int pkg_remove(int id);

/* {"installs":[...],"found":[...],"scanning":...}, newest installs first. */
void pkg_json(jb_t *b);

/* 1 while a package waits or is being installed. */
int pkg_is_active(void);

/* Reads the most recent install record matching path ("waiting", "installing", "done", "failed", "unknown"). Returns 1 if found. */
int pkg_install_status(const char *path, char *state_out, size_t sn, char *err_out, size_t en);

/* 1 when the PS5 is reading, or will read, a package at or inside path. */
int pkg_busy_path(const char *path);

/* A file or folder was moved to `to`, or deleted when to is NULL. */
void pkg_path_changed(const char *from, const char *to);

#endif /* PKG_H */
