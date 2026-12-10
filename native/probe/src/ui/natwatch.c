// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// "No answer to the network check": see natwatch.h.
#include "natwatch.h"

#include "ui.h"

#include "../log.h"
#include "../natcheck.h"
#include "../plat.h"

#include <stdio.h>

static const struct {
    const char *title, *text, *text_nx;
} kNatEn = {
    .title = K("natcheck.title", "No answer to the network check"),
    // (a toast's text is cut at 255 bytes, mkw_ui.h: short enough in every language)
    .text = K("natcheck.text", "The game left online play (2318-0201): no reply on UDP port %d. Check your VPN, firewall "
                               "and router."),
    .text_nx = K("natcheck.text_nx", "The game left online play (2318-0201): no reply from Nextendo Network (UDP). Check your "
                                     "VPN, firewall and router."),
};
MKWMP_STR_TABLE(kNat, kNatEn)
#define kNat (*kNat_get_())

static int g_toasts;
static int (*g_nextendo)(void);

static void watch(void *arg) {
    (void)arg;
    int told = 0;
    for (;;) {
        plat_sleep_ms(500);
        NatRun r;
        if (!natcheck_take(plat_ms(), &r)) continue;
        char line[480];
        natcheck_text(&r, line, sizeof line);
        mkwmp_log("nat check: %s", line);
        if (!g_toasts || told || !natcheck_unanswered(&r)) continue;
        char text[300];
        if (g_nextendo && g_nextendo()) snprintf(text, sizeof text, "%s", kNat.text_nx);
        else snprintf(text, sizeof text, kNat.text, NATCHECK_PORT);
        told = ui_toast(MKW_UI_TONE_WARN, "natcheck", kNat.title, text);   // not shown now: at the next failure
        mkwmp_log("nat check: %s", told ? "toast shown" : "no toast now: in this log only");
    }
}

int natwatch_start(int toasts, int (*nextendo)(void)) {
    static volatile int32_t started;
    if (plat_xchg(&started, 1)) return 0;
    g_toasts = toasts;
    g_nextendo = nextendo;
    if (!plat_thread_start(watch, NULL)) {
        mkwmp_log("nat check: no thread to watch it");
        return 0;
    }
    return 1;
}
