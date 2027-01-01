#ifndef STREAM_H
#define STREAM_H

#include "http.h"
#include "json.h"

#include <stddef.h>

/* Starts the loopback HTTP streaming proxy on 127.0.0.1:port and restores any paused stream from state_dir. Returns 1 on success. */
int stream_init(int port, const char *state_dir);

/* Stops any active stream, frees its RAM ring buffer, and closes the loopback listener. */
void stream_stop(void);

/* 1 when name ends with .pkg or .fpkg (case-insensitive); 0 for archives and other files. */
int stream_is_pkg_name(const char *name);

/* Starts streaming a direct or TorBox .pkg/.fpkg URL straight into sceAppInstUtilInstallByPackage.
 * Uses 1x console storage (64 MiB RAM prefetch ring, 0 bytes pre-saved to SSD). Returns 0 with err set. */
int stream_start(const char *url, const char *fallback_dir, const char *name, long long known_size, int conns,
                 char *err, size_t errn);
/* The same, with what a browser sent for the link. The cookie and login go only to the link's own site. */
int stream_start_opts(const char *url, const char *fallback_dir, const char *name, long long known_size, int conns,
                      const http_opts_t *opts, char *err, size_t errn);

/* Cancels the active streaming install. Returns 0 when none is active. */
int stream_cancel(char *err, size_t errn);

/* Pauses the active streaming install, releasing RAM and saving state for later resume. Returns 0 with err set. */
int stream_pause(char *err, size_t errn);

/* Resumes a paused streaming install using the same loopback stream ID and a fresh upstream link. Returns 0 with err set. */
int stream_resume(char *err, size_t errn);

/* Dismisses a finished, cancelled or failed stream card from /api/state. Returns 0 while active. */
int stream_clear(char *err, size_t errn);

/* Retries the last failed streaming install (refreshing TorBox link when applicable). Returns 0 with err set. */
int stream_retry(char *err, size_t errn);

/* Moves the current/failed stream URL to a regular disk download via dl_add(). Returns 0 with err set. */
int stream_fallback_disk(char *err, size_t errn);

/* 1 while a streaming install is probing or actively running. */
int stream_is_active(void);

/* Reads the current stream state ("none", "probing", "streaming", "paused", "done", "failed", "cancelled") and error. */
int stream_get_status(char *state_out, size_t sn, char *err_out, size_t en);

/* "stream":null|{...} for /api/state. */
void stream_json(jb_t *b);

/* Attaches torrent metadata (is_torrent, seeds, peers) to the current stream when started from a torrent/magnet. */
void stream_set_torrent_meta(int is_torrent, int seeds, int peers);

/* Remembers the most recent raw hoster link and optional password submitted for streaming so live provider switch works standalone. */
void stream_remember_last_link(const char *raw_link, const char *password);

/* Adjusts connection count live on an active or paused stream (0 = Auto, 1..32 = manual). Returns 1 on success. */
int stream_set_conns(int conns);

/* Hot-swaps the upstream Debrid/direct provider on an active or paused stream without interrupting the PS5 installer. */
int stream_switch_provider(const char *target_provider, const char *raw_link, const char *password, char *err, size_t errn);

#endif /* STREAM_H */
