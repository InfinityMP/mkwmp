// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// http_parse.c (the PS5 build's HTTP client, plat_http_ps5.c), with no network: URLs, heads, chunked bodies fed in every
// split. Build and run on any host: zig cc -Isrc tests/test_http_parse.c src/http_parse.c -o t && ./t
#include "http_parse.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond)                                                                                                   \
    do {                                                                                                              \
        if (!(cond)) printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond), failures++;                                \
    } while (0)

static void urls(void) {
    HttpUrl u;
    CHECK(http_url_parse("https://nextendo.network/api/oauth/token", &u));
    CHECK(u.tls && u.port == 443 && !u.port_given && !strcmp(u.host, "nextendo.network"));
    CHECK(!strcmp(u.path, "/api/oauth/token"));
    CHECK(http_url_parse("http://192.168.1.5:8080", &u) && u.port == 8080 && u.port_given && !strcmp(u.path, "/"));
    CHECK(http_url_parse("HTTP://h.example?x=1#frag", &u) && !u.tls && !strcmp(u.path, "/?x=1"));
    CHECK(http_url_parse("https://h/a/b?c=d#e", &u) && !strcmp(u.path, "/a/b?c=d"));
    CHECK(!http_url_parse("ftp://h/", &u));
    CHECK(!http_url_parse("https://user@h/", &u));
    CHECK(!http_url_parse("https://[::1]/", &u));
    CHECK(!http_url_parse("https://h:0/", &u));
    CHECK(!http_url_parse("https://h:65536/", &u));
    CHECK(!http_url_parse("https://h/a b", &u));
    CHECK(!http_url_parse("https:///x", &u));
    HttpUrl base, j;
    http_url_parse("https://api.example:8443/v1/x", &base);
    CHECK(http_url_join(&base, "/v2/y?z", &j) && j.tls && j.port == 8443 && !strcmp(j.host, "api.example") &&
          !strcmp(j.path, "/v2/y?z"));
    CHECK(http_url_join(&base, "http://other/", &j) && !j.tls && !strcmp(j.host, "other"));
    CHECK(!http_url_join(&base, "relative/path", &j));
    CHECK(!http_url_join(&base, "//evil.example/", &j));
}

static void heads(void) {
    const char *h = "HTTP/1.1 429 Too Many Requests\r\nRetry-After: 30\r\nContent-Length: 12\r\n"
                    "location:  https://x/y \r\n\r\nbody";
    long end = http_head_end(h, strlen(h));
    CHECK(end == (long)(strlen(h) - 4));
    HttpHead hd;
    CHECK(http_head_parse(h, (size_t)end, &hd));
    CHECK(hd.status == 429 && hd.retry_after == 30 && hd.content_length == 12 && !hd.chunked);
    CHECK(!strcmp(hd.location, "https://x/y"));
    const char *c = "HTTP/1.0 200 OK\r\nTransfer-Encoding: gzip, chunked\r\nContent-Length: 5\r\n"
                    "Retry-After: Wed, 21 Oct 2015 07:28:00 GMT\r\n\r\n";
    CHECK(http_head_parse(c, strlen(c), &hd) && hd.status == 200 && hd.chunked && hd.content_length == -1);
    CHECK(hd.retry_after == 0);
    CHECK(http_head_end("HTTP/1.1 200 OK\r\nA: b\r\n", 24) == 0);
    CHECK(!http_head_parse("SSH-2.0-OpenSSH\r\n\r\n", 19, &hd) && hd.status == 0);
}

typedef struct {
    char buf[256];
    size_t n;
} Out;
static void sink(void *user, const char *p, size_t n) {
    Out *o = user;
    memcpy(o->buf + o->n, p, n);
    o->n += n;
}

// the body fed in pieces of every size: the result must not depend on where reads split it
static void chunked_split(const char *wire, const char *want, int want_bad) {
    size_t len = strlen(wire);
    for (size_t step = 1; step <= len; step++) {
        HttpChunked c = {0};
        Out o = {{0}, 0};
        for (size_t at = 0; at < len && !c.done && !c.bad; at += step)
            http_chunked_feed(&c, wire + at, at + step > len ? len - at : step, sink, &o);
        if (want_bad) {
            CHECK(c.bad);
            continue;
        }
        CHECK(c.done && !c.bad);
        CHECK(o.n == strlen(want) && !memcmp(o.buf, want, o.n));
    }
}

static void chunked(void) {
    chunked_split("4\r\nWiki\r\n6;name=v\r\npedia \r\nE\r\nin \r\n\r\nchunks.\r\n0\r\n\r\n", "Wikipedia in \r\n\r\nchunks.", 0);
    chunked_split("a\r\n0123456789\r\n0\r\nX-Trailer: 1\r\n\r\n", "0123456789", 0);
    chunked_split("3\n" "abc\n" "0\n\n", "abc", 0);
    chunked_split("zz\r\n", "", 1);
    chunked_split("\r\n", "", 1);
    chunked_split("3\r\nabcX", "", 1);
}

int main(void) {
    urls();
    heads();
    chunked();
    printf(failures ? "%d failure(s)\n" : "http_parse: all passed\n", failures);
    return failures != 0;
}
