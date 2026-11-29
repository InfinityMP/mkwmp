// Options > Nextendo and the page "blocked" (ui/page_nextendo.c; work package M8 of
// docs/native-ui/PHASE3-MOD-ONLINE.md).
#ifndef MKWMP_PAGE_NEXTENDO_H
#define MKWMP_PAGE_NEXTENDO_H

// Registers the sidebar entry "options/nextendo" (at `order` among the Options entries) and the page "blocked",
// hands the account's notices to the runtime's toasts and starts the account's service (online/nextendo_auth.h) on
// the running online core. Called by mkwmp_ui_pages_register, after the page "options" is there.
void mkwmp_page_nextendo_register(int order);

#endif
