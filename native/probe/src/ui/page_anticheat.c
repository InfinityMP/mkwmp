// Options > Anti-cheat: see page_anticheat.h. The setting is read and written on the core's worker (the settings are
// the host's); the build shows what it last read.
#include "page_anticheat.h"

#include "ui.h"

#include "../online/core.h"
#include "../plat.h"

#include <stdio.h>
#include <string.h>

static const struct {
    const char *title, *realtime, *experimental, *desc;
} kAntiCheatEn = {
    .title = K("anticheat.title", "Anti-cheat"),
    .realtime = K("anticheat.realtime", "Real-time anti-cheat"),
    .experimental = K("anticheat.experimental", "Experimental"),
    .desc = K("anticheat.desc", "Watches every racer's item uses and kart speed during online races, and marks in Current Lobby a player "
                                "who does what the game does not allow. It only reads: nothing in the game is changed. Enabling might "
                                "slightly affect performance."),
};
MKWMP_STR_TABLE(kAntiCheat, kAntiCheatEn)
#define kAntiCheat (*kAntiCheat_get_())

static int32_t g_on = 1, g_read;
static void (*g_hook)(int on);

int mkwmp_anticheat_setting_on(const char *value) { return !value || strcmp(value, "0") != 0; }
void mkwmp_page_anticheat_on_change(void (*fn)(int on)) { g_hook = fn; }

static void job_read(void *arg) {
    (void)arg;
    char v[8] = "";
    online_core_setting_get(MKWMP_ANTICHEAT_SETTING, v, sizeof v);
    plat_store(&g_on, mkwmp_anticheat_setting_on(v));
    plat_store(&g_read, 1);
    ui_invalidate();
}

static void job_write(void *arg) { online_core_setting_set(MKWMP_ANTICHEAT_SETTING, arg ? "1" : "0"); }

static void build(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    if (b->opened) online_core_post(job_read, NULL);
    b->section(b, kAntiCheat.title);
    if (!plat_load(&g_read)) {
        b->busy(b, TR("about.reading", "Reading..."));
        return;
    }
    // the runtime's toggle row has no tag: "Experimental" goes into the label; the explanation is the line under it,
    // always shown (not only in the description pane of the focused row)
    char label[160];
    snprintf(label, sizeof label, "%s (%s)", kAntiCheat.realtime, kAntiCheat.experimental);
    int on = plat_load(&g_on) != 0;
    if (b->row_toggle(b, "ac.realtime", label, NULL, &on)) {
        plat_store(&g_on, on != 0);
        online_core_post(job_write, (void *)(uintptr_t)(on != 0));
        void (*hook)(int) = g_hook;
        if (hook) hook(on != 0);
    }
    b->text(b, MKW_UI_TONE_DIM, kAntiCheat.desc);
}

int mkwmp_page_anticheat_register(int order) {
    plat_store(&g_read, 0);
    plat_store(&g_on, 1);
    return ui_nav((MkwUiNavItem){.page = "options", .id = "anticheat", UI_LABEL(kAntiCheatEn.title), .icon = ui_icon("shield"),
                                 .order = order, .build = build});
}
