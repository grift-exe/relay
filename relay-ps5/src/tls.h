#ifndef TLS_H
#define TLS_H

#include <stddef.h>
#include <sys/types.h>

/* Encryption for Relay's own connections. Sony signs its update servers (see names.h) with a root of its own, and for those
 * it is the only one trusted. Any other site needs a root of Mozilla's list. There is no way to skip the check. */
typedef struct tls tls_t;

/* Mozilla's roots, as PEM. */
const char *tls_roots(void);

/* On a connected socket. host is the name the certificate has to be for, sony says whose root it needs. NULL with err set;
 * untrusted is then 1 when it was the certificate. */
tls_t *tls_open(int fd, const char *host, int sony, int *untrusted, char *err, size_t errn);
/* Like recv and send. */
ssize_t tls_read(tls_t *t, void *buf, size_t n);
ssize_t tls_write(tls_t *t, const void *buf, size_t n);
/* Leaves the socket open. */
void tls_close(tls_t *t);

#ifdef RELAY_TLS
/* For the test: trust this root instead, everywhere. */
void tls_trust(const char *pem);
#endif

#endif /* TLS_H */
