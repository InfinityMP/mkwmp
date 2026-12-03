// "Your PC can't keep up": whether the game runs slower than real time in an online race, from the runtime's game
// clock (plugin API 7: MkwPluginApi.game_clock). The game time moves in 60 Hz ticks at each present; when frames miss
// their interval the race itself slows down (slow motion), which the other players see as this player lagging.
//
// Pure: fed about once a second with the clock's two readings and whether a race is running; it says when to warn.
//   - only while racing: the first PACE_SKIP_S seconds of a race are not judged (the course's intro, the countdown,
//     the loading hitches at the start);
//   - the speed is measured over the last PACE_WINDOW_S seconds (game seconds per real second); a reading that comes
//     late (the watcher's thread was held: a gap over PACE_GAP_S) starts the window again;
//   - below PACE_SLOW for PACE_HOLD_S seconds in a row: warn, once per race, and not again for PACE_QUIET_S seconds.
#ifndef MKWMP_PACE_H
#define MKWMP_PACE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PACE_SLOW 0.98        // game seconds per real second below which the race runs slow
#define PACE_FAST 1.05        // above this something speeds the game up (not judged: hacks.h refuses it online)
enum {
    PACE_SKIP_S = 10,         // a race's first seconds
    PACE_WINDOW_S = 5,        // the measuring window
    PACE_HOLD_S = 10,         // slow for this long: warn
    PACE_GAP_S = 3,           // readings further apart than this start the window again
    PACE_QUIET_S = 300,       // no second warning for this long
    PACE_RING = PACE_WINDOW_S + 1,
};

typedef struct Pace {
    uint64_t ticks[PACE_RING], ns[PACE_RING];
    int n, head;              // readings in the ring (at most PACE_RING), the next slot
    uint64_t race_ns;         // when this race was first seen (0: not racing)
    uint64_t slow_ns;         // since when it runs slow (0: it does not)
    uint64_t warned_ns;       // the last warning (0: none yet)
    int warned_race;          // this race was warned about
    double speed;             // the last measure (0: none)
    double worst;             // the slowest measure of this race (0: none)
} Pace;

void pace_reset(Pace *p);
// One reading: ticks and ns as game_clock gives them, racing 1 while a race runs. 1: warn now (p->speed is the
// speed it was at; p->worst this race's slowest).
int pace_feed(Pace *p, uint64_t ticks, uint64_t ns, int racing);

#ifdef __cplusplus
}
#endif

#endif
