#ifndef HOMEBREW_H
#define HOMEBREW_H

#include "json.h"

#include <stddef.h>

/* Homebrew from the open PS5 catalog at prosperostore.net. The list is signed by the people who keep it: nothing is
 * shown or installed that their signature does not cover. The apps themselves come from their authors on GitHub. */

int homebrew_init(const char *state_dir);

/* Fetches the list in the background when it is older than a few hours, or now when force. */
void homebrew_refresh(int force);

/* {"ok":true,"busy":...,"updated":unix,"error":"...","job":null or {"id","state":"starting|added|failed","error"}} */
void homebrew_status(jb_t *b);

/* The list as its site publishes it, to be freed, or NULL when there is none yet. */
char *homebrew_index(size_t *len);

/* Looks the app up, and queues its download: what happens after it arrives is after.h's. dir is where new apps go.
 * Works in the background; homebrew_status says how it went. Returns 0 with err set when it did not begin. */
int homebrew_install(const char *id, const char *dir, char *err, size_t errn);

int homebrew_busy(void);
void homebrew_stop(void);

#endif /* HOMEBREW_H */
