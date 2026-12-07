// The game's online calls (gRPC over HTTP/2), read from the plaintext its embedded OpenSSL writes and reads.
//
// Nextendo's traffic is TLS from the game itself, so the network trace never names a call. The mod hands every
// SSL_write / SSL_read buffer of the game's gRPC (1.38, "OpenSSL_For_NPLN") to grpctrace_data(); this file follows
// HTTP/2's frames and HPACK's header tables per connection and direction, and logs:
//   - every call that fails (grpc-status other than 0, an HTTP status other than 200, a reset stream, a GOAWAY that
//     refused it): always, for every player: a few lines in a session at most (issues #18, #20);
//   - a call the server has not started answering 10 s after it was sent: always, once per call;
//   - in Debug mode (grpctrace_init's every_call): every call's end with its time.
// The bodies (DATA frames) are skipped without being read or kept. Pure C, no platform calls: tested on the host.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef void (*GrpcTraceLog)(const char *line);

// log: where lines go (the mod's log); every_call: Debug mode (MKWMP_TRACE_EDGES=1).
void grpctrace_init(GrpcTraceLog log, int every_call);

// Plaintext of one TLS connection (conn: the game's SSL*), in order: out = written by the game (SSL_write),
// else read by it (SSL_read, the bytes it got). Thread-safe.
void grpctrace_data(const void *conn, int out, const uint8_t *buf, size_t n, uint64_t now_ms);

// Nextendo names a Room ID "tenants/<t>/gameSessionShortAliases/<id>"; the game takes only "GameSessionShortAliases"
// and aborts on anything else (1.8.0 0x1507f60, from the GameSessionShortAlias converter 0x14f9f10). Puts the capital
// back in the server's plaintext, in place (same length: no frame, message or field length changes). Returns how many
// it changed. A name split across two buffers is not seen (the answer is a ~100-byte message in one TLS record).
int grpctrace_fix_alias(uint8_t *buf, size_t n);

// Nextendo refused the running game's version: a call failed with grpc-status 9 (FAILED_PRECONDITION) and the message
// "game version mismatch" (issues #36, #44; the game only shows 2321-3072). Returns 1
// once after such an answer, then 0 until the next one: a mod thread polls it, since grpctrace_data runs on the
// game's thread. Thread-safe.
int grpctrace_version_refused(void);

// The calls still waiting for an answer: logged once each when the server has not answered in 10 s. Called by
// grpctrace_data too (at most once a second); thread-safe.
void grpctrace_tick(uint64_t now_ms);

// Test hooks: HPACK's Huffman decoder (returns the decoded length or -1) and the state reset.
int grpctrace_huffman(const uint8_t *in, size_t n, char *out, size_t cap);
void grpctrace_reset(void);
