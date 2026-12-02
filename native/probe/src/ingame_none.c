// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// ingame.h without the in-game overlay, for the built-in build (build_builtin.py): the overlay draws the MKWMP
// launcher's toasts and page, and there is no launcher beside a console; its C++ and its fonts (#embed) are left out.
// Every call answers INGAME_NONE's way, as after a fault: nothing is drawn, the callers take their other path.
#include "ingame.h"

int ingame_install(const IngameHost *host) {
    if (host && host->log) host->log("ingame: no in-game overlay in this build (built in): nothing is drawn");
    return INGAME_NONE;
}
int ingame_tier(void) { return INGAME_NONE; }
int ingame_page_toggle(const char *by) { (void)by; return 0; }
int ingame_page_open(void) { return 0; }
int ingame_text_entry(const char *title, int min_len, int max_len, int digits_only, char *out, size_t cap) {
    (void)title, (void)min_len, (void)max_len, (void)digits_only, (void)out, (void)cap;
    return -1;
}
int ingame_toast(const char *kind, const char *title, const char *body) {
    (void)kind, (void)title, (void)body;
    return 0;
}
