// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// The parts of an HTTP/1.1 client that need no socket (http_parse.c), for plat_http_ps5.c, the mod's own client where
// no system HTTP library exists (the PS5 build). Pure functions: tests/test_http_parse.c runs them anywhere.
#ifndef MKWMP_HTTP_PARSE_H
#define MKWMP_HTTP_PARSE_H

#include <stddef.h>

enum { HTTP_HOST_MAX = 256, HTTP_PATH_MAX = 4096, HTTP_HEAD_MAX = 65536 };

typedef struct {
    int tls;                      // https
    char host[HTTP_HOST_MAX];     // as written (a name or an IPv4 literal; no IPv6 literals)
    int port;                     // the URL's, else 80 / 443
    int port_given;               // the URL named it (the Host header then says it)
    char path[HTTP_PATH_MAX];     // the path and query ("/" when the URL has none); no fragment
} HttpUrl;

// 1 when url is an http:// or https:// address this client can ask; no user info, no IPv6 literal, no control
// characters or spaces.
int http_url_parse(const char *url, HttpUrl *out);
// A Location header's target against the URL it answered (absolute, or a path from the same host); 1 when it is one
// http_url_parse takes.
int http_url_join(const HttpUrl *base, const char *location, HttpUrl *out);

typedef struct {
    int status;                   // the status line's code; 0 when the head is not HTTP/1.x
    int retry_after;              // Retry-After in seconds (a date reads as 0)
    int chunked;                  // Transfer-Encoding: chunked
    long long content_length;     // -1 when absent (or chunked): the body ends with the connection
    char location[2048];          // "" when absent or too long
} HttpHead;

// The length of the head in buf (through the empty line), 0 when it has not all come yet, -1 when it is longer than
// HTTP_HEAD_MAX without ending.
long http_head_end(const char *buf, size_t len);
// Reads a whole head (buf[0..len), len from http_head_end). 1 when it is an HTTP/1.x answer.
int http_head_parse(const char *buf, size_t len, HttpHead *out);

// A chunked body taken apart as it comes: the data goes to sink, the sizes and trailers are dropped.
typedef struct {
    int state;                    // internal
    unsigned long long left;      // of the current chunk
    int digits;
    int done;                     // the last chunk and its trailers came: the body is over
    int bad;                      // not a chunked body: stop reading
} HttpChunked;
void http_chunked_feed(HttpChunked *c, const char *in, size_t n, void (*sink)(void *user, const char *p, size_t n),
                       void *user);

#endif
