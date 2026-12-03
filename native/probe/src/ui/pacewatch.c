// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// "Your PC can't keep up": see pacewatch.h.
#include "pacewatch.h"

#include "ui.h"

#include "../log.h"
#include "../pace.h"
#include "../plat.h"

#include <stdio.h>

static const struct {
    const char *title, *text;
} kPaceEn = {
    .title = K("pace.title", "Your PC can't keep up"),
    .text = K("pace.text", "This race ran at %d%% of its normal speed for %d seconds, so it looked like lag to the other "
                           "players. Lower the resolution or the graphics settings in mkw-recomp's Settings, and close "
                           "other programs."),
};
MKWMP_STR_TABLE(kPace, kPaceEn)
#define kPace (*kPace_get_())

static void (*g_clock)(uint64_t *, uint64_t *);
static int (*g_race)(void);

static void watch(void *arg) {
    (void)arg;
    static Pace p;
    pace_reset(&p);
    int was_racing = 0, missed = 0;
    for (;;) {
        plat_sleep_ms(1000);
        uint64_t ticks = 0, ns = 0;
        g_clock(&ticks, &ns);
        // a second without a racing update (a long hitch) does not end the race; two do
        missed = g_race() ? 0 : missed + 1;
        int racing = missed < 2;
        if (!was_racing && missed) racing = 0;
        if (was_racing && !racing && p.worst)   // the race ended: its slowest stretch, for a report
            mkwmp_log("pace: race over: slowest %.2fx of real time over %d s", p.worst, PACE_WINDOW_S);
        was_racing = racing;
        if (!pace_feed(&p, ticks, ns, racing)) continue;
        int pct = (int)(p.speed * 100.0 + 0.5);
        mkwmp_log("pace: the race ran at %.2fx of real time for %d s or more: the PC can't keep up (toast shown)",
                  p.speed, PACE_HOLD_S);
        char text[400];
        snprintf(text, sizeof text, kPace.text, pct, PACE_HOLD_S);
        if (!ui_toast(MKW_UI_TONE_WARN, "pace", kPace.title, text)) mkwmp_log("pace: no toast now: in this log only");
    }
}

int pacewatch_start(void (*clock)(uint64_t *, uint64_t *), int (*race)(void)) {
    static volatile int32_t started;
    if (!clock || !race || plat_xchg(&started, 1)) return 0;
    g_clock = clock;
    g_race = race;
    if (!plat_thread_start(watch, NULL)) {
        mkwmp_log("pace: no thread to watch the game's speed");
        return 0;
    }
    mkwmp_log("pace: the game's speed is watched in online races (warns below %.2fx for %d s)", PACE_SLOW, PACE_HOLD_S);
    return 1;
}
