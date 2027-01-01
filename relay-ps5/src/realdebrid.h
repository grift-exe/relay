#ifndef REALDEBRID_H
#define REALDEBRID_H

#include "json.h"

#include <stddef.h>

#define RD_MAX_FILES 100

/* A file inside a Real-Debrid torrent. */
typedef struct {
    int id;
    long long size;
    char name[256];
} rd_file_t;

/* Loads state_dir/realdebrid.json and starts the background worker. Returns 0 on failure. */
int rd_init(const char *state_dir);

/* Stops the worker and saves pending jobs. */
void rd_stop(void);

/* Sends a magnet link or an http(s) hoster link (with optional password, never saved) to Real-Debrid.
 * Returns the job id, or 0 with err set. */
int rd_add(const char *link, const char *dir, int conns, const char *password, char *err, size_t errn);

/* Like rd_add, with explicit stream_mode (-1 = default setting, 0 = traditional disk, 1 = direct stream). */
int rd_add_mode(const char *link, const char *dir, int conns, const char *password, int stream_mode, char *err, size_t errn);

/* Like rd_add_mode, marking the job (and its handed-off disk download) as owned by Easy Setup. */
int rd_add_managed(const char *link, const char *dir, int conns, const char *password, int stream_mode, char *err, size_t errn);

/* Marks an existing Real-Debrid job as owned by Easy Setup (managed=1). */
void rd_set_managed(int id, int managed);

/* Like rd_add, but disables automatic cross-debrid fallback to TorBox. */
int rd_add_switched(const char *link, const char *dir, int conns, const char *password, char *err, size_t errn);

/* Moves a failed Real-Debrid web link to TorBox. Returns 0 with err set. */
int rd_switch_torbox(int id, char *err, size_t errn);

/* Appends live Real-Debrid hoster status JSON object {"live":bool,"up":[...],"down":[...]} (30 min cache). */
void rd_hosters_json(jb_t *b, int force_refresh);

/* Uploads a raw .torrent file to Real-Debrid (PUT /torrents/addTorrent). Returns the job id, or 0 with err set. */
int rd_add_torrent_file(const char *name, const unsigned char *data, size_t len, const char *dir, int conns,
                        int stream_mode, char *err, size_t errn);

/* Validates token via GET /rest/1.0/user and updates license/days/username in settings. Returns 0 with err set. */
int rd_check_key(const char *token, char *err, size_t errn);

/* Starts a Real-Debrid OAuth2 device code flow (real-debrid.com/device). Returns 0 with err set. */
int rd_auth_start(char *err, size_t errn);

/* Cancels any active Real-Debrid device code authorization session. */
void rd_auth_cancel(void);

/* "rd_auth":null|{...} for /api/state (never includes secrets). */
void rd_auth_json(jb_t *b);

/* Selects files ids[0..n) for a torrent waiting for file selection. Returns 0 with err set. */
int rd_pick(int id, const int *ids, int n, char *err, size_t errn);

/* Retries a failed Real-Debrid web link that asked for a password. Returns 0 with err set. */
int rd_retry_password(int id, const char *password, char *err, size_t errn);

/* Moves a failed Real-Debrid web link to a direct download without Real-Debrid. Returns 0 with err set. */
int rd_fallback_direct(int id, char *err, size_t errn);

/* Removes a job from the local list (stays in the Real-Debrid account). Returns 0 when not found. */
int rd_remove(int id);

/* 1 while a job is adding or waiting for Real-Debrid. */
int rd_is_active(void);

/* "realdebrid":[...] for /api/state. */
void rd_json(jb_t *b);

/* Writes {"ok":true,"items":[...]} with the user's Real-Debrid torrents and downloads. Returns 0 with err set. */
int rd_library_json(jb_t *b, char *err, size_t errn);

/* Queues a Real-Debrid library item (kind "torrent" or "download") into streaming or disk downloads.
 * Returns how many files were added, or 0 with err set. */
int rd_library_download(const char *kind, const char *item_id, const char *dir, int conns, int stream_mode, char *err, size_t errn);

/* Deletes a torrent or download (kind "torrent" or "download") from the user's Real-Debrid account.
 * For "download", also deletes older duplicate entries sharing the exact same original link. Returns 0 with err set. */
int rd_library_delete(const char *kind, const char *item_id, char *err, size_t errn);

/* For a sentinel URL produced by this module: asks Real-Debrid to unrestrict it now.
 * Returns 1 with out set, -1 with err set on failure, 0 for any other URL. */
int rd_file_link(const char *url, char *out, size_t n, char *err, size_t errn);

/* Synchronously unrestricts a hoster link through Real-Debrid into a direct CDN URL.
 * Returns 1 with out_url/out_size set, or 0 with err set. */
int rd_resolve_direct(const char *link, const char *password, char *out_url, size_t un, long long *out_size,
                      char *err, size_t errn);

/* Reads the status or handoff result (dl_id or used_stream) for Real-Debrid job id. Returns 1 if found. */
int rd_get_status(int id, char *state_out, size_t sn, int *dl_id_out, int *stream_out, char *err_out, size_t en);

/* Copies the most recent Real-Debrid unrestrict route (origin host, CDN host, allowed chunks, cloud flag).
 * Returns 1 when a route was recorded. */
int rd_last_route(char *orig_host, size_t on, char *dl_host, size_t dn, int *chunks, int *is_cloud);

/* "rd_info":{"cdn":"...","port":"..."} for /api/state (never includes secrets). */
void rd_info_json(jb_t *b);

#endif /* REALDEBRID_H */
