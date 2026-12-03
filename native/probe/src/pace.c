// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// "Your PC can't keep up": see pace.h.
#include "pace.h"

#include <string.h>

#define S_NS 1000000000ull

void pace_reset(Pace *p) {
    uint64_t warned = p->warned_ns;   // the quiet time outlives a race
    memset(p, 0, sizeof *p);
    p->warned_ns = warned;
}

static void window_restart(Pace *p) {
    p->n = p->head = 0;
    p->slow_ns = 0;
}

int pace_feed(Pace *p, uint64_t ticks, uint64_t ns, int racing) {
    if (!racing) {
        if (p->race_ns) pace_reset(p);
        return 0;
    }
    if (!p->race_ns) p->race_ns = ns ? ns : 1;
    if (p->n) {
        int last = (p->head + PACE_RING - 1) % PACE_RING;
        // the clocks went back (a new run), or the readings are too far apart: measure again from here
        if (ns <= p->ns[last] || ticks < p->ticks[last] || ns - p->ns[last] > (uint64_t)PACE_GAP_S * S_NS)
            window_restart(p);
    }
    p->ticks[p->head] = ticks, p->ns[p->head] = ns;
    p->head = (p->head + 1) % PACE_RING;
    if (p->n < PACE_RING) p->n++;
    if (ns - p->race_ns < (uint64_t)PACE_SKIP_S * S_NS || p->n < PACE_RING) return 0;
    int first = p->head;   // the ring is full: the oldest is where the next goes
    uint64_t dt = ns - p->ns[first], dk = ticks - p->ticks[first];
    if (!dt) return 0;
    p->speed = ((double)dk / 60.0) / ((double)dt / (double)S_NS);
    if (p->speed > PACE_FAST) {   // not this check's business
        p->slow_ns = 0;
        return 0;
    }
    if (!p->worst || p->speed < p->worst) p->worst = p->speed;
    if (p->speed >= PACE_SLOW) {
        p->slow_ns = 0;
        return 0;
    }
    // every measure slow for PACE_HOLD_S: a dip of a few seconds keeps a window slow for less than that
    if (!p->slow_ns) p->slow_ns = ns;
    if (ns - p->slow_ns < (uint64_t)PACE_HOLD_S * S_NS || p->warned_race) return 0;
    if (p->warned_ns && ns - p->warned_ns < (uint64_t)PACE_QUIET_S * S_NS) return 0;
    p->warned_race = 1;
    p->warned_ns = ns;
    return 1;
}
