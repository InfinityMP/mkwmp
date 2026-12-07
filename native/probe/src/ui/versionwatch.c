// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// "Nextendo doesn't accept this game version": see versionwatch.h.
#include "versionwatch.h"

#include "ui.h"

#include "../log.h"
#include "../plat.h"

#include <stdio.h>

static const struct {
    const char *title, *text;
} kVersionEn = {
    .title = K("nxversion.title", "Nextendo doesn't accept this game version"),
    .text = K("nxversion.text", "Nextendo Network refused Mario Kart World %s (\"game version mismatch\"). "
                                "Play on MKWMP servers (Mods > MKWMP > Options > Servers) until Nextendo accepts this "
                                "version."),
};
MKWMP_STR_TABLE(kVersion, kVersionEn)
#define kVersion (*kVersion_get_())

static int (*g_refused)(void);
static char g_game[16];

static void watch(void *arg) {
    (void)arg;
    for (;;) {
        plat_sleep_ms(1000);
        if (!g_refused()) continue;
        mkwmp_log("nextendo: the server refused game %s (\"game version mismatch\"): the game shows 2321-3072 (toast shown)",
                  g_game);
        char text[400];
        snprintf(text, sizeof text, kVersion.text, g_game);
        if (ui_toast(MKW_UI_TONE_WARN, "nxversion", kVersion.title, text)) return;   // once per run
        mkwmp_log("nextendo: no toast now: in this log only");
    }
}

int versionwatch_start(int (*refused)(void), const char *game_version) {
    static volatile int32_t started;
    if (!refused || plat_xchg(&started, 1)) return 0;
    g_refused = refused;
    snprintf(g_game, sizeof g_game, "%s", game_version ? game_version : "?");
    if (!plat_thread_start(watch, NULL)) {
        mkwmp_log("nextendo: no thread to watch for a refused game version");
        return 0;
    }
    return 1;
}
