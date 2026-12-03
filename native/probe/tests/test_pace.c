// pace.c: "Your PC can't keep up" from the game clock (plugin API 7): a race at full speed says nothing, one slower
// than 0.98x for 10 s says it once, the race's start is not judged, a late reading starts the window again, the quiet
// time between two warnings, nothing outside a race.
//
//   $zig = "C:\Users\alcmo\tools\zig-x86_64-windows-0.15.2\zig.exe"
//   & $zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra -Werror -o scratch\test_pace.exe `
//       native\probe\tests\test_pace.c native\probe\src\pace.c
//   scratch\test_pace.exe
#undef NDEBUG   // -O2 defines it: the checks are asserts
#include "../src/pace.h"

#include <assert.h>
#include <stdio.h>

#define S 1000000000ull

static uint64_t g_ticks, g_ns;

// n seconds read once a second at speed (game seconds per real second); the warnings in them
static int run(Pace *p, int n, double speed, int racing) {
    int warned = 0;
    for (int i = 0; i < n; i++) {
        g_ns += S;
        g_ticks += (uint64_t)(60.0 * speed + 0.5);
        warned += pace_feed(p, g_ticks, g_ns, racing);
    }
    return warned;
}

int main(void) {
    Pace p;
    pace_reset(&p);
    g_ns = 5 * S;

    // full speed (60 ticks a second): nothing, for minutes
    assert(run(&p, 300, 1.0, 1) == 0 && p.speed > 0.99 && p.speed < 1.01);
    // 0.99x is within the margin
    assert(run(&p, 60, 0.99, 1) == 0);
    printf("full speed and 0.99x: no warning\n");

    // a new race at 0.90x from its start: its first 10 s are not judged, then 5 s fill the window, then 10 s of slow
    run(&p, 3, 1.0, 0);
    int at = -1;
    for (int i = 0; i < 40 && at < 0; i++)
        if (run(&p, 1, 0.90, 1)) at = i + 1;
    assert(at >= PACE_SKIP_S + PACE_HOLD_S - 1 && at <= PACE_SKIP_S + PACE_WINDOW_S + PACE_HOLD_S + 1);
    assert(p.speed > 0.88 && p.speed < 0.92);
    printf("0.90x from a race's start: warned after %d s (%.2fx)\n", at, p.speed);
    // once per race
    assert(run(&p, 60, 0.90, 1) == 0);

    // the next race, slow again, within the quiet time: nothing
    run(&p, 2, 1.0, 0);
    assert(run(&p, 60, 0.85, 1) == 0);
    // after the quiet time, in another race: again
    run(&p, PACE_QUIET_S, 1.0, 0);
    assert(run(&p, 40, 0.85, 1) == 1);
    printf("once per race, not again within %d s\n", PACE_QUIET_S);

    // short dips (a few seconds slow, then full speed) never add up to a warning
    run(&p, PACE_QUIET_S, 1.0, 0);
    run(&p, 20, 1.0, 1);
    for (int k = 0; k < 10; k++) {
        assert(run(&p, 4, 0.80, 1) == 0);
        assert(run(&p, 6, 1.0, 1) == 0);
    }
    printf("short dips: no warning\n");

    // a reading late by more than PACE_GAP_S (the watcher was held): the window starts again, no measure across it
    g_ns += 10 * S;
    g_ticks += 60;   // 10 s real, 1 s of game: no slow measure may come of it
    assert(pace_feed(&p, g_ticks, g_ns, 1) == 0 && p.slow_ns == 0);
    assert(run(&p, 30, 1.0, 1) == 0);
    printf("a late reading: the window starts again\n");

    // above 1.05x (a turbo): not this check's business
    assert(run(&p, 60, 2.0, 1) == 0);

    // outside a race nothing is judged, however slow
    run(&p, 2, 1.0, 0);
    assert(run(&p, 120, 0.5, 0) == 0 && p.speed == 0);
    printf("test_pace: OK\n");
    return 0;
}
