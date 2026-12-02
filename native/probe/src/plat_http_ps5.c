// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// plat_http.h for the PS5 build: no system HTTP library to load there (the Linux build loads libcurl), so the
// mod speaks HTTP/1.1 itself: plat_net.h's sockets, plat_tls_new_public for https (mbedTLS, Mozilla's roots compiled
// in; plat_tls_mbedtls.c), http_parse.c for the answer. One connection per request (Connection: close).
//
// As the libcurl build: timeout_ms bounds the whole request; plat_http never follows a redirect and plat_http_ex
// follows up to 5 unless no_redirect (301/302/303 go on as GET without a body, 307/308 as they were); a token is
// never carried to another address. The body is kept up to cap - 1 bytes, the rest read and dropped.
#include "http_parse.h"
#include "plat_http.h"
#include "plat_net.h"
#include "plat_tls.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { BODY_DROP_MAX = 64 << 20, REDIRECTS_MAX = 5, BEARER_MAX = 4096 };

static _Thread_local char g_error[160];

const char *plat_http_error(void) { return g_error; }

static void say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_error, sizeof g_error, fmt, ap);
    va_end(ap);
}

typedef struct {
    PlatSock s;
    PlatTls *tls;
    uint64_t deadline;   // plat_ms
} Conn;

static int left_ms(const Conn *c) {
    uint64_t now = plat_ms();
    return now >= c->deadline ? 0 : (int)(c->deadline - now);
}

// 1 when the socket is ready for events before the deadline
static int wait_for(Conn *c, short events) {
    for (;;) {
        int ms = left_ms(c);
        if (!ms) return 0;
        PlatPollFd p = {c->s, events, 0};
        int r = plat_poll(&p, 1, ms);
        if (r > 0) return 1;
        if (r == 0) return 0;
        if (plat_net_error() != PLAT_NET_INTR) return 0;
    }
}

static int open_conn(Conn *c, const HttpUrl *u) {
    // the console's resolver (plat_dns_ipv4: the title's getaddrinfo refuses every name); IPv4, as the mod's sockets are
    struct sockaddr_in sin = {0};
    sin.sin_family = AF_INET;
    sin.sin_port = htons((unsigned short)u->port);
    if (!plat_dns_ipv4(u->host, (uint8_t *)&sin.sin_addr)) {
        say("%s: the name was not found", u->host);
        return 0;
    }
    int ok = 0;
    for (int once = 1; once && !ok; once = 0) {
        c->s = socket(AF_INET, SOCK_STREAM, 0);
        if (c->s == PLAT_NO_SOCK) continue;
        if (plat_sock_nonblock(c->s)) goto next;
        if (!connect(c->s, (struct sockaddr *)&sin, sizeof sin)) {
            ok = 1;
            break;
        }
        if (plat_net_error() != PLAT_NET_INPROGRESS && plat_net_error() != PLAT_NET_WOULDBLOCK) goto next;
        if (wait_for(c, PLAT_POLLOUT)) {
            int err = 0;
            plat_socklen_t n = sizeof err;
            if (!getsockopt(c->s, SOL_SOCKET, SO_ERROR, (char *)&err, &n) && !err) {
                ok = 1;
                break;
            }
            say("%s:%d: the connection was refused (%d)", u->host, u->port, err);
        } else {
            say("%s:%d: no answer in time", u->host, u->port);
        }
    next:
        plat_sock_close(c->s);
        c->s = PLAT_NO_SOCK;
    }
    if (!ok) {
        if (!g_error[0]) say("%s:%d: could not connect (%lu)", u->host, u->port, plat_last_error());
        return 0;
    }
    if (!u->tls) return 1;
    char why[200];
    static const unsigned char alpn[] = "\x08http/1.1";
    c->tls = plat_tls_new_public(c->s, u->host, alpn, sizeof alpn - 1, why, sizeof why);
    if (!c->tls) {
        say("%s: TLS could not start: %s", u->host, why);
        return 0;
    }
    for (;;) {
        int r = plat_tls_handshake(c->tls);
        if (r == PLAT_TLS_OK) return 1;
        if ((r == PLAT_TLS_WANT_READ || r == PLAT_TLS_WANT_WRITE) &&
            wait_for(c, r == PLAT_TLS_WANT_READ ? PLAT_POLLIN : PLAT_POLLOUT))
            continue;
        say("%s: %s", u->host, r == PLAT_TLS_WANT_READ || r == PLAT_TLS_WANT_WRITE ? "the TLS handshake timed out"
                                                                                    : plat_tls_error(c->tls));
        return 0;
    }
}

static void close_conn(Conn *c) {
    if (c->tls) plat_tls_free(c->tls);
    if (c->s != PLAT_NO_SOCK) plat_sock_close(c->s);
    c->tls = NULL, c->s = PLAT_NO_SOCK;
}

static int send_all(Conn *c, const char *p, size_t n) {
    while (n) {
        long w;
        if (c->tls) {
            w = plat_tls_write(c->tls, p, n);
            if (w == PLAT_TLS_WANT_WRITE) {
                if (!wait_for(c, PLAT_POLLOUT)) return say("sending timed out"), 0;
                continue;
            }
            if (w <= 0) return say("sending failed: %s", plat_tls_error(c->tls)), 0;
        } else {
            w = send(c->s, p, n, MSG_NOSIGNAL);
            if (w < 0) {
                int e = plat_net_error();
                if (e == PLAT_NET_INTR) continue;
                if (e == PLAT_NET_WOULDBLOCK && wait_for(c, PLAT_POLLOUT)) continue;
                return say("sending failed (%lu)", plat_last_error()), 0;
            }
        }
        p += w, n -= (size_t)w;
    }
    return 1;
}

// bytes (> 0), 0 the connection ended, -1 failed or timed out (g_error says)
static long recv_some(Conn *c, char *buf, size_t n) {
    for (;;) {
        if (c->tls) {
            long r = plat_tls_read(c->tls, buf, n, 0);
            if (r > 0) return r;
            if (r == PLAT_TLS_CLOSED) return 0;
            if (r == PLAT_TLS_WANT_READ && wait_for(c, PLAT_POLLIN)) continue;
            return say(r == PLAT_TLS_WANT_READ ? "no answer in time" : "receiving failed: %s", plat_tls_error(c->tls)), -1;
        }
        long r = recv(c->s, buf, n, 0);
        if (r >= 0) return r;
        int e = plat_net_error();
        if (e == PLAT_NET_INTR) continue;
        if (e == PLAT_NET_WOULDBLOCK && wait_for(c, PLAT_POLLIN)) continue;
        return say(e == PLAT_NET_WOULDBLOCK ? "no answer in time" : "receiving failed (%lu)", plat_last_error()), -1;
    }
}

typedef struct {
    char *out;
    size_t cap, got, seen;
} Body;

static void keep(void *user, const char *p, size_t n) {
    Body *b = user;
    b->seen += n;
    if (b->cap && b->got < b->cap - 1) {
        size_t k = n < b->cap - 1 - b->got ? n : b->cap - 1 - b->got;
        memcpy(b->out + b->got, p, k);
        b->got += k;
    }
}

typedef struct {
    const char *method;
    const char *bearer, *body, *content_type, *accept;
    size_t body_len;
} Ask;

// One request on a new connection; the head into *head, the body into b. 1 when an answer came.
static int ask_once(const HttpUrl *u, const Ask *q, uint64_t deadline, HttpHead *head, Body *b) {
    Conn c = {PLAT_NO_SOCK, NULL, deadline};
    size_t cap = strlen(u->path) + strlen(u->host) + (q->bearer ? strlen(q->bearer) : 0) + 512 +
                 (q->content_type ? strlen(q->content_type) : 0) + (q->accept ? strlen(q->accept) : 0);
    char *req = malloc(cap), *buf = malloc(HTTP_HEAD_MAX + 4096);
    int ok = 0;
    if (!req || !buf) {
        say("out of memory");
        goto done;
    }
    int n = snprintf(req, cap, "%s %s HTTP/1.1\r\nHost: %s", q->method, u->path, u->host);
    if (u->port_given) n += snprintf(req + n, cap - (size_t)n, ":%d", u->port);
    n += snprintf(req + n, cap - (size_t)n, "\r\nUser-Agent: mkwmp\r\nConnection: close\r\nAccept-Encoding: identity\r\n");
    if (q->accept) n += snprintf(req + n, cap - (size_t)n, "Accept: %s\r\n", q->accept);
    if (q->bearer && *q->bearer) n += snprintf(req + n, cap - (size_t)n, "Authorization: Bearer %s\r\n", q->bearer);
    if (q->body) n += snprintf(req + n, cap - (size_t)n, "Content-Type: %s\r\n", q->content_type ? q->content_type : "application/json");
    if (q->body || !strcmp(q->method, "POST") || !strcmp(q->method, "PUT"))   // a POST without a body says length 0
        n += snprintf(req + n, cap - (size_t)n, "Content-Length: %zu\r\n", q->body ? q->body_len : 0);
    n += snprintf(req + n, cap - (size_t)n, "\r\n");
    if (n <= 0 || (size_t)n >= cap) {
        say("the request is too long");
        goto done;
    }
    if (!open_conn(&c, u) || !send_all(&c, req, (size_t)n) || (q->body && q->body_len && !send_all(&c, q->body, q->body_len)))
        goto done;
    // the head
    size_t have = 0;
    long end = 0;
    while (!(end = http_head_end(buf, have))) {
        long r = recv_some(&c, buf + have, HTTP_HEAD_MAX + 4096 - have);
        if (r <= 0) {
            if (!r) say("the server closed the connection before answering");
            goto done;
        }
        have += (size_t)r;
    }
    if (end < 0 || !http_head_parse(buf, (size_t)end, head)) {
        say("the answer is not HTTP");
        goto done;
    }
    // the body: what came with the head, then the rest, framed by chunks, the length, or the connection's end
    HttpChunked ch = {0};
    long long left = head->content_length;
    const int no_body = !strcmp(q->method, "HEAD") || head->status == 204 || head->status == 304 || head->status / 100 == 1;
    char *p = buf + end;
    size_t k = have - (size_t)end;
    for (int first = 1; !no_body; first = 0) {
        if (!first) {
            long r = recv_some(&c, buf, HTTP_HEAD_MAX + 4096);
            if (r < 0) goto done;
            if (r == 0) {
                if ((head->chunked && !ch.done) || left > 0) {
                    say("the answer was cut short");
                    goto done;
                }
                break;
            }
            p = buf, k = (size_t)r;
        }
        if (head->chunked) {
            http_chunked_feed(&ch, p, k, keep, b);
            if (ch.bad) {
                say("the answer's chunks are broken");
                goto done;
            }
            if (ch.done) break;
        } else {
            if (left >= 0 && (long long)k > left) k = (size_t)left;
            keep(b, p, k);
            if (left >= 0 && !(left -= (long long)k)) break;
        }
        if (b->seen > BODY_DROP_MAX) {
            say("the answer is too long");
            goto done;
        }
    }
    ok = 1;
done:
    if (req) memset(req, 0, cap);   // the bearer was in it
    free(req);
    free(buf);
    close_conn(&c);
    return ok;
}

static int same_origin(const HttpUrl *a, const HttpUrl *b) {
    return a->tls == b->tls && a->port == b->port && !strcmp(a->host, b->host);
}

static PlatHttpResult run(const char *url, Ask q, int timeout_ms, int follow, char *out, size_t cap) {
    PlatHttpResult r = {0};
    if (cap) out[0] = 0;
    g_error[0] = 0;
    plat_net_init();
    HttpUrl u, first;
    if (!http_url_parse(url, &u)) {
        say("not an address this client can ask");
        return r;
    }
    first = u;
    uint64_t deadline = plat_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 30000);
    for (int hop = 0;; hop++) {
        Body b = {out, cap, 0, 0};
        HttpHead head;
        if (!ask_once(&u, &q, deadline, &head, &b)) break;
        int redirect = head.status == 301 || head.status == 302 || head.status == 303 || head.status == 307 ||
                       head.status == 308;
        HttpUrl next;
        if (follow && redirect && head.location[0] && hop < REDIRECTS_MAX && http_url_join(&u, head.location, &next)) {
            if (head.status == 303 || ((head.status == 301 || head.status == 302) && strcmp(q.method, "GET") &&
                                       strcmp(q.method, "HEAD"))) {
                q.method = "GET", q.body = NULL, q.body_len = 0, q.content_type = NULL;
            }
            if (!same_origin(&next, &first)) q.bearer = NULL;   // never to another address
            u = next;
            if (cap) out[0] = 0;
            continue;
        }
        r.status = head.status;
        r.retry_after = head.retry_after;
        r.length = b.got;
        break;
    }
    if (cap) out[r.length < cap ? r.length : cap - 1] = 0;
    return r;
}

PlatHttpResult plat_http(const char *method, const char *url, const char *bearer, const char *json, char *out,
                         size_t cap, int timeout_ms) {
    Ask q = {method, bearer, json, NULL, NULL, json ? strlen(json) : 0};
    if (bearer && strlen(bearer) > 300) {   // as the libcurl build's fixed header: plat_http_ex takes long ones
        PlatHttpResult r = {0};
        if (cap) out[0] = 0;
        say("the token is too long");
        return r;
    }
    return run(url, q, timeout_ms, 0, out, cap);
}

PlatHttpResult plat_http_ex(const PlatHttpRequest *rq, char *out, size_t cap) {
    PlatHttpResult r = {0};
    if (cap) out[0] = 0;
    if (!rq || !rq->method || !rq->url) {
        say("no request");
        return r;
    }
    if (rq->bearer && strlen(rq->bearer) > BEARER_MAX) {
        say("headers too long");
        return r;
    }
    Ask q = {rq->method, rq->bearer, rq->body, rq->content_type, rq->accept, rq->body ? rq->body_len : 0};
    return run(rq->url, q, rq->timeout_ms, !rq->no_redirect, out, cap);
}
