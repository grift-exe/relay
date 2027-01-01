#ifndef MD5_H
#define MD5_H

#include <stddef.h>

/* The MD5 of data as 32 lowercase hex digits. TorBox names a web download by its link's. */
void md5_hex(const void *data, size_t len, char out[33]);

#endif /* MD5_H */
