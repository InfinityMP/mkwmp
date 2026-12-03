// The cheat checks of online races, the game side (anticheat.h has the rules): what every race player's kart does,
// read from guest memory, and the flags sent to the launcher as POST /local/v1/race/flag (LAUNCHER_API.md "Cheat
// checks"; research ANTICHEAT-ITEMS-SPEED-1.8.0.md).
//
//   - Item uses: one vtable-slot hook on the vehicle component's event handler (Vehicle_ItemUse, every kart). Kart
//     positions and boost state: read after each kart controller's racing update (npln.c's kart_dispatch hook calls
//     ac_kart). In Debug mode (MKWMP_TRACE_EDGES=1, the launcher's Settings > Support > Debug mode) also the item
//     owner's events (obtains), and a per-race trace in mkwmp.log.
//   - Read only: nothing is written to the game's memory, nothing is drawn, the game never waits (try-locks).
//   - A race player is named by the lobby member it is (rosterhook.h's roster: race player -> net index -> station ->
//     member); a flag on this PC's own player, a CPU, or a player not in the roster is logged only, never sent.
//   - Games 1.8.0 and 1.9.0 only (gameaddrs.h ac_*; every address and offset guarded); any other build: off, said once.
//     MKWMP_NO_ANTICHEAT=1 turns it off.
//   - Neither a uid nor a name is ever logged: race player indexes and counts only.
#ifndef MKWMP_ACHOOK_H
#define MKWMP_ACHOOK_H

#include "gameaddrs.h"

#include <stdint.h>

// Hook the item-use handler (and in Debug mode the item owner's) of the build; NULL: the build has none (logged once).
// 1 installed. Call once the game's code is loaded, while hooks can still go in, before the kart hooks.
int ac_install(const struct game_addrs *a);
// 1 when installed: npln.c then hooks kart_dispatch / kart_racing and calls ac_kart after each.
int ac_active(void);
// After a kart controller's update: x0 as the call had it (the state entry, or the controller when racing_pc).
void ac_kart(uint64_t x0, int racing_pc);
// npln.c: the player went online (1) or left (0). Offline the hooks only pass the calls on: no kart is read, so an
// offline race (Time Trials, Grand Prix) costs the game nothing more than the calls themselves.
void ac_set_online(int on);
// The player's switch, Options > Anti-cheat > "Real-time anti-cheat" (the setting anticheat_realtime; on unless it is
// "0"): off, the hooks only pass the calls on, as offline, at once and for the rest of the run until it is on again (a
// race running then ends by the gap rule and the next one is read from its start). Any thread. On by default.
void ac_set_enabled(int on);
int ac_enabled(void);

// Native mode (no launcher; docs/native-ui/PHASE3-MOD-ONLINE.md section 4.7): each flag goes to sink, in the process,
// instead of the launcher's POST /local/v1/race/flag, from the same worker thread (never the game's). The strings
// are the worker's: copy what is kept. Set before the hooks go in; NULL: the launcher again.
typedef struct AcFlagOut {
    const char *uid, *name;      // the lobby member the race player is
    const char *rule;            // "I3"
    int high;                    // HIGH (else LOW)
    int item;                    // item rules: the kind; 0 otherwise
    const char *item_name;       // "Lightning"; "" otherwise
    int count, limit, seconds;
    double speed, bound;
    unsigned frame;              // race frame
    const char *detail;          // English
    const char *race;            // the match key, or "local-N"
} AcFlagOut;
typedef void (*AcSink)(const AcFlagOut *flag);
void ac_set_sink(AcSink sink);

#endif
