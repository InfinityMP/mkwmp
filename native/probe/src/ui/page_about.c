// Options > About: see page_about.h. A build copies online/update.c's view and formats text; the check and the
// updater's start are jobs and calls of that file, never of a build's own.
#include "page_about.h"

#include "page_community.h"
#include "ui.h"

#include "../online/core.h"
#include "../online/update.h"

#include <stdio.h>
#include <string.h>

#define REPO_URL "https://github.com/InfinityMP/MKWRecompMP"
#define CREATOR "Alexandre (anarqz)"

// English, one table for the page (the menu language comes from strings.h).
static const struct {
    const char *title, *what, *version, *checking, *latest, *latest_text, *dev, *available, *available_text, *whats_new,
        *install, *install_now, *live_text, *live_text_open, *installed, *installed_text, *installed_reopen, *no_package, *no_updater, *started, *started_text, *check, *channel, *channel_desc, *stable, *alpha,
        *required, *required_text, *home, *home_text, *in_game, *license, *gpl, *creator, *not_affiliated, *links, *github,
        *github_desc, *details, *runtime, *plugin_api, *running_game, *running_start, *account, *account_desc,
        *account_on, *reading, *not_set_up, *toast_title, *toast_text;
} kAboutEn = {
    .title = K("about.title", "About"),
    .what = K("about.what", "The MKWRecompMP mod: online play for MKW in mkw-recomp, on Nextendo Network or on a community MKWRecompMP server, "
                            "with friends, voice and camera."),
    .version = K("updates.version", "MKWRecompMP %s"),
    .checking = K("updates.checking", "Looking for a newer version..."),
    .latest = K("about.latest", "You're on the latest version"),
    .latest_text = K("about.latest_text", "MKWRecompMP %s is the newest version."),
    .dev = K("updates.dev", "This is a development build. It is not compared with the releases."),
    .available = K("about.available", "Version %s is available"),
    .available_text = K("updates.available_text", "You have %s."),
    .whats_new = K("updates.whats_new", "What is new"),
    .install = K("updates.install", "Update and restart"),
    .install_now = K("updates.install_now", "Update"),
    .live_text = K("updates.live_text", "Downloading, checking and installing the update. mkw-recomp then closes and opens again by itself."),
    .live_text_open = K("updates.live_text_open", "Downloading, checking and installing the update. The game stays open meanwhile."),
    .installed = K("updates.installed", "MKWRecompMP %s is installed"),
    .installed_text = K("updates.installed_text", "Press Play: the game starts with the new version."),
    .installed_reopen = K("updates.installed_reopen", "Close the game and start it again to use the new version."),
    .no_package = K("updates.no_package", "This release has no package the mod can install by itself. Update MKWRecompMP the way you installed it."),
    .no_updater = K("updates.no_updater", "The mod's updater is not in its folder. Install MKWRecompMP again to update."),
    .started = K("updates.started", "Updating to MKWRecompMP %s"),
    .started_text = K("updates.started_text", "Close the game now. The update is checked and installed once the game is closed, then the game starts again."),
    .check = K("updates.check", "Check now"),
    .channel = K("updates.channel", "Update channel"),
    .channel_desc = K("updates.channel_desc", "Stable: finished versions. Alpha: test versions too (release candidates)."),
    .stable = K("updates.stable", "Stable"),
    .alpha = K("updates.alpha", "Alpha"),
    .required = K("updates.required", "Update needed to play online"),
    .required_text = K("updates.required_text", "%s lets MKWRecompMP %s or newer play online; you have %s. You can still play offline."),
    .home = K("updates.home", "MKWRecompMP update"),
    .home_text = K("about.home_text", "Version %s is out. Open Mods > MKWRecompMP > Options > About."),
    .in_game = K("updates.in_game", "The update is installed after the game is closed."),
    .license = K("about.license", "License"),
    .gpl = K("about.gpl", "Free software under the GNU General Public License, version 3 or later (GPL-3.0-or-later): you may use, study, "
                          "share and change it under that license. It comes with no warranty."),
    .creator = K("about.creator", "Created by %s and contributors."),
    .not_affiliated = K("about.not_affiliated", "A fan project, not affiliated with or endorsed by the makers of the game. It contains none of the game's files."),
    .links = K("about.links", "Links"),
    .github = K("about.github", "MKWRecompMP on GitHub"),
    .github_desc = K("about.github_desc", "Opens the project's page in your browser: the source code, the releases and their notes, and where to report a problem."),
    .details = K("about.details", "Details"),
    .runtime = K("about.runtime", "Runs on mkw-recomp %s (\"ui\" extension, version %u)."),
    .plugin_api = K("about.plugin_api", "Plugin API version %u."),
    .running_game = K("about.running_game", "Running in the game."),
    .running_start = K("about.running_start", "Running in the start screen."),
    .account = K("about.account", "Account in this profile"),
    .account_desc = K("about.account_desc", "Reads the mod's settings again."),
    .account_on = K("about.account_on", "%s on %s"),
    .reading = K("about.reading", "Reading..."),
    .not_set_up = K("about.not_set_up", "Not set up"),
    .toast_title = K("about.toast_title", "MKWRecompMP update available"),
    .toast_text = K("about.toast_text", "A new update for MKWRecompMP (version %s) is available. Update it in the mod's options: Mods > MKWRecompMP > Options > About."),
};
MKWMP_STR_TABLE(kAbout, kAboutEn)
#define kAbout (*kAbout_get_())

static int g_home;   // the home card is registered

// The --live update's texts. Windows: the start screen closes and opens again by itself, and Play loads the new mod.
// Elsewhere the updater installs while the game stays open, in the game and in the start screen alike, and the new
// version runs from the game's next start (online/update.c update_install).
#ifdef _WIN32
#define LIVE_TEXT kAbout.live_text
#define INSTALLED_TEXT kAbout.installed_text
#else
#define LIVE_TEXT kAbout.live_text_open
#define INSTALLED_TEXT kAbout.installed_reopen
#endif

// online/update.c changed (any thread): the page builds again; the start screen's card comes or goes.
static void on_change(void) {
    UpdateView v;
    update_view(&v);
    int want = v.state == UPDATE_AVAILABLE && mkwmp_ui_host() == MKW_UI_HOST_LAUNCHER;
    if (want) {
        char text[200];
        snprintf(text, sizeof text, kAbout.home_text, v.latest);
        g_home = ui_home((MkwUiHomeItem){.kind = MKW_UI_HOME_CARD, .id = "update", UI_TITLE(kAboutEn.home), .subtitle = text,
                                         .icon = ui_icon("download"), .order = 90,
                                         .tone = v.online_blocked ? MKW_UI_TONE_WARN : MKW_UI_TONE_INFO, .page = "options"});
    } else if (g_home) {
        ui_remove(MKW_UI_HOME_ITEM, "update");
        g_home = 0;
    }
    static int told;   // the --live install ended well: said once, wherever the player is in the start screen
    if (v.state == UPDATE_INSTALLED && !told) {
        char title[120];
        snprintf(title, sizeof title, kAbout.installed, v.latest);
        told = ui_toast(MKW_UI_TONE_OK, "mod-updated", title, INSTALLED_TEXT);
    }
    ui_invalidate();
}

// The game's one check (update_check_once) found a newer version: said once, over whatever the player looks at; pressed
// (once the overlay is open), it opens the mod's options.
static void on_found(const char *latest) {
    char text[256];
    snprintf(text, sizeof text, kAbout.toast_text, latest);
    ui_toast_page(MKW_UI_TONE_INFO, "mod-update", kAbout.toast_title, text, "options", 12.0f);
}

// The update card and what goes with it: the state of the last check, Update and restart, Check now, the channel.
static void build_update(const MkwUiBuilder *b, const UpdateView *v) {
    char line[400];
    MkwUiIcon download = ui_icon("download"), shield = ui_icon("shield");
    if (v->online_blocked) {
        snprintf(line, sizeof line, kAbout.required_text, v->min_server, v->min_version, v->current);
        b->card(b, "upd.required", kAbout.required, line, &shield, MKW_UI_TONE_ERROR);
    }
    switch (v->state) {
    case UPDATE_DEV: b->text(b, MKW_UI_TONE_DIM, kAbout.dev); break;
    case UPDATE_CURRENT:
        snprintf(line, sizeof line, kAbout.latest_text, v->current);
        b->card(b, "upd.current", kAbout.latest, line, &download, MKW_UI_TONE_OK);
        break;
    case UPDATE_FAILED: b->text(b, MKW_UI_TONE_WARN, v->error); break;
    case UPDATE_STARTED:
        snprintf(line, sizeof line, kAbout.started, v->latest);
        b->card(b, "upd.started", line, v->live ? LIVE_TEXT : kAbout.started_text, &download, MKW_UI_TONE_INFO);
        break;
    case UPDATE_INSTALLED:
        snprintf(line, sizeof line, kAbout.installed, v->latest);
        b->card(b, "upd.installed", line, INSTALLED_TEXT, &download, MKW_UI_TONE_OK);
        break;
    case UPDATE_AVAILABLE: {
        char title[120];
        snprintf(title, sizeof title, kAbout.available, v->latest);
        snprintf(line, sizeof line, kAbout.available_text, v->current);
        b->card(b, "upd.available", title, line, &download, MKW_UI_TONE_INFO);
        if (v->error[0]) b->text(b, MKW_UI_TONE_WARN, v->error);
        if (v->can_install) {
#ifdef _WIN32
            if (b->host == MKW_UI_HOST_GAME) b->text(b, MKW_UI_TONE_DIM, kAbout.in_game);
            const char *label = kAbout.install;   // the start screen closes and opens again too (update_set_restart)
#else
            const char *label = kAbout.install_now;   // installed while the game stays open (LIVE_TEXT)
#endif
            if (b->button(b, "upd.install", label, MKW_UI_BUTTON_PRIMARY)) update_install();
        } else {
            b->text(b, MKW_UI_TONE_DIM, v->has_package ? kAbout.no_updater : kAbout.no_package);
        }
        if (v->notes[0]) {
            b->section(b, kAbout.whats_new);
            b->text(b, MKW_UI_TONE_NORMAL, v->notes);
        }
        break;
    }
    default: break;
    }
    if (v->checking) b->busy(b, kAbout.checking);
    if (v->state == UPDATE_DEV || v->state == UPDATE_STARTED || v->state == UPDATE_INSTALLED) return;
    if (v->checking) b->disabled(b, 1);
    if (b->button(b, "upd.check", kAbout.check, MKW_UI_BUTTON_NORMAL) && !v->checking) update_check();
    const char *names[2] = {kAbout.stable, kAbout.alpha};
    int channel = v->alpha;
    if (b->row_choice(b, "upd.channel", kAbout.channel, kAbout.channel_desc, names, 2, &channel) && !v->checking) update_set_alpha(channel == 1);
    if (v->checking) b->disabled(b, 0);
}

static void build_about(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    UpdateView v;
    update_view(&v);
    OnlineSnapshot s;
    online_core_snapshot(&s);
    char line[400], title[120];
    MkwUiIcon info = ui_icon("info");

    b->section(b, kAbout.title);
    snprintf(title, sizeof title, kAbout.version, mkwmp_ui_version());
    b->card(b, "about.mod", title, kAbout.what, &info, MKW_UI_TONE_NORMAL);
    b->text(b, MKW_UI_TONE_DIM, TR("about.infinitymp", "MKWRecompMP is part of InfinityMP, an initiative that brings online play to games "
                                                       "through mods."));
    build_update(b, &v);

    b->section(b, kAbout.license);
    b->text(b, MKW_UI_TONE_NORMAL, kAbout.gpl);
    snprintf(line, sizeof line, kAbout.creator, CREATOR);
    b->text(b, MKW_UI_TONE_NORMAL, line);
    b->text(b, MKW_UI_TONE_DIM, kAbout.not_affiliated);

    b->section(b, kAbout.links);
    if (b->row_action(b, "about.github", kAbout.github, "github.com/InfinityMP/MKWRecompMP", kAbout.github_desc)) ui_open_url(REPO_URL);
    if (b->row_action(b, "about.discord", TR("community.title", "MKWRecompMP on Discord"), "discord.gg/8G8DEZ9Ukr", NULL))
        ui_open_url(MKWMP_COMMUNITY_URL);

    b->section(b, kAbout.details);
    snprintf(line, sizeof line, kAbout.runtime, mkwmp_ui_port_version()[0] ? mkwmp_ui_port_version() : "?", (unsigned)mkwmp_ui_ext_version());
    b->text(b, MKW_UI_TONE_DIM, line);
    if (mkwmp_ui_plugin_api()) {
        snprintf(line, sizeof line, kAbout.plugin_api, (unsigned)mkwmp_ui_plugin_api());
        b->text(b, MKW_UI_TONE_DIM, line);
    }
    b->text(b, MKW_UI_TONE_DIM, b->host == MKW_UI_HOST_GAME ? kAbout.running_game : kAbout.running_start);
    // the account the settings hold (read by the core's worker; the row asks it to read again)
    if (!s.account_read) snprintf(line, sizeof line, "%s", kAbout.reading);
    else if (!s.name[0] || !s.has_pin) snprintf(line, sizeof line, "%s", kAbout.not_set_up);
    else if (s.server[0]) snprintf(line, sizeof line, kAbout.account_on, s.name, s.server);
    else snprintf(line, sizeof line, "%s", s.name);
    if (b->row_action(b, "about.account", kAbout.account, line, kAbout.account_desc)) online_core_reload();
}

int mkwmp_page_about_register(int order) {
    g_home = 0;
    update_on_change(on_change);
    update_on_found(on_found);
    update_set_restart(mkwmp_ui_host() == MKW_UI_HOST_LAUNCHER);
    int ok = ui_nav((MkwUiNavItem){.page = "options", .id = "about", UI_LABEL(kAboutEn.title), .icon = ui_icon("info"),
                                   .order = order, .build = build_about});
    update_start(mkwmp_ui_version(), mkwmp_ui_mod_dir(),
                 mkwmp_ui_host() == MKW_UI_HOST_GAME ? ONLINE_HOST_GAME : ONLINE_HOST_START_SCREEN);
    on_change();   // what the kept answer says
    return ok;
}
