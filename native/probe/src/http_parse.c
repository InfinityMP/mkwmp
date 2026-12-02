// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// http_parse.h: URLs, a response's head and a chunked body, with no socket.
#include "http_parse.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int lower_eq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    return 1;
}

int http_url_parse(const char *url, HttpUrl *out) {
    memset(out, 0, sizeof *out);
    if (!url) return 0;
    for (const char *p = url; *p; p++)
        if ((unsigned char)*p <= 0x20 || *p == 0x7f) return 0;
    const char *rest;
    if (lower_eq(url, "https://", 8)) out->tls = 1, rest = url + 8;
    else if (lower_eq(url, "http://", 7)) rest = url + 7;
    else return 0;
    size_t auth = strcspn(rest, "/?#");
    if (!auth || memchr(rest, '@', auth) || rest[0] == '[') return 0;
    const char *colon = memchr(rest, ':', auth);
    size_t host_len = colon ? (size_t)(colon - rest) : auth;
    if (!host_len || host_len >= sizeof out->host) return 0;
    memcpy(out->host, rest, host_len);
    for (size_t i = 0; i < host_len; i++) {
        char c = out->host[i];
        if (!(isalnum((unsigned char)c) || c == '-' || c == '.' || c == '_')) return 0;
    }
    out->port = out->tls ? 443 : 80;
    if (colon) {
        const char *d = colon + 1, *end = rest + auth;
        if (d == end || end - d > 5) return 0;
        long port = 0;
        for (; d < end; d++) {
            if (!isdigit((unsigned char)*d)) return 0;
            port = port * 10 + (*d - '0');
        }
        if (port < 1 || port > 65535) return 0;
        out->port = (int)port, out->port_given = 1;
    }
    const char *path = rest + auth;
    size_t path_len = strcspn(path, "#");
    if (!path_len || path[0] == '#') {
        strcpy(out->path, "/");
        return 1;
    }
    if (path[0] == '?') {   // "http://h?q": the path is "/" and the query stays
        if (path_len + 1 >= sizeof out->path) return 0;
        out->path[0] = '/';
        memcpy(out->path + 1, path, path_len);
        out->path[path_len + 1] = 0;
        return 1;
    }
    if (path_len >= sizeof out->path) return 0;
    memcpy(out->path, path, path_len);
    out->path[path_len] = 0;
    return 1;
}

int http_url_join(const HttpUrl *base, const char *location, HttpUrl *out) {
    if (!location || !*location) return 0;
    if (lower_eq(location, "http://", 7) || lower_eq(location, "https://", 8)) return http_url_parse(location, out);
    if (location[0] != '/' || location[1] == '/') return 0;   // a relative path or a scheme-less "//host" is not followed
    char url[HTTP_HOST_MAX + HTTP_PATH_MAX + 32];
    int n = base->port_given ? snprintf(url, sizeof url, "%s://%s:%d%s", base->tls ? "https" : "http", base->host,
                                        base->port, location)
                             : snprintf(url, sizeof url, "%s://%s%s", base->tls ? "https" : "http", base->host, location);
    return n > 0 && (size_t)n < sizeof url && http_url_parse(url, out);
}

long http_head_end(const char *buf, size_t len) {
    for (size_t i = 0; i + 3 < len; i++)
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') return (long)(i + 4);
    return len > HTTP_HEAD_MAX ? -1 : 0;
}

int http_head_parse(const char *buf, size_t len, HttpHead *out) {
    memset(out, 0, sizeof *out);
    out->content_length = -1;
    if (len < 12 || memcmp(buf, "HTTP/1.", 7) || buf[8] != ' ') return 0;
    if (!isdigit((unsigned char)buf[9]) || !isdigit((unsigned char)buf[10]) || !isdigit((unsigned char)buf[11]))
        return 0;
    out->status = (buf[9] - '0') * 100 + (buf[10] - '0') * 10 + (buf[11] - '0');
    const char *end = buf + len;
    const char *line = memchr(buf, '\n', len);
    while (line && ++line < end) {
        const char *eol = memchr(line, '\n', (size_t)(end - line));
        if (!eol) break;
        size_t n = (size_t)(eol - line);
        if (n && line[n - 1] == '\r') n--;
        const char *colon = memchr(line, ':', n);
        if (colon) {
            size_t name = (size_t)(colon - line);
            const char *v = colon + 1, *ve = line + n;
            while (v < ve && (*v == ' ' || *v == '\t')) v++;
            while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t')) ve--;
            size_t vn = (size_t)(ve - v);
            if (name == 11 && lower_eq(line, "retry-after", 11)) {
                int secs = 0, ok = vn > 0 && vn < 10;
                for (size_t i = 0; ok && i < vn; i++) ok = isdigit((unsigned char)v[i]), secs = secs * 10 + (v[i] - '0');
                out->retry_after = ok ? secs : 0;
            } else if (name == 17 && lower_eq(line, "transfer-encoding", 17)) {
                // the last coding is the one that frames the body
                out->chunked = vn >= 7 && lower_eq(ve - 7, "chunked", 7);
            } else if (name == 14 && lower_eq(line, "content-length", 14)) {
                long long cl = 0;
                int ok = vn > 0 && vn < 19;
                for (size_t i = 0; ok && i < vn; i++) ok = isdigit((unsigned char)v[i]), cl = cl * 10 + (v[i] - '0');
                if (ok) out->content_length = cl;
            } else if (name == 8 && lower_eq(line, "location", 8) && vn < sizeof out->location) {
                memcpy(out->location, v, vn);
                out->location[vn] = 0;
            }
        }
        line = eol;
    }
    if (out->chunked) out->content_length = -1;   // RFC 9112 6.3: chunked wins over a length
    return 1;
}

enum { C_SIZE, C_EXT, C_SIZE_LF, C_DATA, C_DATA_CR, C_DATA_LF, C_TRAILER, C_TRAILER_LF, C_TRAILER_LINE, C_DONE };

void http_chunked_feed(HttpChunked *c, const char *in, size_t n, void (*sink)(void *user, const char *p, size_t n),
                       void *user) {
    size_t i = 0;
    while (i < n && !c->done && !c->bad) {
        char ch = in[i];
        switch (c->state) {
        case C_SIZE:
            if (isxdigit((unsigned char)ch)) {
                if (++c->digits > 15) { c->bad = 1; break; }
                c->left = c->left * 16 + (unsigned long long)(isdigit((unsigned char)ch) ? ch - '0' : (tolower(ch) - 'a' + 10));
            } else if (ch == ';' || ch == ' ' || ch == '\t') {
                c->state = C_EXT;
            } else if (ch == '\r') {
                c->state = C_SIZE_LF;
            } else if (ch == '\n') {
                i++;
                goto size_done;
            } else {
                c->bad = 1;
            }
            i++;
            break;
        case C_EXT:   // chunk extensions are dropped
            if (ch == '\r') c->state = C_SIZE_LF;
            else if (ch == '\n') { i++; goto size_done; }
            i++;
            break;
        case C_SIZE_LF:
            if (ch != '\n') { c->bad = 1; break; }
            i++;
        size_done:
            if (!c->digits) { c->bad = 1; break; }
            c->digits = 0;
            c->state = c->left ? C_DATA : C_TRAILER;
            break;
        case C_DATA: {
            size_t k = n - i;
            if (k > c->left) k = (size_t)c->left;
            sink(user, in + i, k);
            i += k;
            c->left -= k;
            if (!c->left) c->state = C_DATA_CR;
            break;
        }
        case C_DATA_CR:
            if (ch == '\r') c->state = C_DATA_LF, i++;
            else if (ch == '\n') c->state = C_SIZE, i++;
            else c->bad = 1;
            break;
        case C_DATA_LF:
            if (ch != '\n') { c->bad = 1; break; }
            c->state = C_SIZE, i++;
            break;
        case C_TRAILER:   // at the start of a trailer line: an empty one ends the body
            if (ch == '\r') c->state = C_TRAILER_LF;
            else if (ch == '\n') c->done = 1, c->state = C_DONE;
            else c->state = C_TRAILER_LINE;
            i++;
            break;
        case C_TRAILER_LF:
            if (ch != '\n') { c->bad = 1; break; }
            c->done = 1, c->state = C_DONE, i++;
            break;
        case C_TRAILER_LINE:
            if (ch == '\n') c->state = C_TRAILER;
            i++;
            break;
        default:
            c->done = 1;
        }
    }
}
