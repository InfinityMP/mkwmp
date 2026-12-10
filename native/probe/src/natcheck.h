// What the game's NAT check got (issue #46). As it joins a session, Pia opens a few UDP sockets one after another and
// sends 16-byte probes on each: a big-endian kind and twelve zero bytes. The server (rust/gateway/src/nat.rs, UDP 10025;
// Nextendo's own hosts in that mode) answers kinds 101-103 with the sender's public port and address; kind 0 gets no
// answer on an MKWMP server. Without answers the game gives up some 17 s later with 2318-0201.
//
// npln.c counts here from the game's threads: a short lock, no log, no I/O. ui/natwatch.c takes each finished check
// from a thread of its own, logs one line and tells the player when nothing was answered.
#ifndef MKWMP_NATCHECK_H
#define MKWMP_NATCHECK_H

#include <stddef.h>
#include <stdint.h>

enum {
    NATCHECK_ERROR = 0x1933e,      // 2318-0201 as the matchmaking controller's event says it (detail 0x1/0x1933e)
    NATCHECK_PORT = 10025,         // an MKWMP server's responder
    NATCHECK_QUIET_MS = 8000,      // no probe for this long: the check is over (its sockets start about 4 s apart)
    NATCHECK_LATE_MS = 30000,      // an error this long after the last probe still belongs to that check
    NATCHECK_SOCKETS = 8,          // sockets told apart in one check
};

typedef struct NatSocket {
    uint16_t local, mapped;        // its port here, and the public one the replies name (0: no reply yet)
    uint8_t moved;                 // two replies on it named different public ports
} NatSocket;

typedef struct NatRun {
    uint64_t first_ms, last_ms;    // the first probe, and the last of kinds 101-103
    uint8_t asked;                 // a kind 101-103 was sent: only those ask every server for an answer
    uint32_t sent[4], got[4];      // kinds 0, 101, 102, 103
    uint32_t send_failed;          // the system refused to send (not in sent)
    int nsock;
    NatSocket sock[NATCHECK_SOCKETS];
    uint32_t address;              // the public address the replies name: compared, never logged
    uint8_t address_moved;         // two replies named different ones
    uint8_t failed;                // the game gave up with 2318-0201
} NatRun;

// ---- from the game's threads. A datagram that is no probe or reply is ignored.
// b: the 16 bytes sent; local: the socket's port here; ok: the system took it.
void natcheck_sent(const uint8_t b[16], unsigned local, int ok, uint64_t now);
void natcheck_received(const uint8_t b[16], unsigned local, uint64_t now);
void natcheck_error(uint64_t now);   // the game posted 2318-0201

// ---- from the mod's thread
// The check that ended since the last call (the error, or NATCHECK_QUIET_MS without a probe). 1: copied to out.
int natcheck_take(uint64_t now, NatRun *out);
// The game gave up and nothing at all came back: the network (or the server's port) is to blame. 0 when anything did.
int natcheck_unanswered(const NatRun *r);
// One line for the log: what was sent and answered, and whether the public address or ports changed. Never the address.
void natcheck_text(const NatRun *r, char *out, size_t cap);

#endif
