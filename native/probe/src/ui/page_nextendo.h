// Options > Nextendo and the page "blocked" (ui/page_nextendo.c; work package M8 of
// docs/native-ui/PHASE3-MOD-ONLINE.md).
#ifndef MKWMP_PAGE_NEXTENDO_H
#define MKWMP_PAGE_NEXTENDO_H

#include "../mkw_ui.h"

// Registers the page "blocked" (no sidebar entry of its own any more: Options > Profile shows mkwmp_nextendo_content
// while the provider is Nextendo), hands the account's notices to the runtime's toasts and starts the account's
// service (online/nextendo_auth.h) on the running online core. Called by mkwmp_ui_pages_register, after the page
// "options" is there. `order` is unused.
void mkwmp_page_nextendo_register(int order);
// The Nextendo account's rows (sign in or out, status, show-online, friend code, blocked players), for the build of
// Options > Profile while the provider is Nextendo.
void mkwmp_nextendo_content(const MkwUiBuilder *b);
// The network's state (connected or not, players in lobbies) and a line pointing to Options > Profile, for the build
// of Options > Servers while the provider is Nextendo. The provider row itself is the caller's.
void mkwmp_nextendo_status(const MkwUiBuilder *b);

#endif
