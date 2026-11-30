// Options > About (work package M11 of docs/native-ui/PHASE3-MOD-ONLINE.md, and the old launcher's Settings > About):
// the mod's name and version, its update card over online/update.c (checking, "You're on the latest version",
// "Version X is available" with "Update and restart", which starts the mod's updater (it runs outside the game) and asks
// the host to quit; "Check now" and the update channel), the license (GPL-3.0-or-later), its creator, the GitHub
// repository, and the details: the mkw-recomp build and the plugin API it runs on, and the account in this profile.
// When a seat server asks for a newer mod than this one (decision D6), the page says so: online play on that server
// is off until the update, offline play is not touched. While an update is known, the start screen's home shows a
// card that opens the Options page; in the game, the first Online Play of a run checks once and a toast says when a
// newer version is out (update_check_once).
#ifndef MKWMP_UI_PAGE_ABOUT_H
#define MKWMP_UI_PAGE_ABOUT_H

// Registers the sidebar entry options/about (order: its place) and starts online/update.c for this host. 1 done.
// Called by mkwmp_ui_pages_register after the Options page exists.
int mkwmp_page_about_register(int order);

#endif
