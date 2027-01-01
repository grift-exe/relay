#include "tls.h"

#include <stdio.h>

#if defined(__PROSPERO__) || defined(RELAY_TLS)

#include "certs_pem.h"  /* generated from assets/certs/mozilla-roots.pem by tools/embed_web.py */
#include "log.h"
#include "sony_pem.h"   /* generated from assets/certs/sony-root.pem by tools/embed_web.py */

#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <pthread.h>
#include <stdlib.h>

struct tls {
    SSL *ssl;
};

/* [1] for Sony, [0] for everyone else */
static SSL_CTX *g_ctx[2];
static const char *g_pem[2] = { CERTS_PEM, SONY_PEM };
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

const char *tls_roots(void) { return CERTS_PEM; }

static SSL_CTX *context(int sony)
{
    pthread_mutex_lock(&g_lock);
    if (!g_ctx[sony]) {
        SSL_CTX *c = SSL_CTX_new(TLS_client_method());
        BIO *b = BIO_new_mem_buf(g_pem[sony], -1);
        X509 *root;
        int n = 0;
        while (c && b && (root = PEM_read_bio_X509(b, NULL, NULL, NULL)) != NULL) {
            n += X509_STORE_add_cert(SSL_CTX_get_cert_store(c), root) == 1;
            X509_free(root);
        }
        ERR_clear_error();      /* the end of the list is one */
        if (n) {
            SSL_CTX_set_verify(c, SSL_VERIFY_PEER, NULL);
            SSL_CTX_set_min_proto_version(c, TLS1_2_VERSION);
            if (sony) SSL_CTX_set_security_level(c, 0);     /* its certificates are signed the old way (SHA-1) */
            g_ctx[sony] = c;
        } else {
            SSL_CTX_free(c);
            log_line("tls: the %s could not be loaded", sony ? "root certificate of Sony" : "root certificates");
        }
        BIO_free(b);
    }
    SSL_CTX *c = g_ctx[sony];
    pthread_mutex_unlock(&g_lock);
    return c;
}

tls_t *tls_open(int fd, const char *host, int sony, int *untrusted, char *err, size_t errn)
{
    SSL_CTX *c = context(!!sony);
    *untrusted = 0;
    tls_t *t = c ? calloc(1, sizeof(*t)) : NULL;
    if (t) t->ssl = SSL_new(c);
    if (!t || !t->ssl || X509_VERIFY_PARAM_set1_host(SSL_get0_param(t->ssl), host, 0) != 1 || SSL_set_tlsext_host_name(t->ssl, host) != 1 || SSL_set_fd(t->ssl, fd) != 1) {
        snprintf(err, errn, "%s: the secure connection could not be set up", host);
    } else {
        ERR_clear_error();
        if (SSL_connect(t->ssl) == 1) return t;
        long why = SSL_get_verify_result(t->ssl);
        *untrusted = why != X509_V_OK;
        if (*untrusted) snprintf(err, errn, "%s: certificate not trusted (%s)", host, X509_verify_cert_error_string(why));
        else snprintf(err, errn, "%s: secure connection failed", host);
    }
    tls_close(t);
    return NULL;
}

ssize_t tls_read(tls_t *t, void *buf, size_t n)
{
    size_t got = 0;
    ERR_clear_error();
    if (SSL_read_ex(t->ssl, buf, n, &got) == 1) return (ssize_t)got;
    return SSL_get_error(t->ssl, 0) == SSL_ERROR_ZERO_RETURN ? 0 : -1;
}

ssize_t tls_write(tls_t *t, const void *buf, size_t n)
{
    size_t put = 0;
    ERR_clear_error();
    return SSL_write_ex(t->ssl, buf, n, &put) == 1 ? (ssize_t)put : -1;
}

void tls_close(tls_t *t)
{
    if (!t) return;
    SSL_free(t->ssl);
    free(t);
}

#ifdef RELAY_TLS
void tls_trust(const char *pem)
{
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < 2; i++) {
        SSL_CTX_free(g_ctx[i]);
        g_ctx[i] = NULL;
        g_pem[i] = pem ? pem : i ? SONY_PEM : CERTS_PEM;
    }
    pthread_mutex_unlock(&g_lock);
}
#endif

#else   /* the other tests on a PC */

const char *tls_roots(void) { return ""; }
tls_t *tls_open(int fd, const char *host, int sony, int *untrusted, char *err, size_t errn)
{
    (void)fd; (void)sony;
    *untrusted = 0;
    snprintf(err, errn, "%s: this build speaks plain HTTP only", host);
    return NULL;
}
ssize_t tls_read(tls_t *t, void *buf, size_t n) { (void)t; (void)buf; (void)n; return -1; }
ssize_t tls_write(tls_t *t, const void *buf, size_t n) { (void)t; (void)buf; (void)n; return -1; }
void tls_close(tls_t *t) { (void)t; }

#endif
