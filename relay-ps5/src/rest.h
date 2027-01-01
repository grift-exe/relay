#ifndef REST_H
#define REST_H

#include "json.h"
#include <stddef.h>

/* Rest mode once everything is done: asked for while something downloads, for that one time. It is never saved,
 * and never happens while a game is open. The user gets two minutes' notice, and can stop it until the end. */

/* busy: whether anything is under way. */
void rest_init(int (*busy)(void));

/* on: 1 asks for it, 0 takes it back. Returns 1, or 0 with err set when there is nothing to wait for. */
int rest_ask(int on, char *err, size_t n);

/* Called often, with the time in ms. */
void rest_tick(long long now);

/* "rest":{"state":"off"|"on"|"soon","left":<seconds until it, when soon>} */
void rest_json(jb_t *b);

#endif
