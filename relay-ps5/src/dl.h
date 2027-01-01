#ifndef DL_H
#define DL_H

#include "http.h"
#include "json.h"

#include <stddef.h>

#define DL_MAX_CONNS  64
#define DL_CONNS_AUTO 0

/* Loads the queue from state_dir/queue.json and starts the scheduler. Returns 1 on success. */
int dl_init(const char *state_dir);

/* Stops the downloads and the scheduler, saving where each one is so the next start resumes it. */
void dl_stop(void);

/* Queues a download into folder dir (name may be "" to take the server's), with what the
 * browser sends with it (opts, NULL for nothing). conns == DL_CONNS_AUTO picks it automatically.
 * Returns its id, or 0 with err set. */
int dl_add(const char *url, const char *dir, const char *name, int conns, int insecure, const http_opts_t *opts, char *err,
           size_t errn);

/* Like dl_add, also enforcing an expected byte size (e.g. from TorBox) before starting or resuming. */
int dl_add_sized(const char *url, const char *dir, const char *name, long long expected_size, int conns, int insecure,
                 const http_opts_t *opts, char *err, size_t errn);

/* Pauses a running or queued download. Returns 1 on success. */
int dl_pause(int id);

/* Queues a paused download again. Returns 1 on success. */
int dl_resume(int id);

/* Queues a failed (or paused) download again; insecure 0/1 changes its certificate check, -1 keeps it. */
int dl_retry(int id, int insecure);

/* Like dl_retry, but clears stored ETag/Last-Modified so a rotated CDN link for the same-sized file resumes. */
int dl_retry_force(int id, int insecure);

/* A new link for a paused or failed download, which is then queued. Without opts it keeps the ones it has only
 * if the link is on the same host. open is whether to open it if it is a page. Returns 1, or 0 with err set. */
int dl_set_url(int id, const char *url, const http_opts_t *opts, int open, char *err, size_t errn);

/* Records the original hoster link and provider ("direct", "torbox", "realdebrid") for cross-provider resume. */
void dl_set_origin(int id, const char *orig_url, const char *provider);

/* Marks whether this download is orchestrated by Easy Setup (suppresses duplicate browser auto-prompts). */
void dl_set_managed(int id, int managed);

/* Switches a paused/failed download to another provider ("torbox", "realdebrid", "direct") or replacement URL,
 * verifying exact file size so the partial file resumes from the same byte. Returns 1, or 0 with err set. */
int dl_switch_provider(int id, const char *target_provider, const char *replacement_url, const char *password,
                       char *err, size_t errn);

/* Adjusts connection count live on a running/queued/paused download (0 = Auto, 1..DL_MAX_CONNS = manual). */
int dl_set_conns(int id, int conns);

/* Reads a download's state, final path (dir/name), and error message. Returns 1 if found. */
int dl_get_status(int id, char *state_out, size_t sn, char *path_out, size_t pn, char *err_out, size_t en);

/* Called when a link the user just gave is a page: the download then is in the failed state, and the failure is
 * only announced when open returns 0. */
void dl_set_page_opener(int (*open)(int id));

/* Called with the path of a download that finished, unless Easy Setup looks after it. */
void dl_set_finished(void (*finished)(const char *path));

/* The link of a paused or failed download, and whether it takes any certificate. Returns 1 if there is one. */
int dl_get_url(int id, char *url, size_t n, int *insecure);

/* Cancels a download and deletes its temporary files; a finished one only leaves the list. */
int dl_remove(int id);

/* Drops a finished download slot from memory if it matches id. */
void dl_forget_done(int id);

/* "downloads":[...] for /api/state. */
void dl_state_json(jb_t *b);

/* 1 while a download runs or waits in the queue. */
int dl_is_active(void);

/* How fast all downloads go together, in bytes per second. */
long long dl_speed(void);

/* Bytes per second of the speed limit that are left for torrents. */
void dl_set_reserved(long long bytes);

/* 1 when a queued or running download writes inside path (or at it). */
int dl_busy_path(const char *path);

/* 1 when a download other than except has a file with this name and size. */
int dl_has_file(const char *name, long long size, int except);

#endif /* DL_H */
