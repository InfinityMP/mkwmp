// Options > Anti-cheat: the switch of the real-time cheat checks (achook.c: every race player's item uses and kart
// speeds read during an online race, flags into Current Lobby), marked Experimental. On by default. Stored in the mod's
// settings as anticheat_realtime ("0" off, anything else or nothing: on), the same file the game reads at its start
// (backend_plugin.c); in the game the switch also takes effect at once through the hook below.
#ifndef MKWMP_UI_PAGE_ANTICHEAT_H
#define MKWMP_UI_PAGE_ANTICHEAT_H

#define MKWMP_ANTICHEAT_SETTING "anticheat_realtime"

// Registers the entry options/anticheat at order. 1 done.
int mkwmp_page_anticheat_register(int order);
// What the switch does besides storing the setting (the game: achook.c's ac_set_enabled), on the runtime's UI thread
// when the player flips it. NULL: nothing (the start screen, the tests). Kept for the process's life.
void mkwmp_page_anticheat_on_change(void (*fn)(int on));
// 1 unless the value of the setting turns it off ("0"). NULL or "": on.
int mkwmp_anticheat_setting_on(const char *value);

#endif
