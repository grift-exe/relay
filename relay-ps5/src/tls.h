#ifndef TLS_H
#define TLS_H

#include <stddef.h>
#include <sys/types.h>

/* Encryption for Relay's own connections to Sony's update servers (see names.h). Sony signs those with a root of its own,
 * which is the only one trusted here: no other certificate gets through, and there is no way to skip the check. */
typedef struct tls tls_t;

/* On a connected socket. host is the name the certificate has to be for. NULL with err set. */
tls_t *tls_open(int fd, const char *host, char *err, size_t errn);
/* Like recv and send. */
ssize_t tls_read(tls_t *t, void *buf, size_t n);
ssize_t tls_write(tls_t *t, const void *buf, size_t n);
/* Leaves the socket open. */
void tls_close(tls_t *t);

#ifdef RELAY_TLS
/* For the test: trust this root instead. */
void tls_trust(const char *pem);
#endif

#endif /* TLS_H */
