// Update detection and Options > About with its update card (work package M11 of docs/native-ui/PHASE3-MOD-ONLINE.md):
// online/update.c and ui/page_about.c against the fake "ui" extension (fake_ui.h) and a fake release list on
// 127.0.0.1 (tests/fake_release.py serve: its address is the first argument, an empty folder the second). Never
// GitHub, never a real server; the updater is never started (a hook takes its command line).
//
//   python native/probe/build_plugin.py --test-ui        (also part of --test on Linux)
//
//   - the version order (the launcher's SemVer rules) and the tags a release may have;
//   - a development build asks nothing; a release's version asks by itself only in the start screen of an installed
//     mod, at most every six hours (the kept answer), never from the game;
//   - which release wins: the highest stable one, release candidates on the alpha channel only, never a draft, a
//     flagged pre-release, another suffix, or a tag that is no version;
//   - the page per state, the home card, the notes (this version's section only);
//   - "Update and restart": the updater's command line, the quit asked of the host, a start that fails;
//   - a release without the mod's package, a mod without its updater, a list that cannot be read;
//   - decision D6: a server's minModVersion refuses online play for an older mod, and only then;
//   - the game's one check when Online Play opens (update_check_once): a toast that opens the options, once per run.
#undef NDEBUG
#include "fake_ui.h"

#include "../src/online/core.h"
#include "../src/online/nextendo_auth.h"
#include "../src/online/nx_json.h"
#include "../src/online/update.h"
#include "../src/plat.h"
#include "../src/plat_http.h"
#include "../src/ui/page_whatsnew.h"
#include "../src/ui/ui.h"
#include "../src/updater/upd_semver.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define UPDATER_FILE "mkwmp-updater.exe"
#define RUNTIME_EXE "mkw.exe"
#define SEP "\\"
#else
#define UPDATER_FILE "mkwmp-updater.sh"
#define RUNTIME_EXE "mkw"
#define SEP "/"
#endif
// The text that ends every refusal or failure of the updater: the way by hand, for the release found (1.1.0 here)
#define BY_HAND "Install it by hand: download mkwmp-mod-1.1.0.zip from github.com/InfinityMP/MKWRecompMP/releases and import it in the Mods page."

static char g_text[16384], g_base[128], g_mod[700], g_data[700], g_game[700];
#ifdef _WIN32
#define START_INSTALL "Update and restart"   // the start screen closes and opens again too
#else
#define START_INSTALL "Update"
#endif
static char g_exe[900], g_args[500];
#ifdef _WIN32
static int g_closes;   // the start screen's window was asked to close
static LRESULT CALLBACK start_screen(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_CLOSE) return g_closes++, 0;
    return DefWindowProcW(w, msg, wp, lp);
}
#endif
static int g_spawns, g_spawn_ok = 1, g_quits;

static int fake_spawn(const char *exe, const char *args) {
    g_spawns++;
    snprintf(g_exe, sizeof g_exe, "%s", exe);
    snprintf(g_args, sizeof g_args, "%s", args);
    return g_spawn_ok;
}
static void fake_quit(void) { g_quits++; }

static int hits(void) {
    char url[200], body[200];
    int64_t n = -1;
    snprintf(url, sizeof url, "%s/hits", g_base);
    PlatHttpResult r = plat_http("GET", url, NULL, NULL, body, sizeof body, 10000);
    assert(r.status == 200 && nxj_int(nxj_get(nxj_value(body), "hits"), &n));
    return (int)n;
}

static void api(const char *scenario) {
    char url[200];
    snprintf(url, sizeof url, "%s/%s", g_base, scenario);
    update_set_api(url);
}

static void start(uint32_t host, const char *version) {
    fake_ui_reset(host, g_mod);
    assert(mkwmp_ui_start(fake_ui_api(), version));
    // the update card is About's: there is no entry Updates of its own any more
    assert(!fake_ui_has(MKW_UI_NAV_ITEM, "options/updates") && fake_ui_has(MKW_UI_NAV_ITEM, "options/about"));
}

static UpdateView settled(void) {   // the view once no check runs
    UpdateView v;
    for (uint64_t until = plat_ms() + 30000;; plat_sleep_ms(2)) {
        update_view(&v);
        if (!v.checking) return v;
        assert(plat_ms() < until);
    }
}

static const char *page(void) {
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/about", 0, g_text, sizeof g_text) > 0);
    return g_text;
}
static int has(const char *line) { return strstr(page(), line) != NULL; }
// About from its top to the section License: the mod's card and the update card with what goes with it
static const char *update_part(void) {
    page();
    char *license = strstr(g_text, "section \"License\"\n");
    assert(license);
    *license = 0;
    return g_text;
}
#define ABOUT_HEAD(version) "section \"About\"\ncard about.mod \"MKWRecompMP " version "\" \"The MKWRecompMP mod: online play for MKW in mkw-recomp, on " \
                            "Nextendo Network or on a community MKWRecompMP server, with friends, voice and camera.\" icon=info normal\n" \
                            "text dim \"MKWRecompMP is part of InfinityMP, an initiative that brings online play to games through mods.\"\n"
// The registrations hold line (want 1) or do not (want 0), now or within a moment: the home card is registered by
// the thread that finished the check, just after the view changed.
static int registered(const char *line, int want) {
    for (int i = 0; i < 2000; i++, plat_sleep_ms(2)) {
        fake_ui_dump(g_text, sizeof g_text);
        if ((strstr(g_text, line) != NULL) == want) return 1;
    }
    return 0;
}

static void put(const char *name, const char *text) {
    char path[900];
    snprintf(path, sizeof path, "%s" SEP "%s", g_mod, name);
    if (text) assert(plat_write_private(path, text, strlen(text)));
    else assert(plat_remove(path));
}

static void semver(void) {
    UpdSemVer a, b;
    static const char *const bad[] = {"", "1", "1.2", "1.2.3.4", "01.2.3", "1.02.3", "1.2.3-", "1.2.3-rc..1", "1.2.3-01", "v1.2.3", "1.2.x",
                                      "1.2.3 ", "1.2.3-rc 1", "1.2.3+", "1234567890.1.1"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) assert(!upd_semver_parse(bad[i], &a));
    assert(upd_semver_parse("1.2.3", &a) && a.major == 1 && a.minor == 2 && a.patch == 3 && !a.pre[0]);
    assert(upd_semver_parse("1.5.1-rc.2+build.7", &a) && !strcmp(a.pre, "rc.2") && upd_semver_is_rc(&a));
    assert(upd_semver_parse("0.1.20-mkwmp.1", &a) && !upd_semver_is_rc(&a));
    // ascending, each older than the next (semver.org, section 11)
    static const char *const order[] = {"0.9.9",      "1.0.0-alpha", "1.0.0-alpha.1", "1.0.0-alpha.beta", "1.0.0-beta", "1.0.0-beta.2",
                                        "1.0.0-beta.11", "1.0.0-rc.1", "1.0.0-rc.2",    "1.0.0-rc.10",      "1.0.0",      "1.0.1",
                                        "1.1.0",      "1.10.0",      "2.0.0"};
    for (size_t i = 0; i + 1 < sizeof order / sizeof order[0]; i++) {
        assert(upd_semver_parse(order[i], &a) && upd_semver_parse(order[i + 1], &b));
        assert(upd_semver_cmp(&a, &b) < 0 && upd_semver_cmp(&b, &a) > 0 && upd_semver_cmp(&a, &a) == 0);
        assert(upd_semver_older(order[i], order[i + 1]) && !upd_semver_older(order[i + 1], order[i]));
    }
    assert(!upd_semver_older("dev", "1.0.0") && !upd_semver_older("1.0.0", "dev") && !upd_semver_older("1.0.0", "1.0.0+x"));
    for (int i = 0; i < 3; i++) {
        static const char *const rc[] = {"1.0.0-rc1", "1.0.0-rc.1.fix", "1.0.0-beta.1"};
        assert(upd_semver_parse(rc[i], &a) && !upd_semver_is_rc(&a));
    }
    char text[UPD_SEMVER_TEXT];
    assert(upd_tag_version("v1.5.0", &a, text) && !strcmp(text, "1.5.0"));
    assert(upd_tag_version("v1.5.1-rc.1", &a, text) && upd_tag_version("alpha-v1.5.1-rc.1", &a, text) && !strcmp(text, "1.5.1-rc.1"));
    assert(!upd_tag_version("alpha-v1.5.1", &a, text) && !upd_tag_version("1.5.0", &a, text) && !upd_tag_version("nightly", &a, text) &&
           !upd_tag_version("v1.5.0 --source x", &a, text) && !upd_tag_version("alpha-v1.5.1-beta.1", &a, text));
    printf("versions: what parses, the semver order, release candidates, the tags of a release\n");
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 3 || strncmp(argv[1], "http://127.0.0.1:", 17)) {
        fprintf(stderr, "usage: test_update http://127.0.0.1:<port of tests/fake_release.py serve> <an empty folder>\n");
        return 2;
    }
    snprintf(g_base, sizeof g_base, "%s", argv[1]);
    // laid out as an install: <game>/mods/mkwmp, the game's executable in <game> (the updater's game is two above)
    snprintf(g_game, sizeof g_game, "%s" SEP "game", argv[2]);
    snprintf(g_mod, sizeof g_mod, "%s" SEP "mods" SEP "mkwmp", g_game);
    snprintf(g_data, sizeof g_data, "%s" SEP "data", argv[2]);
    assert(plat_mkdirs(g_mod));
    char game_exe[900];
    snprintf(game_exe, sizeof game_exe, "%s" SEP RUNTIME_EXE, g_game);
    assert(plat_write_private(game_exe, "the game", 8));
    nextendo_auth_set_origin("http://127.0.0.1:9");   // never the real provider
    nextendo_auth_set_data_dir(g_data);
    update_set_data_dir(g_data);
    update_set_spawn(fake_spawn);
    update_set_quit(fake_quit);
    fake_ui_with_open_url(1);   // About's repository row: the runtime opens it (never a browser here)
    api("newer");
    UpdateView v;
    char line[600];
    semver();

    // ---- a development build: nothing is asked, nothing can be
    int asked = hits();
    put("mod.json", "{\"version\": \"dev\"}");
    put(UPDATER_FILE, "the updater");
    start(MKW_UI_HOST_LAUNCHER, "dev");
    v = settled();
    assert(v.state == UPDATE_DEV && !update_check() && !update_install());
    assert(!strcmp(update_part(), ABOUT_HEAD("dev") "text dim \"This is a development build. It is not compared with the releases.\"\n"));
    assert(fake_ui_close() == 1 && hits() == asked);
    // a release's version in a folder that is no installed mod (a test's, a build tree): not by itself
    put("mod.json", NULL);
    start(MKW_UI_HOST_LAUNCHER, "1.0.0");
    v = settled();
    assert(v.state == UPDATE_NONE && hits() == asked);
    assert(!strcmp(update_part(), ABOUT_HEAD("1.0.0") "button upd.check \"Check now\" normal\n"
                                  "row_choice upd.channel \"Update channel\" 0 [Stable|Alpha]\n"));
    assert(fake_ui_close() == 1);
    // a pre-release that is no release candidate ("1.7.0-test") is a build tree's too
    put("mod.json", "{\"version\": \"1.0.0\"}");
    start(MKW_UI_HOST_LAUNCHER, "1.7.0-test");
    assert(settled().state == UPDATE_NONE && hits() == asked);
    assert(fake_ui_close() == 1);
    printf("no check by itself: a development build, a folder that is no installed mod, a version no release has\n");

    // ---- the start screen of an installed release asks by itself
    start(MKW_UI_HOST_LAUNCHER, "1.0.0");
    v = settled();
    assert(hits() == asked + 1);
    assert(v.state == UPDATE_AVAILABLE && !strcmp(v.latest, "1.1.0") && !strcmp(v.tag, "v1.1.0") && v.has_package && v.can_install && !v.alpha);
    assert(!strcmp(v.notes, "## What is new\n- Faster friends list\n- A fix for \"quotes\" and \\ slashes"));   // not the older versions below the rule
    assert(has("card upd.available \"Version 1.1.0 is available\" \"You have 1.0.0.\" icon=download info\n") && has("section \"What is new\"\n") &&
           has("Faster friends list") && !has("old notes") && has("button upd.install \"" START_INSTALL "\" primary\n") &&
           has("button upd.check \"Check now\" normal\n"));
    assert(!strncmp(update_part(), ABOUT_HEAD("1.0.0") "card upd.available \"Version 1.1.0 is available\" \"You have 1.0.0.\" icon=download info\n"
                                   "button upd.install \"" START_INSTALL "\" primary\nsection \"What is new\"\n",
                    strlen(ABOUT_HEAD("1.0.0") "card upd.available \"Version 1.1.0 is available\" \"You have 1.0.0.\" icon=download info\n"
                           "button upd.install \"" START_INSTALL "\" primary\nsection \"What is new\"\n")));
    assert(registered("home update card \"MKWRecompMP update\" \"Version 1.1.0 is out. Open Mods > MKWRecompMP > Options > About.\" icon=download page=options order=90 tone=info\n", 1));
    // the rest of About: the license, its creator, the repository (opened in the player's browser by the runtime)
    assert(has("section \"License\"\ntext normal \"Free software under the GNU General Public License, version 3 or later (GPL-3.0-or-later)") &&
           has("text normal \"Created by Alexandre (anarqz) and contributors.\"\n") &&
           has("section \"Links\"\nrow_action about.github \"MKWRecompMP on GitHub\" \"github.com/InfinityMP/MKWRecompMP\"\n") &&
           has("text dim \"Runs on mkw-recomp 0.2.0-mkwmp (\"ui\" extension, version 1).\"\n"));
    fake_ui_press("about.github");
    page();
    assert(!strcmp(fake_ui_opened_url(), "https://github.com/InfinityMP/MKWRecompMP"));
    assert(fake_ui_close() == 1);
    // the answer is kept: the next start, and the game, ask nothing
    start(MKW_UI_HOST_LAUNCHER, "1.0.0");
    v = settled();
    assert(v.state == UPDATE_AVAILABLE && !strcmp(v.latest, "1.1.0") && v.can_install && hits() == asked + 1);
    assert(!strcmp(v.notes, "## What is new\n- Faster friends list\n- A fix for \"quotes\" and \\ slashes"));
    assert(fake_ui_close() == 1);
    // six hours later: the game still does not ask (it shows what the start screen found), the start screen does
    char path[900];
    static char cache[8192];
    snprintf(path, sizeof path, "%s" SEP "update-check.txt", g_data);
    long n = plat_read_file(path, cache, sizeof cache - 1);
    assert(n > 0 && !strncmp(cache, "checked=", 8));
    cache[n] = 0;
    snprintf(line, sizeof line, "checked=1000%s", strchr(cache, '\n'));
    assert(strlen(line) < sizeof line - 1 && plat_write_private(path, line, strlen(line)));
    start(MKW_UI_HOST_GAME, "1.0.0");
    v = settled();
    assert(v.state == UPDATE_AVAILABLE && hits() == asked + 1);
#ifdef _WIN32
    assert(has("text dim \"The update is installed after the game is closed.\"\n") && has("button upd.install \"Update and restart\""));
#else
    assert(!has("after the game is closed") && has("button upd.install \"Update\""));   // installed while it stays open
#endif
    assert(registered("home update", 0));   // the card is the start screen's
    assert(fake_ui_close() == 1);
    start(MKW_UI_HOST_LAUNCHER, "1.0.0");
    v = settled();
    assert(v.state == UPDATE_AVAILABLE && hits() == asked + 2);
    // a kept answer of another version is not this one's
    assert(fake_ui_close() == 1);
    start(MKW_UI_HOST_GAME, "1.1.0");
    assert(settled().state == UPDATE_NONE && hits() == asked + 2);
    assert(fake_ui_close() == 1);
    printf("the check: by itself in the start screen of an installed release, kept for six hours, never from the game\n");

    // ---- the channel
    start(MKW_UI_HOST_LAUNCHER, "1.0.0");
    settled();
    asked = hits();
    fake_ui_value_int("upd.channel", 1);
    page();
    v = settled();
    assert(v.alpha && v.state == UPDATE_AVAILABLE && !strcmp(v.latest, "1.2.0-rc.1") && !strcmp(v.tag, "alpha-v1.2.0-rc.1") && hits() == asked + 1);
    assert(fake_ui_setting_is("update_channel", "alpha") && has("row_choice upd.channel \"Update channel\" 1 [Stable|Alpha]\n"));
    fake_ui_value_int("upd.channel", 0);
    page();
    v = settled();
    assert(!v.alpha && !strcmp(v.latest, "1.1.0") && fake_ui_setting_is("update_channel", "stable") && hits() == asked + 2);
    // "Check now" always asks
    fake_ui_press("upd.check");
    page();
    v = settled();
    assert(v.state == UPDATE_AVAILABLE && hits() == asked + 3);
    printf("which release: the highest stable one; release candidates on the alpha channel only; Check now\n");

    // ---- Update and restart
    // a mod that is in no mods folder: the updater could do nothing there, so it is not started; the page says why and how
    assert(g_spawns == 0 && g_quits == 0);
    assert(fake_ui_close() == 1);
    char installed[sizeof g_mod], elsewhere[sizeof g_mod + 32];
    snprintf(installed, sizeof installed, "%s", g_mod);
    snprintf(elsewhere, sizeof elsewhere, "%s" SEP ".." SEP ".." SEP "other" SEP "mkwmp", installed);
    assert(plat_mkdirs(elsewhere) && strlen(elsewhere) < sizeof g_mod);
    snprintf(g_mod, sizeof g_mod, "%s", elsewhere);
    put(UPDATER_FILE, "the updater");
    put("mod.json", "{}");
    start(MKW_UI_HOST_GAME, "1.0.0");
    assert(settled().state == UPDATE_AVAILABLE);
    fake_ui_press("upd.install");
    page();
    assert(g_spawns == 0 && g_quits == 0 && settled().state == UPDATE_AVAILABLE);
    assert(has("text warn \"The mod is not in the game's mods folder, so it cannot update itself. " BY_HAND "\"\n") &&
           has("button upd.install"));
    assert(fake_ui_close() == 1);
    snprintf(g_mod, sizeof g_mod, "%s", installed);
    start(MKW_UI_HOST_LAUNCHER, "1.0.0");
    assert(settled().state == UPDATE_AVAILABLE);
    g_spawn_ok = 0;
    fake_ui_press("upd.install");
    page();
    assert(g_spawns == 1 && g_quits == 0);
    assert(has("text warn \"The updater could not be started. Install MKWRecompMP again to repair it.\"\n") && has("button upd.install"));
    g_spawn_ok = 1;
    fake_ui_press("upd.install");
    page();
    snprintf(line, sizeof line, "%s" SEP UPDATER_FILE, g_mod);
#ifndef _WIN32
    // ---- Linux: installed at once while the game stays open (--live), in the start screen and in the game alike: an
    // updater that waited for the game to close was ended with it where Steam started the game. result.txt says how it went.
    {
        char result[1000], work[1000];
        snprintf(work, sizeof work, "%s" SEP ".." SEP ".." SEP ".mkwmp-update", g_mod);
        snprintf(result, sizeof result, "%s" SEP "result.txt", work);
        assert(g_spawns == 2 && g_quits == 0 && !strcmp(g_exe, line) && !strcmp(g_args, "--version 1.1.0 --tag v1.1.0 --live --quiet"));
        update_view(&v);
        assert(v.state == UPDATE_STARTED && v.live && !update_check() && !update_install());
        assert(!strcmp(update_part(), ABOUT_HEAD("1.0.0")
                               "card upd.started \"Updating to MKWRecompMP 1.1.0\" \"Downloading, checking and installing the update. The game "
                               "stays open meanwhile.\" icon=download info\n"));
        const char *ok = "code=0\nversion=1.1.0\nmessage=\n";
        assert(plat_mkdirs(work) && plat_write_private(result, ok, strlen(ok)));
        for (uint64_t until = plat_ms() + 10000; plat_ms() < until; plat_sleep_ms(20)) {
            update_view(&v);
            if (v.state != UPDATE_STARTED) break;
        }
        assert(v.state == UPDATE_INSTALLED && g_quits == 0);
        assert(has("card upd.installed \"MKWRecompMP 1.1.0 is installed\" \"Close the game and start it again to use the new version.\" "
                   "icon=download ok\n") && !has("upd.check"));
        assert(registered("toast mod-updated ok \"MKWRecompMP 1.1.0 is installed\"", 1));
        assert(fake_ui_close() == 1);
        // in the game, with the player's own runtime kept: the same, and the game is not closed
        plat_remove(result);
        start(MKW_UI_HOST_GAME, "1.0.0");
        fake_ui_setting("update_keep_runtime", "1");
        assert(settled().state == UPDATE_AVAILABLE && update_install() && !strcmp(g_args, "--version 1.1.0 --tag v1.1.0 --live --quiet --keep-runtime"));
        const char *bad = "code=2\nversion=1.1.0\nmessage=The update's signature is not MKWRecompMP's. Nothing was changed.\n";
        assert(plat_write_private(result, bad, strlen(bad)));
        for (uint64_t until = plat_ms() + 10000; plat_ms() < until; plat_sleep_ms(20)) {
            update_view(&v);
            if (v.state != UPDATE_STARTED) break;
        }
        assert(v.state == UPDATE_AVAILABLE && !strcmp(v.error, "The update's signature is not MKWRecompMP's. Nothing was changed. " BY_HAND));
        assert(g_spawns == 3 && g_quits == 0);
        fake_ui_setting("update_keep_runtime", "0");
        assert(fake_ui_close() == 1);
        plat_remove(result);
        printf("Update on Linux: installed at once while the game stays open (--live), its outcome read back, nothing closed\n");
    }
#else
    assert(g_spawns == 2 && g_quits == 1 && !strcmp(g_exe, line));
    snprintf(line, sizeof line, "--version 1.1.0 --tag v1.1.0 --wait-pid %lu --restart", plat_process_id());
    assert(!strcmp(g_args, line));
    update_view(&v);
    assert(v.state == UPDATE_STARTED && !update_check() && !update_install());
    assert(!strcmp(update_part(), ABOUT_HEAD("1.0.0")
                           "card upd.started \"Updating to MKWRecompMP 1.1.0\" \"Close the game now. The update is checked and installed once the "
                           "game is closed, then the game starts again.\" icon=download info\n"));
    fake_ui_press("upd.install");
    page();
    assert(g_spawns == 2);
    assert(fake_ui_close() == 1);
    // the player keeps their own runtime
    start(MKW_UI_HOST_LAUNCHER, "1.0.0");
    fake_ui_setting("update_keep_runtime", "1");
    assert(settled().state == UPDATE_AVAILABLE && update_install() && strstr(g_args, " --restart --keep-runtime") && g_quits == 2);
    assert(fake_ui_close() == 1);
#endif
    printf("Update and restart: the updater's command line, the quit asked of the host, a start that fails\n");

#ifdef _WIN32
    // ---- the start screen, which cannot quit: the updater installs at once (--live), its result.txt says how it went
    update_set_quit(NULL);
    char result[1000], work[1000];
    snprintf(work, sizeof work, "%s" SEP ".." SEP ".." SEP ".mkwmp-update", g_mod);
    snprintf(result, sizeof result, "%s" SEP "result.txt", work);
    assert(plat_mkdirs(work));
    assert(plat_write_private(result, "code=0\nversion=0.9.0\nmessage=\n", 30));   // an older run's: removed first
    start(MKW_UI_HOST_LAUNCHER, "1.0.0");
    fake_ui_setting("update_keep_runtime", "0");
    assert(settled().state == UPDATE_AVAILABLE);
    fake_ui_press("upd.install");
    page();
    assert(g_spawns == 4 && g_quits == 2 && !strcmp(g_args, "--version 1.1.0 --tag v1.1.0 --live --quiet"));
    update_view(&v);
    assert(v.state == UPDATE_STARTED && v.live && !update_install());
    page();
    assert(has("card upd.started \"Updating to MKWRecompMP 1.1.0\" \"Downloading, checking and installing the update. mkw-recomp "
               "then closes and opens again by itself.\" icon=download info\n"));
    const char *ok = "code=0\nversion=1.1.0\nmessage=\n";
    assert(plat_write_private(result, ok, strlen(ok)));
    for (uint64_t until = plat_ms() + 10000; plat_ms() < until; plat_sleep_ms(20)) {
        update_view(&v);
        if (v.state != UPDATE_STARTED) break;
    }
    assert(v.state == UPDATE_INSTALLED);
    page();
    assert(has("card upd.installed \"MKWRecompMP 1.1.0 is installed\" \"Press Play: the game starts with the new version.\" icon=download ok\n") &&
           !has("upd.check"));
    assert(registered("toast mod-updated ok \"MKWRecompMP 1.1.0 is installed\"", 1));
    assert(fake_ui_close() == 1);
    // a failed one: back to Update, with the updater's words
    start(MKW_UI_HOST_LAUNCHER, "1.0.0");
    assert(settled().state == UPDATE_AVAILABLE);
    fake_ui_press("upd.install");
    page();
    const char *bad = "code=2\nversion=1.1.0\nmessage=The update's signature is not MKWRecompMP's. Nothing was changed.\n";
    assert(plat_write_private(result, bad, strlen(bad)));
    for (uint64_t until = plat_ms() + 10000; plat_ms() < until; plat_sleep_ms(20)) {
        update_view(&v);
        if (v.state != UPDATE_STARTED) break;
    }
    assert(v.state == UPDATE_AVAILABLE && !strcmp(v.error, "The update's signature is not MKWRecompMP's. Nothing was changed. " BY_HAND));
    page();
    assert(has("text warn \"The update's signature is not MKWRecompMP's. Nothing was changed. " BY_HAND "\"\n") && has("button upd.install"));
    assert(fake_ui_close() == 1);
    plat_remove(result);
    // an updater that could not use the game's folder answers in the mod's own (updater-result.txt)
    start(MKW_UI_HOST_LAUNCHER, "1.0.0");
    assert(settled().state == UPDATE_AVAILABLE);
    fake_ui_press("upd.install");
    page();
    const char *fallback = "code=6\nversion=1.1.0\nmessage=The update could not be written into the game's folder.\n";
    put("updater-result.txt", fallback);
    for (uint64_t until = plat_ms() + 10000; plat_ms() < until; plat_sleep_ms(20)) {
        update_view(&v);
        if (v.state != UPDATE_STARTED) break;
    }
    assert(v.state == UPDATE_AVAILABLE && !strcmp(v.error, "The update could not be written into the game's folder. " BY_HAND));
    assert(fake_ui_close() == 1);
    put("updater-result.txt", NULL);
    // ... and with the start screen's window there, it is closed and the updater waits to start it again; a window that
    // stays gets the "installed" card after all
    WNDCLASSW wc = {.lpfnWndProc = start_screen, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"SDL_app"};
    assert(RegisterClassW(&wc));
    HWND window = CreateWindowW(L"SDL_app", L"start screen", WS_OVERLAPPEDWINDOW | WS_VISIBLE, -3000, -3000, 200, 100, NULL, NULL, wc.hInstance, NULL);
    assert(window);
    start(MKW_UI_HOST_LAUNCHER, "1.0.0");
    assert(settled().state == UPDATE_AVAILABLE);
    page();
    assert(has("button upd.install \"Update and restart\""));
    int before = g_spawns;
    fake_ui_press("upd.install");
    page();
    assert(g_spawns == before + 1 && !g_closes);
    assert(plat_write_private(result, ok, strlen(ok)));
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until; plat_sleep_ms(20)) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        update_view(&v);
        if (v.state != UPDATE_STARTED) break;
    }
    char want[160];
    snprintf(want, sizeof want, "--relaunch --wait-pid %lu --wait-seconds 60 --quiet", plat_process_id());
    assert(g_closes == 1 && g_spawns == before + 2 && !strcmp(g_args, want) && v.state == UPDATE_INSTALLED);
    DestroyWindow(window);
    assert(fake_ui_close() == 1);
    plat_remove(result);
    g_spawns -= 2;
    update_set_quit(fake_quit);
    g_spawns -= 3;   // the counts below are of the installs above
    printf("Update in the start screen: installed at once (--live), its outcome read back, nothing to close\n");
#endif

    // ---- nothing newer; a release without the mod's package; a mod without its updater; lists that cannot be read
    api("current");
    start(MKW_UI_HOST_LAUNCHER, "1.0.0");
    update_check();
    v = settled();
    assert(v.state == UPDATE_CURRENT && !v.latest[0] && !update_install());
    assert(!strcmp(update_part(), ABOUT_HEAD("1.0.0") "card upd.current \"You're on the latest version\" \"MKWRecompMP 1.0.0 is the newest version.\" "
                                  "icon=download ok\nbutton upd.check \"Check now\" normal\nrow_choice upd.channel \"Update channel\" 0 [Stable|Alpha]\n"));
    assert(registered("home update", 0));
    api("nopackage");
    update_check();
    v = settled();
    assert(v.state == UPDATE_AVAILABLE && !strcmp(v.latest, "1.3.0") && !v.has_package && !v.can_install && !update_install());
    assert(!has("upd.install") && has("text dim \"This release has no package the mod can install by itself. Update MKWRecompMP the way you installed it.\"\n"));
    api("newer");
    put(UPDATER_FILE, NULL);
    update_check();
    v = settled();
    assert(v.state == UPDATE_AVAILABLE && !strcmp(v.latest, "1.1.0") && v.has_package && !v.can_install && !update_install());
    assert(!has("upd.install") && has("text dim \"The mod's updater is not in its folder. Install MKWRecompMP again to update.\"\n"));
    put(UPDATER_FILE, "the updater");
    // a list that cannot be read leaves what was found, and says so
    api("broken");
    update_check();
    v = settled();
    assert(v.state == UPDATE_AVAILABLE && has("text warn \"The release list could not be read (HTTP 500). Try again later.\"\n"));
    assert(fake_ui_close() == 1);
    start(MKW_UI_HOST_LAUNCHER, "1.1.0");   // nothing found before
    update_check();
    v = settled();
    assert(v.state == UPDATE_FAILED && has("text warn \"The release list could not be read (HTTP 500). Try again later.\"\n") && has("button upd.check"));
    api("garbage");
    update_check();
    assert(settled().state == UPDATE_FAILED && has("text warn \"The release list could not be understood.\"\n"));
    update_set_api("http://127.0.0.1:9");
    update_check();
    assert(settled().state == UPDATE_FAILED && has("text warn \"The release list could not be reached. Check the connection and try again.\"\n"));
    api("newer");
    update_check();
    assert(settled().state == UPDATE_CURRENT);   // 1.1.0 runs: 1.2.0-rc.1 and the others are not for the stable channel
    assert(g_spawns == 3);
    printf("nothing newer, no package, no updater, a list that cannot be read (HTTP 500, not a list, no connection)\n");

    // ---- D6: a server's minModVersion
    char why[400] = "", server[200];
    assert(!update_online_refusal(why, sizeof why));
    snprintf(server, sizeof server, "%s/min/2.0.0", g_base);
    assert(update_online_gate(server, why, sizeof why) == 1);
    assert(!strcmp(why, "This server lets MKWRecompMP 2.0.0 or newer play online; you have 1.1.0. Update in Mods > MKWRecompMP > Options > About. "
                        "You can still play offline."));
    update_view(&v);
    assert(v.online_blocked && !strcmp(v.min_version, "2.0.0") && !strcmp(v.min_server, server));
    snprintf(line, sizeof line, "card upd.required \"Update needed to play online\" \"%s lets MKWRecompMP 2.0.0 or newer play online; you have 1.1.0. "
                                "You can still play offline.\" icon=shield error\n", server);
    assert(has(line));
    snprintf(server, sizeof server, "%s/min/1.1.0", g_base);   // exactly this version: let in
    assert(!update_online_gate(server, why, sizeof why) && !has("upd.required"));
    snprintf(server, sizeof server, "%s/min/1.1.1-rc.1", g_base);
    assert(update_online_gate(server, why, sizeof why) == 1);
    assert(update_online_gate("http://127.0.0.1:9", why, sizeof why) == 1);   // no answer says nothing new
    snprintf(server, sizeof server, "%s/min/none", g_base);   // a server without the field asks for nothing
    assert(!update_online_gate(server, why, sizeof why) && !has("upd.required"));
    snprintf(server, sizeof server, "%s/min/soon", g_base);   // nothing this mod can compare: nothing
    assert(!update_online_gate(server, why, sizeof why));
    update_seat_status("a.test", "{\"name\":\"A\",\"minModVersion\":\"3.0.0\"}");
    assert(update_online_refusal(why, sizeof why) && strstr(why, "MKWRecompMP 3.0.0 or newer"));
    assert(fake_ui_close() == 1);
    start(MKW_UI_HOST_GAME, "3.0.0");   // updated: let in
    assert(!update_online_refusal(why, sizeof why));
    assert(fake_ui_close() == 1);
    start(MKW_UI_HOST_GAME, "dev");     // a development build is never refused for its version
    assert(!update_online_refusal(why, sizeof why));
    update_seat_status("a.test", "{\"name\":\"A\"}");
    assert(fake_ui_close() == 1 && online_core_threads() == 0);
    printf("required for online play: an older mod is refused on a server that says so, and only there; offline is not touched\n");

    // ---- the game: Online Play opened, one check for the run, a toast that opens the options when a newer mod is out
    api("newer");
    start(MKW_UI_HOST_GAME, "1.0.0");
    v = settled();
    asked = hits();
    assert(v.state == UPDATE_NONE && fake_ui_count(MKW_UI_TOAST) == 0);   // the game never asks by itself
    assert(update_check_once() == 1);
    v = settled();
    assert(v.state == UPDATE_AVAILABLE && !strcmp(v.latest, "1.1.0") && hits() == asked + 1);
    assert(registered("toast mod-update info \"MKWRecompMP update available\" \"A new update for MKWRecompMP (version 1.1.0) is available. Update it in "
                      "the mod's options: Mods > MKWRecompMP > Options > About.\" page=options\n", 1));
    char opens[64];
    assert(fake_ui_activate(MKW_UI_TOAST, "mod-update", opens, sizeof opens) && !strcmp(opens, "options"));
    assert(ui_remove(MKW_UI_TOAST, "mod-update") == 1);
    // once per run: Online Play opened again asks nothing and says nothing
    assert(update_check_once() == 0);
    plat_sleep_ms(100);
    update_view(&v);
    assert(!v.checking && hits() == asked + 1 && fake_ui_count(MKW_UI_TOAST) == 0);
    // the page's own "Check now" still asks, and tells no toast (that is the run's one check's)
    fake_ui_press("upd.check");
    page();
    v = settled();
    assert(v.state == UPDATE_AVAILABLE && hits() == asked + 2);
    plat_sleep_ms(100);
    assert(fake_ui_count(MKW_UI_TOAST) == 0);
    assert(fake_ui_close() == 1);
    printf("the game: one check when Online Play opens, a toast that opens the options, once per run\n");

    // Options > What's New: CHANGELOG.md cut into releases, newest first, a card's highlights and the notes
    static const char log[] =
        "# MKWRecompMP changelog\r\n\r\nWhat changed.\r\n\r\n"
        "## 1.7.1 \xE2\x80\x94 2026-12-02\r\n\r\n"
        "- **No more freezes online.** The mod wrote `mkwmp.log` on the thread.\r\n"
        "- A plain item. Its second sentence.\r\n"
        "- **Guides** in [docs/MKW-RECOMP.md](https://example.invalid/x).\r\n"
        "```\r\n## not a release\r\n- not an item\r\n```\r\n"
        "## 1.7.0 \xE2\x80\x94 2026-12-01\r\n\r\n- **The mod and the server only.**\r\n"
        "## 0.1\r\nno list\r\n";
    assert(whatsnew_parse(log, sizeof log - 1) == 3);
    assert(!strcmp(whatsnew_version(0), "1.7.1") && !strcmp(whatsnew_date(0), "2026-12-02"));
    assert(!strcmp(whatsnew_card(0), "2026-12-02\n\xE2\x80\xA2 No more freezes online.\n\xE2\x80\xA2 A plain item.\n\xE2\x80\xA2 Guides"));
    assert(strstr(whatsnew_notes(0), "- **No more freezes online.** The mod wrote mkwmp.log on the thread.\n") == whatsnew_notes(0));
    assert(strstr(whatsnew_notes(0), "```\n## not a release\n- not an item\n```") && !strchr(whatsnew_notes(0), '\r'));
    assert(!strcmp(whatsnew_version(1), "1.7.0") && !strcmp(whatsnew_card(1), "2026-12-01\n\xE2\x80\xA2 The mod and the server only."));
    assert(!strcmp(whatsnew_version(2), "0.1") && !whatsnew_date(2)[0] && !strcmp(whatsnew_card(2), "") &&
           !strcmp(whatsnew_notes(2), "no list"));
    assert(!whatsnew_version(3) && whatsnew_parse("", 0) == 0);
    printf("what's new: the changelog's releases, their highlights and notes\n");
    printf("test_update: OK\n");
    return 0;
}
