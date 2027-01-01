#ifndef ALLDEBRID_H
#define ALLDEBRID_H

#include "json.h"

#include <stddef.h>

#define AD_MAX_FILES 100

/* A file inside an AllDebrid magnet/torrent. */
typedef struct {
    int id;
    long long size;
    char name[256];
    char link[1024];
} ad_file_t;

/* Loads state_dir/alldebrid.json and starts the background worker. Returns 0 on failure. */
int ad_init(const char *state_dir);

/* Stops the worker and saves pending jobs. */
void ad_stop(void);

/* Sends a magnet link or an http(s) hoster link (with optional password, never saved) to AllDebrid.
 * Returns the job id, or 0 with err set. */
int ad_add(const char *link, const char *dir, int conns, const char *password, char *err, size_t errn);

/* Like ad_add, with explicit stream_mode (-1 = default setting, 0 = traditional disk, 1 = direct stream). */
int ad_add_mode(const char *link, const char *dir, int conns, const char *password, int stream_mode, char *err, size_t errn);

/* Like ad_add_mode, marking the job (and its handed-off disk download) as owned by Easy Setup. */
int ad_add_managed(const char *link, const char *dir, int conns, const char *password, int stream_mode, char *err, size_t errn);

/* Marks an existing AllDebrid job as owned by Easy Setup (managed=1). */
void ad_set_managed(int id, int managed);

/* Uploads a raw .torrent file to AllDebrid (POST /v4/magnet/upload/file). Returns the job id, or 0 with err set. */
int ad_add_torrent_file(const char *name, const unsigned char *data, size_t len, const char *dir, int conns,
                        int stream_mode, char *err, size_t errn);

/* Validates key via GET /v4/user and updates license/days/username in settings. Returns 0 with err set. */
int ad_check_key(const char *key, char *err, size_t errn);

/* Starts an AllDebrid PIN authentication flow (alldebrid.com/pin). Returns 0 with err set. */
int ad_auth_start(char *err, size_t errn);

/* Cancels any active AllDebrid PIN authorization session. */
void ad_auth_cancel(void);

/* "ad_auth":null|{...} for /api/state (never includes secrets). */
void ad_auth_json(jb_t *b);

/* Appends live AllDebrid hoster status JSON object {"live":bool,"up":[...],"down":[...]} (30 min cache). */
void ad_hosters_json(jb_t *b, int force_refresh);

/* Selects files ids[0..n) for a magnet waiting for file selection. Returns 0 with err set. */
int ad_pick(int id, const int *ids, int n, char *err, size_t errn);

/* Retries a failed AllDebrid web link that asked for a password. Returns 0 with err set. */
int ad_retry_password(int id, const char *password, char *err, size_t errn);

/* Moves a failed AllDebrid web link to a direct download without AllDebrid. Returns 0 with err set. */
int ad_fallback_direct(int id, char *err, size_t errn);

/* Removes a job from the local list (stays in the AllDebrid account). Returns 0 when not found. */
int ad_remove(int id);

/* 1 while a job is adding or waiting for AllDebrid. */
int ad_is_active(void);

/* "alldebrid":[...] for /api/state. */
void ad_json(jb_t *b);

/* Writes {"ok":true,"items":[...]} with the user's AllDebrid magnets and links. Returns 0 with err set. */
int ad_library_json(jb_t *b, char *err, size_t errn);

/* Queues an AllDebrid library item (kind "torrent" or "download") into streaming or disk downloads.
 * Returns how many files were added, or 0 with err set. */
int ad_library_download(const char *kind, const char *item_id, const char *dir, int conns, int stream_mode, char *err, size_t errn);

/* Deletes a magnet or saved link (kind "torrent" or "download") from the user's AllDebrid account. Returns 0 with err set. */
int ad_library_delete(const char *kind, const char *item_id, char *err, size_t errn);

/* For a sentinel URL produced by this module: asks AllDebrid to unlock it now.
 * Returns 1 with out set, -1 with err set on failure, 0 for any other URL. */
int ad_file_link(const char *url, char *out, size_t n, char *err, size_t errn);

/* Synchronously unlocks a hoster link through AllDebrid into a direct CDN URL.
 * Returns 1 with out_url/out_size set, or 0 with err set. */
int ad_resolve_direct(const char *link, const char *password, char *out_url, size_t un, long long *out_size,
                      char *err, size_t errn);

/* Reads the status or handoff result (dl_id or used_stream) for AllDebrid job id. Returns 1 if found. */
int ad_get_status(int id, char *state_out, size_t sn, int *dl_id_out, int *stream_out, char *err_out, size_t en);

#endif /* ALLDEBRID_H */
