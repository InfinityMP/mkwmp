// "Your PC can't keep up" (pace.h): a thread of its own reads the runtime's game clock once a second while the game is
// online, and when a race runs slower than real time for long enough it says so with the runtime's toast and a line in
// mkwmp.log (the speed, for a report). Nothing runs offline: started at the first Online Play.
#ifndef MKWMP_UI_PACEWATCH_H
#define MKWMP_UI_PACEWATCH_H

#include <stdint.h>

// clock: MkwPluginApi.game_clock (plugin API 7). race: npln_race_seen. Once; later calls do nothing. 0: not started
// (no clock, no thread).
int pacewatch_start(void (*clock)(uint64_t *game_ticks, uint64_t *mono_ns), int (*race)(void));

#endif
