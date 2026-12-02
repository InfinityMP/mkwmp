// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// plat_tls.h over mbedTLS 3.6 (build_builtin.py fetches it; configuration: mkwmp_mbedtls_config.h), for the PS5 build on
// the PS5, where no TLS library of the system can be loaded.
//
// As plat_tls_posix.c: mbedTLS never owns the socket; its two callbacks below move the bytes with MSG_NOSIGNAL, and a
// non-blocking socket turns into PLAT_TLS_WANT_*. The certificate is always checked: against the caller's one CA
// (plat_tls_new: the ghost transfers), or against Mozilla's roots compiled in (plat_tls_new_public: the mod's HTTPS
// client, plat_http_ps5.c). TLS 1.2 and 1.3.
#include "plat_tls.h"

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"   // its error codes only (MBEDTLS_NET_C is off: the sockets are the mod's)
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { FLUSH_WAIT_MS = 200, PEEK_CAP = 16384, ALPN_MAX = 4 };

extern const char mkwmp_cacert_pem[];       // build/builtin/gen/cacert.c (build_builtin.py)
extern const size_t mkwmp_cacert_pem_size;

// ---- the entropy mbedTLS asks for (MBEDTLS_ENTROPY_HARDWARE_ALT): the system's generator, never weaker bytes
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen);
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen) {
    (void)data;
    *olen = 0;
    if (!plat_random(output, len)) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    *olen = len;
    return 0;
}

// ---- MBEDTLS_PLATFORM_ZEROIZE_ALT: mbedTLS's own wipe of keys would call explicit_bzero on a FreeBSD libc, which the
// console's may not carry; a volatile store the compiler cannot drop does the same.
void mbedtls_platform_zeroize(void *buf, size_t len);
void mbedtls_platform_zeroize(void *buf, size_t len) {
    volatile unsigned char *p = buf;
    while (len--) *p++ = 0;
}

// ---- once per process: PSA (TLS 1.3 needs it), one random generator for every connection (behind a lock), and the
// public roots parsed when first asked for
static struct {
    int ok;
    char why[120];
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    pthread_mutex_t drbg_lock;
    pthread_once_t roots_once;
    mbedtls_x509_crt roots;
    int roots_ok;
} G = {.drbg_lock = PTHREAD_MUTEX_INITIALIZER, .roots_once = PTHREAD_ONCE_INIT};
static pthread_once_t once = PTHREAD_ONCE_INIT;

static void init(void) {
    psa_status_t ps = psa_crypto_init();
    if (ps != PSA_SUCCESS) {
        snprintf(G.why, sizeof G.why, "PSA crypto did not start (%d)", (int)ps);
        return;
    }
    mbedtls_entropy_init(&G.entropy);
    mbedtls_ctr_drbg_init(&G.drbg);
    static const unsigned char who[] = "mkwmp tls";
    int r = mbedtls_ctr_drbg_seed(&G.drbg, mbedtls_entropy_func, &G.entropy, who, sizeof who - 1);
    if (r) {
        snprintf(G.why, sizeof G.why, "the random generator did not start (-0x%04x)", (unsigned)-r);
        return;
    }
    G.ok = 1;
}

static int rng(void *ctx, unsigned char *out, size_t n) {
    (void)ctx;
    pthread_mutex_lock(&G.drbg_lock);
    int r = mbedtls_ctr_drbg_random(&G.drbg, out, n);
    pthread_mutex_unlock(&G.drbg_lock);
    return r;
}

static void load_roots(void) {
    mbedtls_x509_crt_init(&G.roots);
    // the bundle as a whole: a root mbedTLS cannot read (an algorithm it lacks) is skipped, the others kept (> 0)
    int r = mbedtls_x509_crt_parse(&G.roots, (const unsigned char *)mkwmp_cacert_pem, mkwmp_cacert_pem_size);
    G.roots_ok = r >= 0 && G.roots.raw.len > 0;
}

struct PlatTls {
    PlatSock s;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt ca;        // plat_tls_new's one CA (empty for the public roots, which are G's)
    int done, failed, closed;
    const char *alpn_list[ALPN_MAX + 1];
    char alpn_names[ALPN_MAX][32];
    unsigned char peek[PEEK_CAP];   // read with peek and not taken yet (mbedTLS has no peek of its own)
    size_t peek_len;
    char alpn[40], version[16], error[200];
};

static int fail(PlatTls *t, int code, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t->error, sizeof t->error, fmt, ap);
    va_end(ap);
    t->failed = code;
    return code;
}

static int tls_fail(PlatTls *t, int code, const char *what, int r) {
    char why[100];
    mbedtls_strerror(r, why, sizeof why);
    return fail(t, code, "%s: %s (-0x%04x)", what, why, (unsigned)-r);
}

// ---- the socket, for mbedTLS
static int on_send(void *ctx, const unsigned char *buf, size_t len) {
    PlatTls *t = ctx;
    for (;;) {
        ssize_t r = send(t->s, buf, len, MSG_NOSIGNAL);
        if (r >= 0) return (int)r;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_WRITE;
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
}

static int on_recv(void *ctx, unsigned char *buf, size_t len) {
    PlatTls *t = ctx;
    for (;;) {
        ssize_t r = recv(t->s, buf, len, 0);
        if (r >= 0) return (int)r;   // 0: the peer closed
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
}

// The protocols in wire form ("\x08http/1.1" ...) as mbedTLS wants them: a NULL-ended list of C strings kept in t.
static int set_alpn(PlatTls *t, const unsigned char *alpn, size_t alpn_len) {
    size_t at = 0;
    int n = 0;
    while (at < alpn_len) {
        size_t k = alpn[at++];
        if (!k || at + k > alpn_len || k >= sizeof t->alpn_names[0] || n == ALPN_MAX) return 0;
        memcpy(t->alpn_names[n], alpn + at, k);
        t->alpn_names[n][k] = 0;
        t->alpn_list[n] = t->alpn_names[n];
        n++, at += k;
    }
    t->alpn_list[n] = NULL;
    return !n || mbedtls_ssl_conf_alpn_protocols(&t->conf, t->alpn_list) == 0;
}

static PlatTls *make(PlatSock s, const char *host, const unsigned char *ca, size_t ca_len, const unsigned char *alpn,
                     size_t alpn_len, char *error, size_t error_cap) {
    const char *why = "bad arguments or out of memory";
    if (error && error_cap) error[0] = 0;
    pthread_once(&once, init);
    PlatTls *t = NULL;
    if (!G.ok) {
        why = G.why;
        goto bad;
    }
    if (!host || !*host || (ca && !ca_len)) goto bad;
    if (!ca) {
        pthread_once(&G.roots_once, load_roots);
        if (!G.roots_ok) {
            why = "the public CA roots compiled in could not be read";
            goto bad;
        }
    }
    t = calloc(1, sizeof *t);
    if (!t) goto bad;
    t->s = s;
    mbedtls_ssl_init(&t->ssl);
    mbedtls_ssl_config_init(&t->conf);
    mbedtls_x509_crt_init(&t->ca);
    if (mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT)) {
        why = "mbedTLS gave no configuration";
        goto bad;
    }
    if (ca && mbedtls_x509_crt_parse_der(&t->ca, ca, ca_len)) {
        why = "the trusted CA is not a certificate";
        goto bad;
    }
    mbedtls_ssl_conf_ca_chain(&t->conf, ca ? &t->ca : &G.roots, NULL);
    mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_rng(&t->conf, rng, NULL);
    mbedtls_ssl_conf_min_tls_version(&t->conf, MBEDTLS_SSL_VERSION_TLS1_2);
    if (alpn && alpn_len && !set_alpn(t, alpn, alpn_len)) goto bad;
    if (mbedtls_ssl_setup(&t->ssl, &t->conf)) {
        why = "mbedTLS gave no connection";
        goto bad;
    }
    // the name checked in the certificate (an address literal is checked against its IP entries) and sent as SNI
    if (mbedtls_ssl_set_hostname(&t->ssl, host)) goto bad;
    mbedtls_ssl_set_bio(&t->ssl, t, on_send, on_recv, NULL);
    return t;
bad:
    if (error) snprintf(error, error_cap, "%s", why);
    if (t) {
        mbedtls_ssl_free(&t->ssl);
        mbedtls_ssl_config_free(&t->conf);
        mbedtls_x509_crt_free(&t->ca);
        free(t);
    }
    return NULL;
}

PlatTls *plat_tls_new(PlatSock s, const char *host, const unsigned char *ca, size_t ca_len, const unsigned char *alpn,
                      size_t alpn_len, char *error, size_t error_cap) {
    if (!ca || !ca_len) {
        if (error && error_cap) snprintf(error, error_cap, "no trusted CA given");
        return NULL;
    }
    return make(s, host, ca, ca_len, alpn, alpn_len, error, error_cap);
}

PlatTls *plat_tls_new_public(PlatSock s, const char *host, const unsigned char *alpn, size_t alpn_len, char *error,
                             size_t error_cap) {
    return make(s, host, NULL, 0, alpn, alpn_len, error, error_cap);
}

int plat_tls_handshake(PlatTls *t) {
    if (t->failed) return t->failed;
    if (t->done) return PLAT_TLS_OK;
    int r = mbedtls_ssl_handshake(&t->ssl);
    if (r == MBEDTLS_ERR_SSL_WANT_READ) return PLAT_TLS_WANT_READ;
    if (r == MBEDTLS_ERR_SSL_WANT_WRITE) return PLAT_TLS_WANT_WRITE;
    if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) return plat_tls_handshake(t);   // TLS 1.3: carry on
    if (r) {
        uint32_t flags = mbedtls_ssl_get_verify_result(&t->ssl);
        if (r == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED && flags && flags != (uint32_t)-1) {
            char why[160];
            mbedtls_x509_crt_verify_info(why, sizeof why, "", flags);
            size_t n = strlen(why);
            while (n && (why[n - 1] == '\n' || why[n - 1] == ' ')) why[--n] = 0;
            for (char *p = why; *p; p++)
                if (*p == '\n') *p = ';';
            return fail(t, PLAT_TLS_UNTRUSTED, "the server's certificate was refused: %s", why);
        }
        return tls_fail(t, PLAT_TLS_FAIL, "the TLS handshake failed", r);
    }
    const char *proto = mbedtls_ssl_get_alpn_protocol(&t->ssl);
    snprintf(t->alpn, sizeof t->alpn, "%s", proto ? proto : "");
    const char *v = mbedtls_ssl_get_version(&t->ssl);
    snprintf(t->version, sizeof t->version, "%s", !v ? "TLS" : !strcmp(v, "TLSv1.3") ? "TLS 1.3"
             : !strcmp(v, "TLSv1.2") ? "TLS 1.2" : v);
    t->done = 1;
    return PLAT_TLS_OK;
}

// mbedTLS's read: bytes (> 0), CLOSED, WANT_READ or FAIL
static long raw_read(PlatTls *t, unsigned char *buf, size_t n) {
    for (;;) {
        int r = mbedtls_ssl_read(&t->ssl, buf, n);
        if (r > 0) return r;
        if (r == 0 || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
            t->closed = 1;
            return PLAT_TLS_CLOSED;
        }
        if (r == MBEDTLS_ERR_SSL_WANT_READ) return PLAT_TLS_WANT_READ;
        if (r == MBEDTLS_ERR_SSL_WANT_WRITE) return PLAT_TLS_WANT_READ;   // a write mbedTLS owes: retried at readiness
        if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;   // TLS 1.3, after the handshake
        return tls_fail(t, PLAT_TLS_FAIL, "reading failed", r);
    }
}

long plat_tls_read(PlatTls *t, void *buf, size_t n, int peek) {
    if (t->failed || !t->done || !n) return PLAT_TLS_FAIL;
    if (peek) {
        if (!t->peek_len) {
            long r = raw_read(t, t->peek, sizeof t->peek);
            if (r <= 0) return r;
            t->peek_len = (size_t)r;
        }
        size_t k = n < t->peek_len ? n : t->peek_len;
        memcpy(buf, t->peek, k);
        return (long)k;
    }
    if (t->peek_len) {   // what a peek kept comes first
        size_t k = n < t->peek_len ? n : t->peek_len;
        memcpy(buf, t->peek, k);
        memmove(t->peek, t->peek + k, t->peek_len - k);
        t->peek_len -= k;
        return (long)k;
    }
    if (t->closed) return PLAT_TLS_CLOSED;
    return raw_read(t, buf, n);
}

long plat_tls_write(PlatTls *t, const void *buf, size_t n) {
    if (t->failed || !t->done || !n) return PLAT_TLS_FAIL;
    int r = mbedtls_ssl_write(&t->ssl, buf, n);
    if (r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_WANT_READ) {
        // mbedTLS keeps a record it could not send whole: as plat_tls_win.c, a short wait so it is not left queued
        uint64_t until = plat_ms() + FLUSH_WAIT_MS;
        while ((r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_WANT_READ) && plat_ms() < until) {
            PlatPollFd p = {t->s, PLAT_POLLOUT, 0};
            plat_poll(&p, 1, 20);
            r = mbedtls_ssl_write(&t->ssl, buf, n);
        }
        if (r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_WANT_READ) return PLAT_TLS_WANT_WRITE;
    }
    if (r <= 0) return tls_fail(t, PLAT_TLS_FAIL, "writing failed", r);
    return r;
}

size_t plat_tls_pending(PlatTls *t) { return t->peek_len + mbedtls_ssl_get_bytes_avail(&t->ssl); }
const char *plat_tls_alpn(PlatTls *t) { return t->alpn; }
const char *plat_tls_version(PlatTls *t) { return t->version; }
const char *plat_tls_error(PlatTls *t) { return t->error; }

void plat_tls_free(PlatTls *t) {
    if (!t) return;
    if (t->done && !t->failed && !t->closed) mbedtls_ssl_close_notify(&t->ssl);   // best effort: no waiting
    mbedtls_ssl_free(&t->ssl);
    mbedtls_ssl_config_free(&t->conf);
    mbedtls_x509_crt_free(&t->ca);
    free(t);
}
