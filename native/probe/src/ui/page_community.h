// The page "community": the invitation to the official Discord server, a drawer with a banner (the mod's
// assets/community-bg.jpg with assets/community-logo.png over it, drawn in a canvas), the message, Join and Not now.
// Shown by itself once per player: the first time they go online through the game's Online Play after the mod was
// updated (mkwmp_community_invite_once): as a popup on a runtime with MkwUiApi.popup, else as a drawer. It is also
// Mods > MKWMP > Options > Infinity and the overlay's Online > Infinity, each sidebar's first entry. The player's setting MKWMP_COMMUNITY_SETTING
// remembers it was shown.
#ifndef MKWMP_PAGE_COMMUNITY_H
#define MKWMP_PAGE_COMMUNITY_H

#include "ui.h"

#define MKWMP_COMMUNITY_URL "https://discord.gg/8G8DEZ9Ukr"
#define MKWMP_COMMUNITY_SETTING "community_invite"   // "1": the invitation was shown to this player

// Registers the page and reads the setting (on the core's worker). 1 done.
int mkwmp_page_community_register(void);
// The player chose Online Play in the game and went online (page_online.c mkwmp_online_play_clicked, the hook that
// takes the seat): the first time for this player, opens the overlay with the invitation and remembers it. 1 opened.
// Any thread: no file, no wait (the setting is written by the core's worker).
int mkwmp_community_invite_once(void);
// In the game: the runtime's menu_open (plugin API 4). The overlay drops a page a mod asks for while the game has the
// screen, so the invitation first opens the runtime's menu with it, and asks for its pages once the menu is up.
void mkwmp_community_set_menu_open(void (*menu_open)(int open));
// The page "options"'s own build (it adds nothing): Options > Infinity shows once the page is on screen, so the page
// opens on Profile with Infinity above it. UI thread.
void mkwmp_community_options_build(const MkwUiBuilder *b, void *user);
// The same for the page "online" (the overlay's tab): it opens on Status with Infinity above it. UI thread.
void mkwmp_community_online_build(const MkwUiBuilder *b, void *user);

#endif
