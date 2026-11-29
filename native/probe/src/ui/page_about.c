// Options > Updates: see page_about.h. A build copies online/update.c's view and formats text; the check and the
// updater's start are jobs and calls of that file, never of a build's own.
#include "page_about.h"

#include "ui.h"

#include "../online/core.h"
#include "../online/update.h"

#include <stdio.h>
#include <string.h>

// English, one table for the page (the menu language comes from strings.h).
static const struct {
    const char *title, *version, *checking, *current, *dev, *available, *available_text, *whats_new, *install, *no_package,
        *no_updater, *started, *started_text, *check, *channel, *channel_desc, *stable, *alpha, *required, *required_text,
        *home, *home_text, *in_game;
} kUpdatesEn = {
    .title = K("updates.title", "Updates"),
    .version = K("updates.version", "MKWMP %s"),
    .checking = K("updates.checking", "Looking for a newer version..."),
    .current = K("updates.current", "You have the newest version."),
    .dev = K("updates.dev", "This is a development build. It is not compared with the releases."),
    .available = K("updates.available", "MKWMP %s is out"),
    .available_text = K("updates.available_text", "You have %s."),
    .whats_new = K("updates.whats_new", "What is new"),
    .install = K("updates.install", "Update and restart"),
    .no_package = K("updates.no_package", "This release has no package the mod can install by itself. Update MKWMP the way you installed it."),
    .no_updater = K("updates.no_updater", "The mod's updater is not in its folder. Install MKWMP again to update."),
    .started = K("updates.started", "Updating to MKWMP %s"),
    .started_text = K("updates.started_text", "Close the game now. The update is checked and installed once the game is closed, then the game starts again."),
    .check = K("updates.check", "Check now"),
    .channel = K("updates.channel", "Update channel"),
    .channel_desc = K("updates.channel_desc", "Stable: finished versions. Alpha: test versions too (release candidates)."),
    .stable = K("updates.stable", "Stable"),
    .alpha = K("updates.alpha", "Alpha"),
    .required = K("updates.required", "Update needed to play online"),
    .required_text = K("updates.required_text", "%s lets MKWMP %s or newer play online; you have %s. You can still play offline."),
    .home = K("updates.home", "MKWMP update"),
    .home_text = K("updates.home_text", "Version %s is out. Open Mods > MKWMP > Options > Updates."),
    .in_game = K("updates.in_game", "The update is installed after the game is closed."),
};
MKWMP_STR_TABLE(kUpdates, kUpdatesEn)
#define kUpdates (*kUpdates_get_())

static int g_home;   // the home card is registered

// online/update.c changed (any thread): the page builds again; the start screen's card comes or goes.
static void on_change(void) {
    UpdateView v;
    update_view(&v);
    int want = v.state == UPDATE_AVAILABLE && mkwmp_ui_host() == MKW_UI_HOST_LAUNCHER;
    if (want) {
        char text[200];
        snprintf(text, sizeof text, kUpdates.home_text, v.latest);
        g_home = ui_home((MkwUiHomeItem){.kind = MKW_UI_HOME_CARD, .id = "update", UI_TITLE(kUpdatesEn.home), .subtitle = text,
                                         .icon = ui_icon("download"), .order = 90,
                                         .tone = v.online_blocked ? MKW_UI_TONE_WARN : MKW_UI_TONE_INFO, .page = "options"});
    } else if (g_home) {
        ui_remove(MKW_UI_HOME_ITEM, "update");
        g_home = 0;
    }
    ui_invalidate();
}

static void build_updates(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    UpdateView v;
    update_view(&v);
    char line[400];
    MkwUiIcon download = ui_icon("download"), shield = ui_icon("shield");

    b->section(b, kUpdates.title);
    snprintf(line, sizeof line, kUpdates.version, v.current);
    b->text(b, MKW_UI_TONE_NORMAL, line);
    if (v.online_blocked) {
        snprintf(line, sizeof line, kUpdates.required_text, v.min_server, v.min_version, v.current);
        b->card(b, "upd.required", kUpdates.required, line, &shield, MKW_UI_TONE_ERROR);
    }
    switch (v.state) {
    case UPDATE_DEV: b->text(b, MKW_UI_TONE_DIM, kUpdates.dev); break;
    case UPDATE_CURRENT: b->text(b, MKW_UI_TONE_OK, kUpdates.current); break;
    case UPDATE_FAILED: b->text(b, MKW_UI_TONE_WARN, v.error); break;
    case UPDATE_STARTED:
        snprintf(line, sizeof line, kUpdates.started, v.latest);
        b->card(b, "upd.started", line, kUpdates.started_text, &download, MKW_UI_TONE_INFO);
        break;
    case UPDATE_AVAILABLE: {
        char title[120];
        snprintf(title, sizeof title, kUpdates.available, v.latest);
        snprintf(line, sizeof line, kUpdates.available_text, v.current);
        b->card(b, "upd.available", title, line, &download, MKW_UI_TONE_INFO);
        if (v.notes[0]) {
            b->section(b, kUpdates.whats_new);
            b->text(b, MKW_UI_TONE_NORMAL, v.notes);
        }
        if (v.error[0]) b->text(b, MKW_UI_TONE_WARN, v.error);
        if (v.can_install) {
            if (b->host == MKW_UI_HOST_GAME) b->text(b, MKW_UI_TONE_DIM, kUpdates.in_game);
            if (b->button(b, "upd.install", kUpdates.install, MKW_UI_BUTTON_PRIMARY)) update_install();
        } else {
            b->text(b, MKW_UI_TONE_DIM, v.has_package ? kUpdates.no_updater : kUpdates.no_package);
        }
        break;
    }
    default: break;
    }
    if (v.checking) b->busy(b, kUpdates.checking);
    if (v.state == UPDATE_DEV || v.state == UPDATE_STARTED) return;
    if (v.checking) b->disabled(b, 1);
    if (b->button(b, "upd.check", kUpdates.check, MKW_UI_BUTTON_NORMAL) && !v.checking) update_check();
    const char *names[2] = {kUpdates.stable, kUpdates.alpha};
    int channel = v.alpha;
    if (b->row_choice(b, "upd.channel", kUpdates.channel, kUpdates.channel_desc, names, 2, &channel) && !v.checking) update_set_alpha(channel == 1);
    if (v.checking) b->disabled(b, 0);
}

int mkwmp_page_about_register(int order) {
    g_home = 0;
    update_on_change(on_change);
    int ok = ui_nav((MkwUiNavItem){.page = "options", .id = "updates", UI_LABEL(kUpdatesEn.title), .icon = ui_icon("download"),
                                   .order = order, .build = build_updates});
    update_start(mkwmp_ui_version(), mkwmp_ui_mod_dir(),
                 mkwmp_ui_host() == MKW_UI_HOST_GAME ? ONLINE_HOST_GAME : ONLINE_HOST_START_SCREEN);
    on_change();   // what the kept answer says
    return ok;
}
