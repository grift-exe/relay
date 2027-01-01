#ifndef NAMES_H
#define NAMES_H

#include <stddef.h>
#include <stdint.h>

/* Where Sony keeps the updates of PS5 games. People who play with a changed console usually block every Sony name on
 * their network, so Relay looks up these two servers itself, and no others. System updates come from other servers. */

/* 1 when url goes to one of the two. */
int names_ours(const char *url);

/* The addresses (network order) of one of the two, asked from public name servers and kept for ten minutes.
 * Returns how many, 0 with err set. */
int names_find(const char *host, uint32_t *ip, int max, char *err, size_t errn);

/* The kept addresses did not answer: ask again next time. */
void names_forget(const char *host);

/* For the tests: every answer is 127.0.0.1, and connections go to these ports. 0 ends it. */
void names_pretend(int http, int https);
int names_port(int port);

/* The addresses in a name server's answer to the question q, or 0. Addresses at home and the ones a block answers with
 * are left out. */
int names_answer(const unsigned char *r, size_t n, const unsigned char *q, size_t qn, uint32_t *ip, int max);

#endif /* NAMES_H */
