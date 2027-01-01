#ifndef UPDATES_H
#define UPDATES_H

#include "json.h"
#include <stddef.h>

/* New versions of the installed PS5 games, from the list Sony keeps for each one. Sony is only asked when the user presses
 * Check or Update: nothing here runs by itself, and it is never signed in to anything.
 * A game from the store or a disc can be updated right here. For one that was sideloaded Sony's list only says that a newer
 * version exists. */

int updates_init(const char *state_dir);
void updates_stop(void);

/* Looks at every game, on a thread. Returns 0 with err set when it does not start. */
int updates_check(char *err, size_t errn);

/* Looks at this one again and starts its update as a streaming install, on a thread. */
int updates_start(const char *title_id, char *err, size_t errn);

/* 1 while the thread works. */
int updates_busy(void);

/* 1 when the console shows this version of the game. It changes when an update is in, not before. */
int updates_has(const char *title_id, const char *version);

/* {"ok":true,"state":"idle|checking|starting","title_id","done","of","at":seconds or 0,"error","games":[
 *  {"title_id","have","next","size","kind":"store|package|folder|image","state":"ready|firmware|base|listed","needs"}]}
 * firmware: needs a newer system than this (needs says which). base: made for another edition of the game, the PS5 would
 * refuse it. listed: not from the store, so not from here. size is -1 when not known. */
void updates_json(jb_t *b);

/* For tests: a folder that stands for the console's /user, and the system version ("14.42"). */
void updates_pretend(const char *user, const char *firmware);

#endif /* UPDATES_H */
