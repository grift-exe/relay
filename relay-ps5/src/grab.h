#ifndef GRAB_H
#define GRAB_H

#include "json.h"
#include "torbox.h"

#include <stddef.h>

/* Gets one game through TorBox from a list of places that have it. When a link fails or stalls, it moves on to the next
 * place by itself (the desktop app's grab.js). Nothing is saved to the PS5 until every part of a place is ready. */

/* Loads state_dir/grabs.json and goes on with what was under way. Returns 0 on failure. */
int grab_init(const char *state_dir);
void grab_stop(void);

/* body: {"name":...,"dir":...,"routes":[{"host":...,"format":...,"password":...,"links":[...]}]}, the best place first.
 * A game already under way keeps going. Returns its id, or 0 with err set. */
int grab_start(const char *body, char *err, size_t errn);

/* Starts a failed one again from its first place. Returns 0 when there is none. */
int grab_retry(int id);

/* Takes one off the list, and its links with it. Returns 0 when there is none. */
int grab_remove(int id);

/* 1 while one is under way. */
int grab_is_active(void);

/* "grabs":[...], for /api/state. Never the links. */
void grab_json(jb_t *b);

/* What a ready place turned out to hold: NULL when it is fine, or why the next one should be tried. */
const char *grab_wrong_files(const char *format, const tb_look_t *parts, int n);

#endif /* GRAB_H */
