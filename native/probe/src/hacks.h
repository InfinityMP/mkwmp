// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// No online play with mkw-recomp's cheating hacks (the user's rule, 2026-11-28). Only what can be used to cheat counts:
// Turbo, Freeze keys, a fixed seed ("Same randomness every time"), an input script, a logic rate other than 60. Unlock
// everything, Skip movies, Straight to, Classic GP / VS stay allowed.
//
// Every runtime: the settings are read with the runtime's cfg_get (g_rt) when the player goes online, then about once a
// second while online. Plugin API 6 also has hacks_lock: locked while online, the runtime neutralises the live hacks
// itself and tells which ones it could not (the boot-only ones); only those count then. A hack that counts refuses
// going online (the probe stays dormant: the game sees no network) or ends the online session; the refusal is logged
// ("hacks: <keys> on: online refused") and shown as a toast where the in-game toasts are drawn.
#ifndef MKWMP_HACKS_H
#define MKWMP_HACKS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// The bits of MkwPluginApi.hacks_lock's mask (mkw_plugin.h: MKW_HACK_*) the mod counts as cheating.
enum {
    HACK_TURBO = 1,
    HACK_FREEZE = 2,
    HACK_INPUT_SCRIPT = 4,
    HACK_SEED = 8,
    HACK_LOGIC_HZ = 32,
    HACKS_BLOCKING = HACK_TURBO | HACK_FREEZE | HACK_INPUT_SCRIPT | HACK_SEED | HACK_LOGIC_HZ,
    // Plugin API 7: a mod's exefs code (.ips, .pchtxt) was built into the game. Not blocking: logged once when going
    // online, for a report (a 30 FPS patch changes how the game paces itself).
    HACK_CODE_MODS = 512,
};

// ---- the parsing (pure)
// The runtime's cfg-bool: "0", "off", "false", "no" (any case) and empty are false; "1", "on", "true", "yes" true; another
// integer is true when it is not 0; anything else false.
int hacks_cfg_bool(const char *value);
// The cheating hacks that are on in these settings (get: an MKW_* key's value, NULL when unset).
unsigned hacks_scan(const char *(*get)(const char *key));
// "Turbo, Freeze keys" (plain words); "MKW_TURBO MKW_FREEZE_KEYS" when keys is set. The length written.
size_t hacks_describe(unsigned mask, int keys, char *out, size_t cap);
// Whether going online (or staying online) is refused. scanned: hacks_scan's mask; locked: 1 when hacks_lock answered,
// with its mask in lock_mask (then only what the runtime could not neutralise counts). The blocking mask (0: allowed).
unsigned hacks_decide(unsigned scanned, int locked, int lock_mask);

// ---- the runtime (backend_plugin.c sets what it has; the winmm build has neither: settings only, no toast)
// lock: MkwPluginApi.hacks_lock (plugin API 6), or NULL. toast: shows a warning toast in the game, or NULL.
void hacks_set_runtime(int (*lock)(int locked), void (*toast)(const char *title, const char *body));
// Native mode (the mod's pages drawn by the runtime, whose own overlay has Settings > Hacks; no launcher strips the
// settings): native 1 makes the refusal say where the player turns the hacks off. report (may be NULL) is told the
// blocking mask at every refusal that differs from the last one, and 0 when going online is allowed again: the Online
// tab's card. Both off by default.
void hacks_set_native(int native, void (*report)(unsigned mask));
// The refusal's words for a mask, as the toast says them ("Turbo is on: online play is off while..."): the launcher's
// way out, or with native the runtime's Settings > Hacks (and a new start of the game for the seed and the logic
// rate, which only apply then). The length written; 0 for no mask. Pure.
size_t hacks_refusal_text(unsigned mask, int native, char *out, size_t cap);
// What would refuse going online now, read from the settings without locking anything: every cheating hack that is
// on; with hacks_lock only the ones the runtime cannot make inert while the game runs (the seed, the logic rate).
unsigned hacks_preview(void);

// The player goes online: locks the runtime's hacks (API 6), then decides. 0: go online; else the blocking mask (the
// lock is released, the refusal logged and shown). Any thread.
unsigned hacks_going_online(void);
// While online, about once a second: the same decision again (nothing is logged while it stays allowed). Non-zero: the
// online session must end (logged and shown once per refusal).
unsigned hacks_watch(void);
// The player left online (or was made to): the runtime's hacks are unlocked.
void hacks_offline(void);

#ifdef __cplusplus
}
#endif

#endif
