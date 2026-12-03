// The start-up shared by both loaders: dllmain.c (winmm.dll proxy, COFF backend) and backend_plugin.c (mkw-recomp's
// plugin API). Each loader fills g_rt its own way between the two calls; everything else is here, so they cannot drift.
#ifndef MKWMP_PROBE_H
#define MKWMP_PROBE_H

// The session log (mkwmp.log in plat_home_path's folder), the version line, then <that folder>/mkwmp.env applied
// over the process environment. First thing a loader does (a plugin sets plat_set_home before).
void probe_log_start(void);

// g_rt is filled: register the probe's overrides (npln_register, which checks g_rt and mkwmp.toml / MKWMP_ENABLE).
// Returns npln_register's result: the override count, 0 inactive, -1 when the runtime does not fit.
int probe_register(void);

// The plugin build, from on_game_loaded (the only time it may hook by address): npln.c's version-specific hooks of
// indirect calls (communication-error skips, the idle-kick guard, BulkGet / Pia / matchmake traces), one
// override_address per target of the game build's row. The COFF build installs them lazily (one dispatch hook).
void npln_address_hooks(void);

// fn() each time the player opens Online Play while the probe is dormant (the game's network request), on the game's
// thread, before the seat or the session is asked for: it must not wait. NULL: none. Set before the game runs.
void npln_on_online_requested(void (*fn)(void));
// Before probe_register: engage (install the dormant overrides) even with nothing set up, when the mod can be set up in
// the game (native mode: its pages in the runtime's overlay). At the player's first Online Play, decide() reads what
// was set up since and sets it up (mkwmp_config_use_direct / _use_nextendo ...): 1 goes on as a start set up from the
// beginning would, 0 keeps the game offline (the runtime's no-network) until a later Online Play. Without a name the
// game's nickname stays the runtime's (the player's profile).
void npln_engage_unconfigured(int (*decide)(void));
// With npln_engage_unconfigured also for a start that was set up: at each Online Play until the game first went online,
// changed() says whether the setup the mod's pages hold now (network, server, account, consent) differs from the one
// decided; 1 has decide() run again on it. The player may switch the network in the game before going online (a
// console has no start screen). On the game's thread, must not wait on the network. NULL: none.
void npln_recheck_at_online(int (*changed)(void));
// fn(active) at each Online Play the player picks (the game's network request; not the boot sign-in), on the game's
// thread, after the probe tried to go online: active 1 when the game is online now (or was already). It must not
// wait. NULL: none. Set before the game runs.
void npln_on_online_click(void (*fn)(int active));
// fn() once, when the game first goes online in this run (the game's thread, at the Online Play that took; called at
// once if that already happened): what the mod only sets up for online play (the crash records). NULL: none.
void npln_on_active(void (*fn)(void));
// Whether a kart ran its racing update since the last call while online (and clears it): a race is running. Needs the
// cheat checks' kart hook (game 1.8.0); 0 without it. Any thread.
int npln_race_seen(void);
#endif
