#ifndef PARTS_H
#define PARTS_H

#include "http.h"
#include "json.h"

/* A game package as Sony hands it out: in parts, with a list (a .json) that says where each one is and what its checksum
 * is. The PS5 installs from such a list, and then keeps the game as one from the store. */
typedef struct parts {
    int n;
    long long total;
    http_part_t *part;
    char (*hash)[65];           /* SHA-256 of each part, "" when the list has none */
    char digest[65];
    char crc_url[768], crc_hash[65];
    int held;
    char *text;                 /* what the addresses point into */
} parts_t;

/* 1 when url is such a list on one of Sony's two update servers. */
int parts_is_list(const char *url);

/* A small text file from those servers, NUL-terminated, to be freed. NULL with err set. */
char *parts_text(const char *url, size_t max, size_t *len, char *err, size_t errn);

/* Reads a list. NULL when it is not one, has gaps, or points anywhere but to those servers. Drop it when done. */
parts_t *parts_read(const char *json);
parts_t *parts_fetch(const char *url, char *err, size_t errn);
parts_t *parts_hold(parts_t *p);
void parts_drop(parts_t *p);

/* The same list for the PS5's installer, with every address at this payload's own server: p0.pkg, p1.pkg, ..., chunk.crc
 * under http://127.0.0.1:port/stream/id/ */
void parts_local(const parts_t *p, int port, int id, jb_t *b);

#endif /* PARTS_H */
