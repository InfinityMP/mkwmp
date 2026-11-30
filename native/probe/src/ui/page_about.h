// Options > Updates, beside About (work package M11 of docs/native-ui/PHASE3-MOD-ONLINE.md): the descriptors over
// online/update.c. The running version, whether a newer one is out with its notes, "Check now", the update channel,
// and "Update and restart", which starts the mod's updater (it runs outside the game) and asks the host to quit.
// When a seat server asks for a newer mod than this one (decision D6), the page says so: online play on that server
// is off until the update, offline play is not touched. While an update is known, the start screen's home shows a
// card that opens the Options page.
#ifndef MKWMP_UI_PAGE_ABOUT_H
#define MKWMP_UI_PAGE_ABOUT_H

// Registers the sidebar entry options/updates (order: its place, after About) and starts online/update.c for this
// host. 1 done. Called by mkwmp_ui_pages_register after the Options page exists.
int mkwmp_page_about_register(int order);

#endif
