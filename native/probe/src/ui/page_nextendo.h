// Options > Nextendo and the page "blocked" (ui/page_nextendo.c; work package M8 of
// docs/native-ui/PHASE3-MOD-ONLINE.md).
#ifndef MKWMP_PAGE_NEXTENDO_H
#define MKWMP_PAGE_NEXTENDO_H

#include "../mkw_ui.h"

// Registers the page "blocked" (no sidebar entry of its own any more: the provider "Nextendo" on Options > Servers
// shows mkwmp_nextendo_content), hands the account's notices to the runtime's toasts and starts the account's
// service (online/nextendo_auth.h) on the running online core. Called by mkwmp_ui_pages_register, after the page
// "options" is there. `order` is unused.
void mkwmp_page_nextendo_register(int order);
// The Nextendo account's rows (sign in or out, status, show-online, friend code, lobby count, blocked players), for
// the build of Options > Servers while the provider is Nextendo. The provider row itself is the caller's.
void mkwmp_nextendo_content(const MkwUiBuilder *b);

#endif
