// grpctrace.c: the game's online calls read from its gRPC's TLS plaintext (HTTP/2 + HPACK), against byte streams
// made by an independent encoder (python-hpack: tests/gen_grpctrace_vectors.py writes tests/grpctrace_vectors.h),
// fed in pieces of every size as SSL_write / SSL_read hand them over.
//
//   $zig = "C:\Users\alcmo\tools\zig-x86_64-windows-0.15.2\zig.exe"
//   & $zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra -Werror -o scratch\test_grpctrace.exe `
//       native\probe\tests\test_grpctrace.c native\probe\src\grpctrace.c
//   scratch\test_grpctrace.exe
#include "../src/grpctrace.h"
#include "grpctrace_vectors.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static char g_lines[32][512];
static int g_count;
static void sink(const char *line) {
    if (g_count < 32) snprintf(g_lines[g_count++], sizeof g_lines[0], "%s", line);
}
static int has(const char *text) {
    for (int i = 0; i < g_count; i++)
        if (strstr(g_lines[i], text)) return 1;
    return 0;
}

static void feed(const void *conn, int out, const uint8_t *b, size_t n, size_t piece, uint64_t now) {
    for (size_t at = 0; at < n; at += piece) grpctrace_data(conn, out, b + at, n - at < piece ? n - at : piece, now);
}

static void huffman(void) {
    // RFC 7541 C.4 / C.6 examples
    static const uint8_t www[] = {0xf1, 0xe3, 0xc2, 0xe5, 0xf2, 0x3a, 0x6b, 0xa0, 0xab, 0x90, 0xf4, 0xff};
    static const uint8_t date[] = {0xd0, 0x7a, 0xbe, 0x94, 0x10, 0x54, 0xd4, 0x44, 0xa8, 0x20, 0x05, 0x95, 0x04, 0x0b,
                                   0x81, 0x66, 0xe0, 0x82, 0xa6, 0x2d, 0x1b, 0xff};
    static const uint8_t cookie[] = {0x94, 0xe7, 0x82, 0x1d, 0xd7, 0xf2, 0xe6, 0xc7, 0xb3, 0x35, 0xdf, 0xdf, 0xcd, 0x5b,
                                     0x39, 0x60, 0xd5, 0xaf, 0x27, 0x08, 0x7f, 0x36, 0x72, 0xc1, 0xab, 0x27, 0x0f, 0xb5,
                                     0x29, 0x1f, 0x95, 0x87, 0x31, 0x60, 0x65, 0xc0, 0x03, 0xed, 0x4e, 0xe5, 0xb1, 0x06,
                                     0x3d, 0x50, 0x07};
    char out[128];
    int n = grpctrace_huffman(www, sizeof www, out, sizeof out);
    CHECK(n == 15 && !memcmp(out, "www.example.com", 15));
    n = grpctrace_huffman(date, sizeof date, out, sizeof out);
    CHECK(n == 29 && !memcmp(out, "Mon, 21 Oct 2013 20:13:21 GMT", 29));
    n = grpctrace_huffman(cookie, sizeof cookie, out, sizeof out);
    CHECK(n == 56 && !memcmp(out, "foo=ASDJKHQKBZXOQWEOPIUAXQWEOIU; max-age=3600; version=1", 56));
    // the whole length is returned past the cap; a code that is not one fails
    CHECK(grpctrace_huffman(www, sizeof www, out, 4) == 15 && !memcmp(out, "www.", 4));
    static const uint8_t eos[] = {0xff, 0xff, 0xff, 0xff};   // the EOS code in a string
    CHECK(grpctrace_huffman(eos, sizeof eos, out, sizeof out) == -1);
}

static void session(size_t piece, int every) {
    grpctrace_reset();
    g_count = 0;
    grpctrace_init(sink, every);
    int conn;
    feed(&conn, 1, kOut, sizeof kOut, piece, 1000);
    feed(&conn, 0, kIn, sizeof kIn, piece, 1250);
    grpctrace_tick(11000);
    grpctrace_tick(30000);   // a stall is said once

    const char *score = "grpc: /nn.npln.leaderboard.v1.LeaderboardService/RegisterScore failed: ";
    char want[256];
    snprintf(want, sizeof want, "%sstatus 13 (INTERNAL) \"score rejected\" after 250 ms", score);
    CHECK(has(want));
    snprintf(want, sizeof want, "%sthe game cancelled it (CANCEL) after 0 ms", score);
    CHECK(has(want));
    CHECK(has("grpc: /nn.npln.matchmaking.v1.RefereeService/GetRefereeResult failed: status 14 (UNAVAILABLE) \"unavailable\" after 250 ms"));
    CHECK(has("grpc: the server closed the connection (GOAWAY ENHANCE_YOUR_CALM, last stream 9)"));
    CHECK(has("grpc: /nn.npln.matchmaking.v1.GameSessionService/KeepUserSession has had no answer for 10 s"));
    CHECK(has("GetRefereeResult ok in 250 ms") == every);   // a call that worked: only in Debug mode
    int stalls = 0;
    for (int i = 0; i < g_count; i++) stalls += strstr(g_lines[i], "no answer") != NULL;
    CHECK(stalls == 1);
    CHECK(g_count == 5 + every);
    if (failures || (piece == 3 && every && getenv("SHOW"))) for (int i = 0; i < g_count; i++) printf("  piece %zu: %s\n", piece, g_lines[i]);
}

// HTTP/2 frame header + payload into b at *n
static void frame(uint8_t *b, size_t *n, uint8_t type, uint8_t flags, uint32_t stream, const uint8_t *p, size_t len) {
    uint8_t h[9] = {(uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len, type, flags,
                    (uint8_t)(stream >> 24), (uint8_t)(stream >> 16), (uint8_t)(stream >> 8), (uint8_t)stream};
    memcpy(b + *n, h, 9);
    memcpy(b + *n + 9, p, len);
    *n += 9 + len;
}

// The Room ID answer (GameSessionShortAlias) is logged with its name and game session, before the call ends.
static void alias_body(const char *name, size_t piece, const char *want) {
    grpctrace_reset();
    g_count = 0;
    grpctrace_init(sink, 0);
    static const char path[] = "/nn.npln.matchmaking.v1.GameSessionService/CreateGameSessionShortAlias";
    uint8_t req[256], out[512], msg[256], in[1024];
    size_t r = 0, o = 0, m = 0, i = 0;
    req[r++] = 0x04;   // literal without indexing, name = static 4 (:path), raw value
    req[r++] = (uint8_t)(sizeof path - 1);
    memcpy(req + r, path, sizeof path - 1);
    r += sizeof path - 1;
    frame(out, &o, 1, 4, 1, req, r);
    static const char gs[] = "tenants/t/gameSessions/abc";
    msg[m++] = 0;   // gRPC: not compressed, length below
    m += 4;
    msg[m++] = 0x0a, msg[m++] = (uint8_t)strlen(name);
    memcpy(msg + m, name, strlen(name)), m += strlen(name);
    msg[m++] = 0x12, msg[m++] = (uint8_t)(sizeof gs - 1);
    memcpy(msg + m, gs, sizeof gs - 1), m += sizeof gs - 1;
    msg[m++] = 0x1a, msg[m++] = 2, msg[m++] = 0x08, msg[m++] = 0x2a;   // Timestamp{seconds 42}
    uint32_t len = (uint32_t)(m - 5);
    msg[1] = (uint8_t)(len >> 24), msg[2] = (uint8_t)(len >> 16), msg[3] = (uint8_t)(len >> 8), msg[4] = (uint8_t)len;
    static const uint8_t status200[] = {0x88};
    static const uint8_t trailer[] = {0x00, 11, 'g', 'r', 'p', 'c', '-', 's', 't', 'a', 't', 'u', 's', 1, '0'};
    frame(in, &i, 1, 4, 1, status200, sizeof status200);
    frame(in, &i, 0, 0, 1, msg, m);
    frame(in, &i, 1, 5, 1, trailer, sizeof trailer);
    int conn;
    feed(&conn, 1, out, o, piece, 1000);
    feed(&conn, 0, in, i, piece, 1100);
    CHECK(has(want));
    CHECK(g_count == 1);   // the call itself worked: nothing else outside Debug mode
    if (failures) for (int k = 0; k < g_count; k++) printf("  alias piece %zu: %s\n", piece, g_lines[k]);
}

static void fix_alias(void) {
    char a[] = "\x0a\x35tenants/t-e96531c6-lp1/gameSessionShortAliases/2AL01P\x12\x05x";
    CHECK(grpctrace_fix_alias((uint8_t *)a, sizeof a - 1) == 1);
    CHECK(strstr(a, "tenants/t-e96531c6-lp1/GameSessionShortAliases/2AL01P") != NULL);
    CHECK(grpctrace_fix_alias((uint8_t *)a, sizeof a - 1) == 0);   // already right: untouched
    char b[] = "/gameSessionShortAliases/1 /gameSessionShortAliases/2 /gameSessions/3 gameSessionShortAliases/4";
    CHECK(grpctrace_fix_alias((uint8_t *)b, sizeof b - 1) == 2);
    CHECK(!strcmp(b, "/GameSessionShortAliases/1 /GameSessionShortAliases/2 /gameSessions/3 gameSessionShortAliases/4"));
    char c[] = "/gameSessionShortAliases";   // no '/' after it: not a name's collection
    CHECK(grpctrace_fix_alias((uint8_t *)c, sizeof c - 1) == 0);
    CHECK(grpctrace_fix_alias(NULL, 10) == 0);
}

// One HEADERS frame (END_STREAM | END_HEADERS) of HPACK literals without indexing, plain strings (RFC 7541 6.2.2).
static size_t headers(uint8_t *f, uint32_t stream, const char *const *kv, int pairs) {
    size_t n = 9;
    for (int i = 0; i < pairs * 2; i++) {
        if (i % 2 == 0) f[n++] = 0x00;
        size_t k = strlen(kv[i]);
        f[n++] = (uint8_t)k;
        memcpy(f + n, kv[i], k);
        n += k;
    }
    const size_t len = n - 9;
    const uint8_t h[9] = {0, (uint8_t)(len >> 8), (uint8_t)len, 1, 5, 0, 0, 0, (uint8_t)stream};
    memcpy(f, h, 9);
    return n;
}

// Nextendo refusing the game's version (issue #36): flagged once, whether the call was seen or not
static void version_refused(void) {
    grpctrace_reset();
    g_count = 0;
    grpctrace_init(sink, 0);
    int conn;
    uint8_t f[256];
    static const char *const req[] = {":path", "/nn.npln.matchmaking.v1.Matchmaker/CreateMatchmakingTicket"};
    feed(&conn, 1, f, headers(f, 1, req, 1), 1, 1000);
    CHECK(!grpctrace_version_refused());
    static const char *const refused[] = {"grpc-status", "9", "grpc-message", "game%20version%20mismatch"};
    feed(&conn, 0, f, headers(f, 1, refused, 2), 1, 1094);
    CHECK(has("CreateMatchmakingTicket failed: status 9 (FAILED_PRECONDITION) \"game version mismatch\" after 94 ms"));
    CHECK(grpctrace_version_refused() == 1);
    CHECK(grpctrace_version_refused() == 0);
    // a stream the trace never saw start still counts
    feed(&conn, 0, f, headers(f, 7, refused, 2), 5, 2000);
    CHECK(has("a call on stream 7 failed: status 9"));
    CHECK(grpctrace_version_refused() == 1);
    // another status 9, or the same words with another status, does not
    static const char *const other[] = {"grpc-status", "9", "grpc-message", "not in a room"};
    static const char *const other2[] = {"grpc-status", "3", "grpc-message", "game version mismatch"};
    feed(&conn, 0, f, headers(f, 9, other, 2), 64, 3000);
    feed(&conn, 0, f, headers(f, 11, other2, 2), 64, 3000);
    CHECK(!grpctrace_version_refused());
    // reset forgets it
    feed(&conn, 0, f, headers(f, 13, refused, 2), 64, 4000);
    grpctrace_reset();
    CHECK(!grpctrace_version_refused());
}

int main(void) {
    huffman();
    version_refused();
    fix_alias();
    alias_body("tenants/t-e96531c6-lp1/gameSessionShortAliases/2AL01P", 7,
               "answered name=\"tenants/t-e96531c6-lp1/gameSessionShortAliases/2AL01P\"");
    for (size_t piece = 1; piece <= 64; piece = piece * 3 + 1) {
        alias_body("tenants/t/GameSessionShortAliases/123456", piece,
                   "CreateGameSessionShortAlias answered name=\"tenants/t/GameSessionShortAliases/123456\" "
                   "game_session=\"tenants/t/gameSessions/abc\"");
        alias_body("123456", piece, "answered name=\"123456\" game_session=");
    }
    const size_t pieces[] = {1, 2, 3, 7, 9, 10, 64, 100000};
    for (size_t i = 0; i < sizeof pieces / sizeof pieces[0]; i++) {
        session(pieces[i], 0);
        session(pieces[i], 1);
    }
    // two connections at once keep their own tables and calls
    grpctrace_reset();
    g_count = 0;
    grpctrace_init(sink, 0);
    int a, b;
    grpctrace_data(&a, 1, kOut, 200, 1000);
    grpctrace_data(&b, 1, kOut, sizeof kOut, 1000);
    grpctrace_data(&a, 1, kOut + 200, sizeof kOut - 200, 1000);
    grpctrace_data(&b, 0, kIn, sizeof kIn, 1100);
    grpctrace_data(&a, 0, kIn, sizeof kIn, 1100);
    int score = 0;
    for (int i = 0; i < g_count; i++) score += strstr(g_lines[i], "status 13 (INTERNAL)") != NULL;
    CHECK(score == 2);
    // garbage never crashes and logs nothing
    grpctrace_reset();
    g_count = 0;
    uint8_t junk[4096];
    for (size_t i = 0; i < sizeof junk; i++) junk[i] = (uint8_t)(i * 2654435761u >> 13);
    grpctrace_data(&a, 0, junk, sizeof junk, 1000);
    grpctrace_data(&a, 1, junk, sizeof junk, 1000);
    CHECK(g_count <= 1);
    printf(failures ? "FAILED: %d\n" : "ok\n", failures);
    return failures != 0;
}
