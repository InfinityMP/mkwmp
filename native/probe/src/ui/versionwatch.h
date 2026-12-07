// "Nextendo doesn't accept this game version" (issues #36, #44): Nextendo Network refuses a game version with
// grpc-status 9 "game version mismatch" (grpctrace_version_refused): 1.9.0 since 2026-12-03, 1.8.0 too since about
// 2026-12-07. The game only shows 2321-3072; the toast names the running version. A thread of
// its own polls the flag once a second while the game is online and says why with the runtime's toast, once per run.
// Nothing runs offline: started at the first Online Play.
#ifndef MKWMP_UI_VERSIONWATCH_H
#define MKWMP_UI_VERSIONWATCH_H

// refused: grpctrace_version_refused. game_version: the running game's display version ("1.9.0"; NULL: "?"). Once;
// later calls do nothing. 0: not started.
int versionwatch_start(int (*refused)(void), const char *game_version);

#endif
