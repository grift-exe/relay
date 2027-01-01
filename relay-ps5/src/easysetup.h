#ifndef EASYSETUP_H
#define EASYSETUP_H

#include "json.h"

#include <stddef.h>

/* Loads state_dir/easysetup.json and starts the sequential orchestrator thread. Returns 1 on success. */
int easysetup_init(const char *state_dir);

/* Stops the orchestrator thread and persists current progress to disk. */
void easysetup_stop(void);

/* Starts a new Easy Setup sequential queue from JSON body:
 * {"dir":"/data/PKGs","provider":"auto|torbox|realdebrid|direct","items":[{"role":"base|update|dlc","url":"...","password":"...","name":"...","title_id":"...","version":"...","region":"...","size":123}]}
 * Returns 1 on success, or 0 with err set. */
int easysetup_start(const char *body, char *err, size_t errn);

/* Retries the currently paused/failed item. Returns 1 on success, or 0 with err set. */
int easysetup_retry(char *err, size_t errn);

/* Resumes a paused/interrupted queue right from where it stopped without losing completed items. */
int easysetup_resume(char *err, size_t errn);

/* Replaces URL (and optional password) on the paused/failed item (or given index) and resumes. */
int easysetup_replace(int index, const char *url, const char *password, char *err, size_t errn);

/* Skips the currently paused/failed item and moves on to the next one. */
int easysetup_skip(char *err, size_t errn);

/* Switches the active/paused item and remaining queue items to another provider ("torbox", "realdebrid", "alldebrid", "direct"). */
int easysetup_switch_provider(const char *provider, char *err, size_t errn);

/* Cancels/clears the Easy Setup queue UI state. Installed games stay installed. */
int easysetup_clear(char *err, size_t errn);

/* If Easy Setup currently owns dl_id (or the active stream when is_stream=1), cancels/clears the queue too. Returns 1 if owned. */
int easysetup_cancel_if_owned(int dl_id, int is_stream);

/* 1 while Easy Setup is actively running a step. */
int easysetup_is_active(void);

/* "easysetup":null|{...} for /api/state (never includes passwords). */
void easysetup_json(jb_t *b);

#endif /* EASYSETUP_H */
