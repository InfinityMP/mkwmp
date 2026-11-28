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

int main(void) {
    huffman();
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
