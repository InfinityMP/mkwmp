// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// What the game's NAT check got: see natcheck.h.
#include "natcheck.h"

#include "plat.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static PlatLock g_lock = PLAT_LOCK_INIT;
static NatRun g_run;    // the check going on (first_ms 0: none)
static NatRun g_last;   // the one that ended quietly, for an error that comes after it
static NatRun g_done;   // ended, not taken yet
static int g_have_done;

static int kind_of(const uint8_t *b) {   // the index in sent / got; -1: no probe
    if (b[0] || b[1] || b[2]) return -1;
    return b[3] == 0 ? 0 : b[3] >= 101 && b[3] <= 103 ? b[3] - 100 : -1;
}

static NatSocket *sock_of(NatRun *r, unsigned local) {
    for (int i = 0; i < r->nsock; i++)
        if (r->sock[i].local == local) return &r->sock[i];
    if (r->nsock == NATCHECK_SOCKETS) return NULL;
    NatSocket *s = &r->sock[r->nsock++];
    s->local = (uint16_t)local;
    return s;
}

static uint32_t sum(const uint32_t v[4]) { return v[0] + v[1] + v[2] + v[3]; }

void natcheck_sent(const uint8_t b[16], unsigned local, int ok, uint64_t now) {
    int k = kind_of(b);
    if (k < 0) return;
    plat_lock(&g_lock);
    if (!g_run.first_ms) g_run.first_ms = g_run.last_ms = now ? now : 1;
    if (k) g_run.last_ms = now, g_run.asked = 1;   // kind 0 alone neither makes a check nor keeps one going
    if (ok) g_run.sent[k]++;
    else g_run.send_failed++;
    sock_of(&g_run, local);
    plat_unlock(&g_lock);
}

void natcheck_received(const uint8_t b[16], unsigned local, uint64_t now) {
    (void)now;
    int k = kind_of(b);
    if (k < 0) return;
    plat_lock(&g_lock);
    if (g_run.first_ms) {
        g_run.got[k]++;
        uint16_t port = (uint16_t)(b[6] << 8 | b[7]);
        uint32_t address;
        memcpy(&address, b + 8, 4);
        if (k && port && address) {
            NatSocket *s = sock_of(&g_run, local);
            if (s) {
                if (s->mapped && s->mapped != port) s->moved = 1;
                s->mapped = port;
            }
            if (g_run.address && g_run.address != address) g_run.address_moved = 1;
            g_run.address = address;
        }
    }
    plat_unlock(&g_lock);
}

static void finish(const NatRun *r, int failed) {   // under the lock
    g_done = *r;
    g_done.failed = (uint8_t)failed;
    g_have_done = 1;
}

void natcheck_error(uint64_t now) {
    plat_lock(&g_lock);
    if (g_run.asked) finish(&g_run, 1);
    else if (g_last.asked && now - g_last.last_ms <= NATCHECK_LATE_MS) finish(&g_last, 1);
    memset(&g_run, 0, sizeof g_run);
    memset(&g_last, 0, sizeof g_last);   // a second event of the same failure has nothing to say
    plat_unlock(&g_lock);
}

int natcheck_take(uint64_t now, NatRun *out) {
    plat_lock(&g_lock);
    if (!g_have_done && g_run.first_ms && now - g_run.last_ms >= NATCHECK_QUIET_MS) {
        if (g_run.asked) {
            finish(&g_run, 0);
            g_last = g_run;
        }
        memset(&g_run, 0, sizeof g_run);
    }
    int have = g_have_done;
    if (have) *out = g_done;
    g_have_done = 0;
    plat_unlock(&g_lock);
    return have;
}

int natcheck_unanswered(const NatRun *r) { return r->failed && !sum(r->got); }

static void add(char *out, size_t cap, const char *fmt, ...) {
    size_t n = strlen(out);
    if (n + 1 >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out + n, cap - n, fmt, ap);
    va_end(ap);
}

static void add_kinds(char *out, size_t cap, const uint32_t v[4]) {
    const char *sep = " (";
    for (int k = 0; k < 4; k++) {
        if (!v[k]) continue;
        add(out, cap, "%skind %d x%u", sep, k ? 100 + k : 0, (unsigned)v[k]);
        sep = ", ";
    }
    if (*sep == ',') add(out, cap, ")");
}

void natcheck_text(const NatRun *r, char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    add(out, cap, "%s: %u probes", r->failed ? "failed (2318-0201)" : "over", (unsigned)sum(r->sent));
    add_kinds(out, cap, r->sent);
    add(out, cap, " from %d port%s in %.1f s", r->nsock, r->nsock == 1 ? "" : "s", (double)(r->last_ms - r->first_ms) / 1000.0);
    if (r->send_failed) add(out, cap, ", %u more not sent (socket error)", (unsigned)r->send_failed);
    if (!sum(r->got)) {
        add(out, cap, "; no reply at all");
        return;
    }
    add(out, cap, "; %u replies", (unsigned)sum(r->got));
    add_kinds(out, cap, r->got);
    int mapped = 0, kept = 0, moved = 0;
    for (int i = 0; i < r->nsock; i++) {
        if (!r->sock[i].mapped) continue;
        mapped++;
        moved += r->sock[i].moved;
        kept += !r->sock[i].moved && r->sock[i].mapped == r->sock[i].local;
    }
    if (!mapped) return;
    add(out, cap, " on %d of %d ports; public address %s; public port same as the local one on %d, changed between replies on %d",
        mapped, r->nsock, r->address_moved ? "CHANGED" : "steady", kept, moved);
}
