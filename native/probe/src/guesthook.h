// Hooking guest virtual calls without override slots (research/docs/VOICE-RE.md §5). Every indirect guest call goes
// through the recomp's rt_dispatch, which falls back to a host registry for addresses outside the guest modules
// (g_host; coff.c). We register {fake address, our fn} there (g_rt.host_fn_at) and point a guest vtable slot at the
// fake address; our fn receives the guest Cpu and calls the original with guesthook_original. With the plugin API
// (no g_host) the slot's function itself is overridden (g_rt.override_address), only while the game loads, and the
// hook sees every indirect call of that function, so it checks its object's vtable.
#ifndef MKWMP_GUESTHOOK_H
#define MKWMP_GUESTHOOK_H

#include "rtapi.h"

#include <stdint.h>

enum { GUEST_MAIN_BASE_HI = 0x70 };              // main is loaded at 0x7000000000 (recomp layout.py FIRST_BASE)
#define GUEST_MAIN(off) (0x7000000000ull + (uint64_t)(off))

// Which game build is mapped at 0x7000000000: identified by main's MOD0 offset (main+4) and its GNU build-id note
// (research/docs/GAME-1.8.0-ADDRESSES.md §1, GAME-1.9.0-ADDRESSES.md). Every main+0x... constant of the probe is in the
// build's row of gameaddrs.h: version-specific hooks take it from game_addrs() and stay off without a row. Cached after
// the first known answer.
enum { GAME_OTHER = -1, GAME_UNKNOWN = 0, GAME_100 = 100, GAME_180 = 180, GAME_190 = 190 };   // UNKNOWN = main not mapped yet
int game_build(void);
const char *game_build_name(int build);

// Online in this run: 1 once the player's Online Play took the game online (npln.c's going active; MKWMP_EAGER: from
// the start), and from then on. The runtime takes hooks only while the game loads, so they are all in place from the
// start: until this says 1, each one only passes the call on to the game, as if it were not there (offline play
// runs the game's own code, nothing of the mod's).
int probe_online(void);
void probe_set_online(void);   // npln.c, once

// Returns 1 if hooks can be installed (the runtime routes indirect calls to host functions: g_rt.host_fn_at).
int guesthook_init(void);
// Point slot `slot` of the guest vtable at guest address `vtable` to `fn`. *original receives the slot's old target.
// Returns 1 on success. Idempotent per (vtable, slot).
int guesthook_vtable(uint64_t vtable, int slot, GuestFn fn, uint64_t *original);
// Inside a vtable hook: run the function the slot held, with the registers as they are; returns x0. COFF: a call of
// original. Plugin API: call_original (an indirect call to original would come back to the hook); c->pc must still
// be the hooked address, so call it before any other guest call.
uint64_t guesthook_original(Cpu *c, uint64_t original);
// Call a guest function: up to 6 integer arguments; returns x0. Registers x0..x7 are replaced by the arguments.
uint64_t guest_call(Cpu *c, uint64_t fn, int n, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);

// The guest's address window (mkw-recomp runtime/core/base/host.h RT_ADDRESS_LIMIT). Game code may store only below it:
// from mkw-recomp 0.1.24 every lifted store also sets a page mark at 0x500000000000 + (address >> 12) (cpu/cpu.h
// RT_MARK, always on), and that table covers this window alone, so a store of the game's into host memory (the mod's
// statics, thread locals, heap or C stack) writes its mark into unmapped memory and the game crashes. Anything the mod
// hands the game to write into (an out pointer, errno, a result slot) must be guest memory: guest_scratch below, or
// the game's own.
#define GUEST_ADDRESS_LIMIT (1ull << 39)

// Scratch memory the game may write into, on the calling guest thread's own stack: n bytes (16-byte aligned) below
// its sp, which is lowered so guest calls made meanwhile keep below it. Only inside an override running on that
// thread, before the override reads any stack argument (arg_x from 8 on reads relative to sp); guest_scratch_end
// gives sp back, and must run before the override returns.
static inline void *guest_scratch(Cpu *c, size_t n, uint64_t *saved_sp) {
    *saved_sp = c->sp;
    c->sp = (c->sp - (uint64_t)n) & ~15ull;
    return (void *)(uintptr_t)c->sp;
}
static inline void guest_scratch_end(Cpu *c, uint64_t saved_sp) { c->sp = saved_sp; }

#endif
