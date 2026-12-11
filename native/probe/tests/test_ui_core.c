// The mod's native UI wiring (work package M0 of docs/native-ui/PHASE3-MOD-ONLINE.md): the mode choice, the online
// core (src/online/core.c) and the registrations (src/ui/ui.c, src/ui/pages.c) against the fake "ui" extension
// (fake_ui.h). Runs on the host, Windows or Linux, with no runtime and no game:
//
//   python native/probe/build_plugin.py --test-ui        (also part of --test on Linux)
// or by hand, the first half only:
//   zig cc -Wall -Wextra -Werror -o test_ui_core tests/test_ui_core.c tests/fake_ui.c src/online/core.c src/ui/ui.c
//          src/ui/pages.c src/plat_win.c (or src/plat_posix.c -lpthread -ldl)
//
// First half, the sources linked in (they need nothing else of the mod: no MkwPluginApi, no log, no config):
//   - mode: a runtime whose table ends before `extension` (every released one) is direct and the entry is never
//     read; a runtime without the "ui" extension or with a table that ends too early is direct; a launcher is
//     launcher and the extension is not even asked for; else native;
//   - the core alone: jobs in order on the worker, the state copied, invalidate after a change, 100 starts and stops
//     with no thread left;
//   - the UI: what is registered (Options with its seven entries, the Online tab and its page, the Friends dock item
//     and its page), each page built, an event coming back (the About row asks the worker to read the settings again,
//     the state changes, the runtime is told to build again, the page shows the account), a toast, removal at
//     on_close, a second start, removal after a fault.
// Second half, with a plugin library as the first argument and an empty folder as the second (build_plugin.py gives
// both): the library's own mkw_ui_init as the start screen calls it, with no MkwPluginApi at all.
#undef NDEBUG
#include "fake_ui.h"

#include "../src/online/core.h"
#include "../src/plat.h"
#include "../src/ui/page_community.h"
#include "../src/ui/ui.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static char g_text[8192];

#define EXPECT_TEXT(got, want)                                                                 \
    do {                                                                                       \
        if (strcmp((got), (want))) {                                                           \
            fprintf(stderr, "%s:%d: got\n%s\nwanted\n%s\n", __FILE__, __LINE__, (got), (want)); \
            assert(!"the text differs");                                                       \
        }                                                                                      \
    } while (0)

static const char kRegistered[] =
    "page options sidebar \"MKWRecompMP\"\n"
    "nav options/infinity \"Infinity\" icon=friends order=1 flags=4\n"
    "nav options/profile \"Profile\" icon=user order=10\n"
    "nav options/servers \"Servers\" icon=globe order=20\n"
    "nav options/privacy \"Privacy\" icon=shield order=30\n"
    "nav options/voice \"Voice & Camera\" icon=mic order=40\n"
    "nav options/notifications \"Notifications\" icon=bell order=50\n"
    "nav options/anticheat \"Anti-cheat\" icon=shield order=55\n"
    "nav options/whatsnew \"What's New\" icon=star order=65\n"
    "nav options/support \"Support\" icon=file order=67\n"
    "nav options/about \"About\" icon=info order=70\n"
    "page hidden-servers content \"Hidden servers\"\n"
    "page blocked content \"Blocked Players\"\n"
    "page privacy content \"Privacy Policy\"\n"
    "page whatsnew-notes content \"What's New\"\n"
    "page online sidebar \"Online\"\n"
    "nav online/infinity \"Infinity\" icon=friends order=1 flags=4\n"
    "nav online/status \"Status\" icon=signal order=10\n"
    "nav online/friends \"Friends\" icon=friends order=20\n"
    "nav online/lobby \"Current Lobby\" icon=friends order=30\n"
    "nav online/races \"Previous Races\" icon=flag order=40\n"
    "nav online/voice \"Voice\" icon=mic order=50\n"
    "page community content \"MKWRecompMP on Discord\" drawer icon=friends\n"
    "page friends content \"Friends\" drawer icon=friends\n"
    "page player content \"Player\"\n"
    "page race content \"Race\"\n"
    "page report content \"Report Abuse\"\n"
    "page welcome content \"Welcome to MKWRecompMP\"\n"
    "page camera-test content \"Camera test\"\n"
    "tab online \"Online\" icon=globe page=online order=0\n"
    "home online-setup card \"Set up online play\" \"Pick a network, register or sign in. Offline play works without it.\" icon=globe page=welcome order=-10 tone=warn\n"
    "home friends dock \"Friends\" icon=friends page=friends order=0\n"
    "home friends-y shortcut \"Friends\" icon=friends page=friends order=0 button=y\n";
enum { N_REGISTERED = 33 };

// Waits (at most 5 s) until the core's state says so.
static int wait_state(int (*done)(const OnlineSnapshot *s)) {
    for (uint64_t until = plat_ms() + 5000; plat_ms() < until; plat_sleep_ms(1)) {
        OnlineSnapshot s;
        online_core_snapshot(&s);
        if (done(&s)) return 1;
    }
    return 0;
}
static int account_read(const OnlineSnapshot *s) { return s->account_read; }
static int reloaded_twice(const OnlineSnapshot *s) { return s->reloads >= 2; }

// ---- the mode
static int g_trapped;
static const void *ext_trap(const char *name, uint32_t version) {
    (void)name, (void)version;
    g_trapped++;
    return fake_ui_api();
}
static const void *ext_none(const char *name, uint32_t version) {
    (void)name, (void)version;
    g_trapped++;
    return NULL;
}
static MkwUiApi g_cut;
static const void *ext_cut(const char *name, uint32_t version) {
    (void)name, (void)version;
    return &g_cut;
}

static void test_mode(void) {
    fake_ui_reset(MKW_UI_HOST_GAME, NULL);
    const MkwUiApi *ui = fake_ui_api();

    // every released runtime: the table ends with hacks_lock. Whatever lies behind it is not read.
    MkwPluginApi old = {.size = (uint32_t)offsetof(MkwPluginApi, extension), .version = 6, .extension = ext_trap};
    assert(mkwmp_mode_game(0, &old, &ui) == MKWMP_MODE_DIRECT && !ui && !g_trapped);
    assert(mkw_ui_get(&old) == NULL && mkw_ui_get(NULL) == NULL && !g_trapped);
    // the entry is there and NULL, or the runtime has no "ui" extension
    MkwPluginApi none = {.size = sizeof none, .version = 6};
    assert(mkwmp_mode_game(0, &none, &ui) == MKWMP_MODE_DIRECT && !ui);
    none.extension = ext_none;
    assert(mkwmp_mode_game(0, &none, &ui) == MKWMP_MODE_DIRECT && !ui && g_trapped == 1);
    // a "ui" table that ends before on_close: not usable
    g_cut = *fake_ui_api();
    g_cut.size = (uint32_t)offsetof(MkwUiApi, on_close);
    MkwPluginApi cut = {.size = sizeof cut, .version = 6, .extension = ext_cut};
    assert(!mkwmp_ui_table_ok(&g_cut) && mkwmp_mode_game(0, &cut, &ui) == MKWMP_MODE_DIRECT && !ui);
    assert(mkwmp_mode_start_screen(0, &g_cut) == MKWMP_MODE_NONE && mkwmp_mode_start_screen(0, NULL) == MKWMP_MODE_NONE);
    assert(!mkwmp_ui_start(&g_cut, "x") && !mkwmp_ui_running());

    // the extension is there: native, with its table
    MkwPluginApi now = {.size = sizeof now, .version = 6, .extension = fake_ui_extension};
    assert(mkwmp_mode_game(0, &now, &ui) == MKWMP_MODE_NATIVE && ui == fake_ui_api() && fake_ui_extension_calls() == 1);
    // a launcher in charge: its mode on any runtime, and the extension is not asked for
    assert(mkwmp_mode_game(1, &now, &ui) == MKWMP_MODE_LAUNCHER && !ui && fake_ui_extension_calls() == 1);
    assert(mkwmp_mode_game(1, &old, &ui) == MKWMP_MODE_LAUNCHER && !ui && g_trapped == 1);
    // the start screen
    assert(mkwmp_mode_start_screen(0, fake_ui_api()) == MKWMP_MODE_NATIVE);
    assert(mkwmp_mode_start_screen(1, fake_ui_api()) == MKWMP_MODE_LAUNCHER);
    assert(fake_ui_count(MKW_UI_ANY) == 0);   // choosing registers nothing
    assert(!strcmp(mkwmp_mode_name(MKWMP_MODE_NATIVE), "native") && !strcmp(mkwmp_mode_name(MKWMP_MODE_DIRECT), "direct") &&
           !strcmp(mkwmp_mode_name(MKWMP_MODE_LAUNCHER), "launcher"));
    printf("mode: direct on a table without extension, launcher never asks for it, native with it\n");
}

// ---- the core alone, on a host of counters
static struct { int32_t logs, invalidations, gets; } g_host;
static char g_order[16];
static PlatLock g_order_lock = PLAT_LOCK_INIT;

static void h_log(void *ctx, const char *line) { (void)line; plat_inc(&((typeof(g_host) *)ctx)->logs); }
static int h_get(void *ctx, const char *key, char *out, size_t cap) {
    plat_inc(&((typeof(g_host) *)ctx)->gets);
    if (strcmp(key, "pin_name")) return 0;
    snprintf(out, cap, "Luz");
    return 1;
}
static void h_invalidate(void *ctx) { plat_inc(&((typeof(g_host) *)ctx)->invalidations); }

static void job_letter(void *arg) {
    plat_lock(&g_order_lock);
    size_t n = strlen(g_order);
    if (n + 1 < sizeof g_order) g_order[n] = *(const char *)arg;
    plat_unlock(&g_order_lock);
}
static void edit_server(OnlineSnapshot *s, void *arg) { snprintf(s->server, sizeof s->server, "%s", (const char *)arg); }
static void job_edit(void *arg) { online_core_edit(edit_server, arg); }
static int has_server(const OnlineSnapshot *s) { return !strcmp(s->server, "edited"); }
static int ordered(const OnlineSnapshot *s) {
    (void)s;
    plat_lock(&g_order_lock);
    int done = !strcmp(g_order, "abc");
    plat_unlock(&g_order_lock);
    return done;
}

static void test_core(void) {
    OnlineSnapshot s;
    online_core_snapshot(&s);
    assert(!s.running && !online_core_running() && online_core_threads() == 0);
    assert(!online_core_post(job_letter, "x") && !online_core_reload());   // nothing runs without a core
    online_core_stop();                                                    // and stopping nothing is nothing

    OnlineHost host = {.ctx = &g_host, .where = ONLINE_HOST_GAME, .log = h_log, .setting_get = h_get,
                       .invalidate = h_invalidate};
    assert(online_core_start(&host) && online_core_start(&host) && online_core_threads() == 1);
    // the account is read from the settings on the worker, and the host is told
    assert(wait_state(account_read));
    online_core_snapshot(&s);
    assert(s.running && s.where == ONLINE_HOST_GAME && !strcmp(s.name, "Luz") && !s.has_pin && !s.consent && s.reloads == 1);
    assert(plat_load(&g_host.gets) == 7 && plat_load(&g_host.invalidations) >= 1);
    // jobs run in the order they were queued, off the caller's thread
    assert(online_core_post(job_letter, "a") && online_core_post(job_letter, "b") && online_core_post(job_letter, "c"));
    assert(wait_state(ordered));
    // an edit from a job: the state, its revision, invalidate
    uint32_t rev = s.rev;
    int32_t inv = plat_load(&g_host.invalidations);
    assert(online_core_post(job_edit, "edited") && wait_state(has_server));
    online_core_snapshot(&s);
    assert(s.rev > rev && s.running);
    for (int i = 0; i < 5000 && plat_load(&g_host.invalidations) == inv; i++) plat_sleep_ms(1);
    assert(plat_load(&g_host.invalidations) > inv);
    online_core_log("%s %d", "a line", 1);
    assert(plat_load(&g_host.logs) == 1);
    online_core_stop();
    online_core_snapshot(&s);
    assert(!s.running && !s.where && online_core_threads() == 0 && !online_core_post(job_letter, "x"));
    inv = plat_load(&g_host.invalidations);
    online_core_edit(edit_server, "late");   // a stopped core tells no host
    online_core_log("not logged");
    assert(plat_load(&g_host.invalidations) == inv && plat_load(&g_host.logs) == 1);

    // 100 starts and stops (the start screen's process stays in memory for the whole game: nothing may stay behind)
    for (int i = 0; i < 100; i++) {
        assert(online_core_start(&host) && online_core_threads() == 1);
        if (i % 3 == 0) assert(wait_state(account_read));   // sometimes mid-job, sometimes before the first one
        online_core_stop();
        assert(online_core_threads() == 0 && !online_core_running());
    }
    printf("core: jobs in order, state and invalidate, 100 starts and stops leave no thread\n");
}

// ---- the UI on the fake extension
static void test_ui(uint32_t host) {
    const char *where = host == MKW_UI_HOST_GAME ? "Running in the game." : "Running in the start screen.";
    char want[4096], page[64];
    fake_ui_reset(host, NULL);
    fake_ui_setting("beholder", "http://127.0.0.1:9");   // the announcer of the Servers page: a closed local port, never the real one
    const MkwUiApi *ui = fake_ui_api();
    assert(!mkwmp_ui_running() && !ui_toast(MKW_UI_TONE_INFO, NULL, "t", "x") && !ui_open("friends"));   // no UI yet

    assert(mkwmp_ui_start(ui, "1.7.0-test") && mkwmp_ui_running() && mkwmp_ui_host() == host);
    assert(mkwmp_ui_start(ui, "again") && !strcmp(mkwmp_ui_version(), "1.7.0-test"));   // on the same table: as it is
    assert(online_core_running() && online_core_threads() == 1);
    assert(fake_ui_dump(g_text, sizeof g_text) == N_REGISTERED && fake_ui_refusals() == 0);
    EXPECT_TEXT(g_text, kRegistered);
    assert(fake_ui_has(MKW_UI_PAGE, "options") && fake_ui_has(MKW_UI_NAV_ITEM, "options/voice") &&
           fake_ui_has(MKW_UI_TAB, "online") && fake_ui_has(MKW_UI_HOME_ITEM, "friends"));

    // the placeholders, each built
    // the sidebar page's own build adds nothing; it shows Options > Infinity (hidden while the page is not on screen,
    // so the page opens on Profile), and the watcher hides it again once the page is no longer built
    assert(fake_ui_build(MKW_UI_PAGE, "options", 1, g_text, sizeof g_text) == 0);
    fake_ui_dump(g_text, sizeof g_text);
    assert(strstr(g_text, "nav options/infinity \"Infinity\" icon=friends order=1\n"));
    for (int i = 0; i < 300; i++, plat_sleep_ms(10)) {
        fake_ui_dump(g_text, sizeof g_text);
        if (strstr(g_text, "nav options/infinity \"Infinity\" icon=friends order=1 flags=4\n")) break;
    }
    assert(strstr(g_text, "nav options/infinity \"Infinity\" icon=friends order=1 flags=4\n"));
    // the same for the overlay's Online > Infinity (the page opens on Status)
    assert(fake_ui_build(MKW_UI_PAGE, "online", 1, g_text, sizeof g_text) == 0);
    fake_ui_dump(g_text, sizeof g_text);
    assert(strstr(g_text, "nav online/infinity \"Infinity\" icon=friends order=1\n") &&
           strstr(g_text, "nav options/infinity \"Infinity\" icon=friends order=1 flags=4\n"));
    for (int i = 0; i < 300; i++, plat_sleep_ms(10)) {
        fake_ui_dump(g_text, sizeof g_text);
        if (strstr(g_text, "nav online/infinity \"Infinity\" icon=friends order=1 flags=4\n")) break;
    }
    assert(strstr(g_text, "nav online/infinity \"Infinity\" icon=friends order=1 flags=4\n"));
    // a card first: level with the entry, so a pad's right from Infinity reaches it before the tabs; pressed, as Join
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/infinity", 1, g_text, sizeof g_text) >= 5);
    assert(!strncmp(g_text, "card cm.card \"Infinity\" \"Join the official server\"", 50) &&
           strstr(g_text, "canvas cm.banner") && strstr(g_text, "button cm.join"));
    // options/profile is M1's (tests/test_account.c builds it, against a fake seat server): here only that it builds
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/profile", 1, g_text, sizeof g_text) >= 2 &&
           !strncmp(g_text, "section \"Profile\"\n", 18));
    // options/servers is M2's (tests/test_servers.c builds it, against a fake beholder: never the real one here)
    // options/privacy and the pages welcome and privacy are M3's (tests/test_welcome.c): here only that they build
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/privacy", 1, g_text, sizeof g_text) >= 2 && !strncmp(g_text, "section \"Privacy Policy\"\n", 25));
    assert(fake_ui_build(MKW_UI_PAGE, "privacy", 1, g_text, sizeof g_text) >= 2 && !strncmp(g_text, "section \"Privacy Policy\"\n", 25));
    assert(fake_ui_build(MKW_UI_PAGE, "welcome", 1, g_text, sizeof g_text) >= 2 && !strncmp(g_text, "section \"Welcome to MKWRecompMP\"\n", 27));
    assert(fake_ui_activate(MKW_UI_HOME_ITEM, "online-setup", page, sizeof page) && !strcmp(page, "welcome"));
    // options/voice and the camera test are M7's (tests/test_voice_page.c): here only that they build
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/voice", 1, g_text, sizeof g_text) >= 1 &&
           !strncmp(g_text, "section \"Voice\"\n", 16));
    assert(fake_ui_build(MKW_UI_PAGE, "camera-test", 1, g_text, sizeof g_text) >= 1 &&
           !strncmp(g_text, "section \"Camera test\"\n", 22));
    // options/notifications, the page friends and the page online's entries are M4's and M5's (tests/test_friendsvc.c,
    // tests/test_page_online.c): here only that they build
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/notifications", 1, g_text, sizeof g_text) >= 1 &&
           !strncmp(g_text, "section \"Notifications\"\n", 24));
    // MKWMP is the default provider: options/servers starts with the choice. Nextendo's rows (M8, tests/test_nx_account.c
    // builds them against a fake provider) come with the provider "Nextendo": here only that they build, and that with
    // nobody signed in they contact nothing
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/servers", 1, g_text, sizeof g_text) >= 3 &&
           !strncmp(g_text, "section \"Choose your provider\"\n", 31) &&
           strstr(g_text, "row_choice srv.provider \"Provider\" 0 [Infinity|Nextendo]\n"));
    fake_ui_setting("play_on", "nextendo");
    for (int i = 0; i < 500 && (fake_ui_build(MKW_UI_NAV_ITEM, "options/servers", 1, g_text, sizeof g_text), strstr(g_text, "busy")); i++)
        plat_sleep_ms(10);   // its service reads the settings first
    assert(strstr(g_text, "row_choice srv.provider \"Provider\" 1 [Infinity|Nextendo]") && strstr(g_text, "section \"Nextendo Network\"\n") &&
           strstr(g_text, "text warn \"No Nextendo account linked.\"\n") && !strstr(g_text, "nx.signin") &&
           !fake_ui_has(MKW_UI_NAV_ITEM, "options/privacy"));
    // the account is Options > Profile's while the provider is Nextendo
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/profile", 1, g_text, sizeof g_text) >= 3 && strstr(g_text, "section \"Nextendo Network\"\n") &&
           strstr(g_text, "button nx.signin \"Link Nextendo account\" primary\n"));
    fake_ui_setting("play_on", "mkwmp");
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/servers", 1, g_text, sizeof g_text) >= 3 && fake_ui_has(MKW_UI_NAV_ITEM, "options/privacy"));
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/status", 1, g_text, sizeof g_text) >= 1 && !strncmp(g_text, "section \"Status\"\n", 17));
    // the page is a drawer here (the runtime took the Y shortcut): its header has the title, the content does not; the
    // overlay's entry keeps its section
    assert(fake_ui_build(MKW_UI_PAGE, "friends", 1, g_text, sizeof g_text) >= 1 && !strstr(g_text, "section \"Friends\""));
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/friends", 1, g_text, sizeof g_text) >= 1 && !strncmp(g_text, "section \"Friends\"\n", 18));
    assert(fake_ui_activate(MKW_UI_HOME_ITEM, "friends-y", page, sizeof page) && !strcmp(page, "friends"));
    // Options > Anti-cheat: on by default, "Experimental" in the label; turned off it is stored
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/anticheat", 1, g_text, sizeof g_text) >= 1);
    for (int i = 0; i < 500 && strstr(g_text, "busy"); i++, plat_sleep_ms(2))
        fake_ui_build(MKW_UI_NAV_ITEM, "options/anticheat", 0, g_text, sizeof g_text);
    {
        static const char head[] = "section \"Anti-cheat\"\nrow_toggle ac.realtime \"Real-time anti-cheat (Experimental)\" on\ntext dim \"";
        assert(!strncmp(g_text, head, sizeof head - 1) && strstr(g_text, "Enabling might slightly affect performance.\"\n"));
    }
    fake_ui_value_int("ac.realtime", 0);
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/anticheat", 0, g_text, sizeof g_text) >= 2 && strstr(g_text, "ac.realtime \"Real-time anti-cheat (Experimental)\" off"));
    for (int i = 0; i < 500 && !fake_ui_setting_is("anticheat_realtime", "0"); i++) plat_sleep_ms(2);
    assert(fake_ui_setting_is("anticheat_realtime", "0"));
    fake_ui_value_int("ac.realtime", 1);
    fake_ui_build(MKW_UI_NAV_ITEM, "options/anticheat", 0, g_text, sizeof g_text);
    for (int i = 0; i < 500 && !fake_ui_setting_is("anticheat_realtime", "1"); i++) plat_sleep_ms(2);
    assert(fake_ui_setting_is("anticheat_realtime", "1"));
    // online/lobby, online/races and the pages player, race and report are M6's (tests/test_lobby.c): here only that they build
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/lobby", 1, g_text, sizeof g_text) >= 2 && !strncmp(g_text, "section \"Current Lobby\"\n", 24));
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/races", 1, g_text, sizeof g_text) >= 2 && !strncmp(g_text, "section \"Previous Races\"\n", 25));
    assert(fake_ui_build(MKW_UI_PAGE, "player", 1, g_text, sizeof g_text) >= 1 && fake_ui_build(MKW_UI_PAGE, "race", 1, g_text, sizeof g_text) >= 1 &&
           fake_ui_build(MKW_UI_PAGE, "report", 1, g_text, sizeof g_text) >= 1 && !strncmp(g_text, "section \"Report Abuse\"\n", 23));
    // the dock item opens the page (the runtime does the opening: the fake says which)
    assert(fake_ui_activate(MKW_UI_HOME_ITEM, "friends", page, sizeof page) && !strcmp(page, "friends"));

    // Options > About: the mod, its update card (no check here: a version no release has, in no installed mod), the
    // license, its creator, the repository, the runtime, and the state the core's worker read from the settings (none yet)
    assert(wait_state(account_read));
    snprintf(want, sizeof want,
             "section \"About\"\n"
             "card about.mod \"MKWRecompMP 1.7.0-test\" \"The MKWRecompMP mod: online play for MKW in mkw-recomp, on Nextendo Network or on a community "
             "MKWRecompMP server, with friends, voice and camera.\" icon=info normal\n"
             "text dim \"MKWRecompMP is part of InfinityMP, an initiative that brings online play to games through mods.\"\n"
             "button upd.check \"Check now\" normal\n"
             "row_choice upd.channel \"Update channel\" 0 [Stable|Alpha]\n"
             "section \"License\"\n"
             "text normal \"Free software under the GNU General Public License, version 3 or later (GPL-3.0-or-later): you may use, study, "
             "share and change it under that license. It comes with no warranty.\"\n"
             "text normal \"Created by Alexandre (anarqz) and contributors.\"\n"
             "text dim \"A fan project, not affiliated with or endorsed by the makers of the game. It contains none of the game's files.\"\n"
             "section \"Links\"\n"
             "row_action about.github \"MKWRecompMP on GitHub\" \"github.com/InfinityMP/MKWRecompMP\"\n"
             "row_action about.discord \"MKWRecompMP on Discord\" \"discord.gg/8G8DEZ9Ukr\"\n"
             "section \"Details\"\n"
             "text dim \"Runs on mkw-recomp 0.2.0-mkwmp (\"ui\" extension, version 1).\"\n"
             "text dim \"%s\"\n"
             "row_action about.account \"Account in this profile\" \"Not set up\"\n", where);
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/about", 1, g_text, sizeof g_text) == 16);
    EXPECT_TEXT(g_text, want);
    OnlineSnapshot s;
    online_core_snapshot(&s);
    assert(s.reloads == 1 && s.where == (host == MKW_UI_HOST_GAME ? ONLINE_HOST_GAME : ONLINE_HOST_START_SCREEN));
    // a build with nothing pressed asks for nothing
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/about", 0, g_text, sizeof g_text) == 16);
    // The player signs up elsewhere (the settings change), then presses the row: the event comes back in the next
    // build, the worker reads the settings, the state changes and the runtime is told to build again.
    fake_ui_setting("server", "http://seat.test:8905");
    fake_ui_setting("pin_name", "Luz");
    fake_ui_setting("pin", "333333");
    fake_ui_setting("consent18", "1");
    uint32_t inv = fake_ui_invalidations();
    fake_ui_press("about.account");
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/about", 0, g_text, sizeof g_text) == 16);
    assert(fake_ui_wait_invalidations(inv, 5000) && wait_state(reloaded_twice));   // (the friends service invalidates too)
    online_core_snapshot(&s);
    assert(s.reloads == 2 && s.consent && s.has_pin && !strcmp(s.name, "Luz"));
    snprintf(want, sizeof want, "text dim \"%s\"\nrow_action about.account \"Account in this profile\" \"Luz on http://seat.test:8905\"\n", where);
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/about", 0, g_text, sizeof g_text) == 16);
    assert(strlen(g_text) > strlen(want) && !strcmp(g_text + strlen(g_text) - strlen(want), want));
    assert(!strstr(g_text, "333333"));   // the PIN is never part of the state a page shows
    plat_sleep_ms(20);
    online_core_snapshot(&s);
    assert(s.reloads == 2);              // the press was reported once

    // the helpers: a toast (replaced in place by its id), a registration updated, one removed, a page asked for
    assert(ui_toast(MKW_UI_TONE_WARN, "queue", "In line", "Place 3") && ui_toast(MKW_UI_TONE_WARN, "queue", "In line", "Place 2"));
    assert(ui_toast(MKW_UI_TONE_INFO, NULL, "Luz is online", NULL) && fake_ui_count(MKW_UI_TOAST) == 2);
    assert(ui_home((MkwUiHomeItem){.kind = MKW_UI_HOME_DOCK, .id = "friends", .title = "Friends", .icon = ui_icon("friends"),
                                   .page = "friends", .badge = 2, .tone = MKW_UI_TONE_INFO}));
    assert(ui_nav((MkwUiNavItem){.page = "online", .id = "extra", .label = "Extra", .order = 60}));
    assert(!ui_nav((MkwUiNavItem){.page = "nowhere", .id = "x", .label = "X"}) && fake_ui_refusals() == 1);
    assert(fake_ui_dump(g_text, sizeof g_text) == N_REGISTERED + 3);
    assert(strstr(g_text, "toast queue warn \"In line\" \"Place 2\"\n") && !strstr(g_text, "Place 3"));
    assert(strstr(g_text, "toast toast:1 info \"Luz is online\" \"\"\n"));
    assert(strstr(g_text, "home friends dock \"Friends\" icon=friends page=friends order=0 badge=2 tone=info\n"));
    assert(strstr(g_text, "nav online/voice \"Voice\" icon=mic order=50\nnav online/extra \"Extra\" order=60\n"));
    assert(ui_remove(MKW_UI_NAV_ITEM, "online/extra") == 1 && !fake_ui_has(MKW_UI_NAV_ITEM, "online/extra"));
    assert(ui_open("friends") && !strcmp(fake_ui_opened(), "friends") && ui_open(NULL) && !strcmp(fake_ui_opened(), ""));

    // on_close: the worker is gone and so is every registration, taken away by the mod itself before it returns
    int logs = fake_ui_log_count();
    assert(fake_ui_close() == 1);
    assert(fake_ui_log_count() > logs && /* the friends service may have logged meanwhile */ strstr(fake_ui_last_log(), "33 registration(s) removed"));
    assert(fake_ui_count(MKW_UI_ANY) == 0 && !mkwmp_ui_running() && !online_core_running() && online_core_threads() == 0);
    assert(!ui_toast(MKW_UI_TONE_INFO, NULL, "late", NULL) && !ui_page((MkwUiPage){.layout = 2, .id = "late"}));
    assert(fake_ui_close() == 0);   // the runtime forgot the callback: nothing is called twice
    mkwmp_ui_stop();                // and stopping what does not run is nothing

    // the player turns the mod on again (the start screen calls mkw_ui_init again): everything is back
    assert(mkwmp_ui_start(ui, "1.7.0-test") && fake_ui_dump(g_text, sizeof g_text) == N_REGISTERED);
    {   // the settings above (server, name, PIN, consent) are an online setup: the welcome's card is hidden now (M3)
        char hidden[sizeof kRegistered + 16];
        const char *card_end = strstr(kRegistered, "tone=warn\n");
        assert(card_end);
        snprintf(hidden, sizeof hidden, "%.*stone=warn flags=4\n%s", (int)(card_end - kRegistered), kRegistered, card_end + 10);
        EXPECT_TEXT(g_text, hidden);
    }
    assert(online_core_threads() == 1);

    // a callback faulted: the runtime took the registrations away and tells the mod, which stops its core
    assert(fake_ui_fault() == 1);
    assert(!mkwmp_ui_running() && !online_core_running() && online_core_threads() == 0 && fake_ui_count(MKW_UI_ANY) == 0);
    assert(strstr(fake_ui_last_log(), "faulted"));
    assert(!mkwmp_ui_start(ui, "1.7.0-test") && !mkwmp_ui_running() && online_core_threads() == 0);   // refused until the next start
    printf("ui (%s): %d registrations, pages built, an event back through the worker, on_close and a fault clean up\n",
           host == MKW_UI_HOST_GAME ? "game" : "start screen", N_REGISTERED);
}

// ---- a runtime from before drawers and shortcuts: it refuses the Y shortcut and reads no field of the drawer, so the
// dock icon is the way to Friends (mkw_ui.h's fallback), an ordinary page with its own title and count; no side entry
static void test_old_runtime(void) {
    fake_ui_no_drawers(1);
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    fake_ui_setting("beholder", "http://127.0.0.1:9");
    assert(mkwmp_ui_start(fake_ui_api(), "1.7.0-test"));
    fake_ui_dump(g_text, sizeof g_text);
    assert(strstr(g_text, "page friends content \"Friends\"\n"));   // no "drawer", no icon: not read
    assert(strstr(g_text, "home friends dock \"Friends\" icon=friends page=friends order=0\n"));
    assert(!strstr(g_text, "friends-y") && !strstr(g_text, "sidebar \"Friends\"") && fake_ui_refusals() == 1);   // the shortcut, once
    assert(fake_ui_build(MKW_UI_PAGE, "friends", 1, g_text, sizeof g_text) >= 1 && !strncmp(g_text, "section \"Friends\"\n", 18));
    assert(fake_ui_close() == 1);
    fake_ui_no_drawers(0);
    printf("an older runtime: the dock icon without the Y shortcut, Friends as a page\n");
}

// ---- the Discord invitation, once per player: a popup on a runtime with MkwUiApi.popup, else the drawer. And Options
// opens on Profile with Infinity first: start_entry there, the hidden entry before it.
static int invite_when_read(void) {   // the setting is read on the worker: the first call may come before it
    for (int i = 0; i < 300; i++, plat_sleep_ms(10))
        if (mkwmp_community_invite_once()) return 1;
    return 0;
}

// a runtime with popups and columns: the invitation in two columns, the card on the left
static void test_invitation_columns(void) {
    fake_ui_with_popup(1);
    fake_ui_with_columns(1);
    fake_ui_with_open_url(1);   // Join opens the address through the runtime: never a real browser here
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    fake_ui_setting("beholder", "http://127.0.0.1:9");
    assert(mkwmp_ui_start(fake_ui_api(), "1.7.0-test"));
    assert(fake_ui_build(MKW_UI_PAGE, "community", 1, g_text, sizeof g_text) >= 10);
    EXPECT_TEXT(g_text, "column 1.1 center inset=40 background dark\n"
                        "spacer 28\n"
                        "spacer 14\n"   // (no logo: the fake has no assets/ folder)
                        "text normal \"You've been invited to join\"\n"
                        "heading \"Infinity\"\n"
                        "spacer 22\n"
                        "button cm.join \"Join the Discord server\" primary\n"
                        "spacer 28\n"
                        "column 1 start inset=0\n"
                        "section \"Join the official server\"\n"
                        "text normal \"MKWRecompMP has a new home, and so do the features coming next. Don't miss a single update: join "
                        "the official server and follow MKWRecompMP and other multiplayer mods.\"\n"
                        "spacer 16\n"
                        "button cm.later \"Not now\" normal\n"
                        "spacer 8\n"
                        "text dim \"discord.gg/8G8DEZ9Ukr\"\n"
                        "columns_end\n");
    // the card's background draws (the art or its stand-in, and the card)
    FakeCanvasResult cr;
    assert(fake_ui_canvas("column", 600, 500, 0.016f, &cr) && cr.calls == 1 && cr.bad == 0);
    // Join: the address opens and the popup closes
    fake_ui_press("cm.join");
    assert(fake_ui_build(MKW_UI_PAGE, "community", 0, g_text, sizeof g_text) >= 10);
    assert(fake_ui_popup_shown() && !strcmp(fake_ui_popup_shown(), ""));
    assert(!strcmp(fake_ui_opened_url(), MKWMP_COMMUNITY_URL));
    // Options > Infinity stays one column (its build, not the invitation's)
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/infinity", 1, g_text, sizeof g_text) >= 5 && !strstr(g_text, "column "));
    assert(fake_ui_close() == 1);
    fake_ui_with_columns(0);
    fake_ui_with_popup(0);
    fake_ui_with_open_url(0);
    printf("invitation: two columns where the builder has them, the card on the left\n");
}

static void test_invitation(int popup) {
    fake_ui_with_popup(popup);
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    fake_ui_setting("beholder", "http://127.0.0.1:9");
    assert(mkwmp_ui_start(fake_ui_api(), "1.7.0-test") && fake_ui_refusals() == 0);
    assert(ui_has_popup() == popup);
    fake_ui_dump(g_text, sizeof g_text);
    if (popup) {
        assert(strstr(g_text, "page options sidebar \"MKWRecompMP\" start=profile\n"));
        assert(strstr(g_text, "nav options/infinity \"Infinity\" icon=friends order=1\n"));   // never hidden
        assert(strstr(g_text, "page online sidebar \"Online\" start=status\n"));
        assert(strstr(g_text, "nav online/infinity \"Infinity\" icon=friends order=1\n"));
    } else {
        assert(strstr(g_text, "page options sidebar \"MKWRecompMP\"\n"));   // start_entry not read
        assert(strstr(g_text, "nav options/infinity \"Infinity\" icon=friends order=1 flags=4\n"));
        assert(strstr(g_text, "page online sidebar \"Online\"\n"));
        assert(strstr(g_text, "nav online/infinity \"Infinity\" icon=friends order=1 flags=4\n"));
    }

    assert(invite_when_read());
    if (popup) assert(!strcmp(fake_ui_popup_shown(), "community") && !fake_ui_opened());
    else assert(!fake_ui_popup_shown() && fake_ui_opened() && !strcmp(fake_ui_opened(), "community"));
    assert(!mkwmp_community_invite_once());   // once
    for (int i = 0; i < 300 && !fake_ui_setting_is("community_invite", "1"); i++) plat_sleep_ms(10);   // (the worker's)
    assert(fake_ui_setting_is("community_invite", "1"));

    // Not now: the popup closes (the runtime takes its overlay down), or the drawer does
    fake_ui_press("cm.later");
    assert(fake_ui_build(MKW_UI_PAGE, "community", 1, g_text, sizeof g_text) >= 1);
    if (popup) assert(!strcmp(fake_ui_popup_shown(), "") && fake_ui_popup_calls() == 2 && !fake_ui_opened());
    else assert(!strcmp(fake_ui_opened(), "") && fake_ui_popup_calls() == 0);

    if (popup) {   // the page's own build shows nothing new and nothing hides Infinity again
        assert(fake_ui_build(MKW_UI_PAGE, "options", 1, g_text, sizeof g_text) == 0);
        assert(fake_ui_build(MKW_UI_PAGE, "online", 1, g_text, sizeof g_text) == 0);
        plat_sleep_ms(800);
        fake_ui_dump(g_text, sizeof g_text);
        assert(strstr(g_text, "nav options/infinity \"Infinity\" icon=friends order=1\n") &&
               strstr(g_text, "nav online/infinity \"Infinity\" icon=friends order=1\n"));
    }
    assert(fake_ui_close() == 1);
    fake_ui_with_popup(0);
    printf("invitation: %s, once; Not now closes it; Options opens on Profile (%s)\n", popup ? "a popup" : "the drawer",
           popup ? "start_entry" : "Infinity hidden until the page builds");
}

// ---- the library's own export, as the start screen calls it: no MkwPluginApi, no mkw_plugin_init before it
static void test_library(const char *path, const char *mod_dir) {
    void *lib = plat_dl_open(path);
    if (!lib) fprintf(stderr, "cannot load %s (error %lu)\n", path, plat_last_error());
    assert(lib);
    MkwUiInit init = (MkwUiInit)plat_dl_sym(lib, "mkw_ui_init");
    assert(init && plat_dl_sym(lib, "mkw_plugin_init"));
    assert(!plat_dl_sym(lib, "online_core_start") && !plat_dl_sym(lib, "mkwmp_ui_start"));   // nothing else is exported

    fake_ui_reset(MKW_UI_HOST_LAUNCHER, mod_dir);
    // a table that ends too early, or an older extension: declined with a message, nothing registered
    MkwUiApi cut = *fake_ui_api();
    cut.size = (uint32_t)offsetof(MkwUiApi, on_close);
    const char *message = NULL;
    assert(init(&cut, MKW_UI_VERSION, &message) != 0 && message && fake_ui_count(MKW_UI_ANY) == 0);
    message = NULL;
    assert(init(fake_ui_api(), 0, &message) != 0 && message && fake_ui_count(MKW_UI_ANY) == 0);
    printf("library: an unusable table declined: %s\n", message);

    // the real thing: no launcher answers (no mkwmp.toml here), so native: the pages are registered
    message = NULL;
    assert(init(fake_ui_api(), MKW_UI_VERSION, &message) == 0 && !message);
    assert(fake_ui_dump(g_text, sizeof g_text) == N_REGISTERED && fake_ui_refusals() == 0);
    EXPECT_TEXT(g_text, kRegistered);
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/profile", 1, g_text, sizeof g_text) >= 2 &&
           !strncmp(g_text, "section \"Profile\"\n", 18));
    // its own worker reads the fake's settings and tells the runtime
    fake_ui_setting("pin_name", "Luz");
    fake_ui_setting("pin", "333333");
    uint32_t inv = fake_ui_invalidations();
    fake_ui_press("about.account");
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/about", 1, g_text, sizeof g_text) >= 13);
    assert(fake_ui_wait_invalidations(inv, 5000));
    for (int i = 0; i < 5000; i++) {   // (the first read, queued at the start, may be the one that told)
        assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/about", 0, g_text, sizeof g_text) >= 13);
        if (strstr(g_text, "\"Account in this profile\" \"Luz\"\n")) break;
        plat_sleep_ms(1);
    }
    assert(strstr(g_text, "text dim \"Running in the start screen.\"\n"));
    assert(strstr(g_text, "row_action about.account \"Account in this profile\" \"Luz\"\n"));
    // Play or Quit: on_close leaves nothing; the mod enabled again: mkw_ui_init again
    assert(fake_ui_close() == 1 && fake_ui_count(MKW_UI_ANY) == 0);
    assert(strstr(fake_ui_last_log(), "33 registration(s) removed"));
    assert(init(fake_ui_api(), MKW_UI_VERSION, &message) == 0 && fake_ui_count(MKW_UI_ANY) == N_REGISTERED);
    assert(fake_ui_close() == 1 && fake_ui_count(MKW_UI_ANY) == 0);
    printf("library: mkw_ui_init without a plugin API registers %d, on_close removes them, twice\n", N_REGISTERED);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    test_mode();
    test_core();
    test_ui(MKW_UI_HOST_LAUNCHER);
    test_ui(MKW_UI_HOST_GAME);
    test_old_runtime();
    test_invitation(0);
    test_invitation(1);
    test_invitation_columns();
    if (argc == 3) test_library(argv[1], argv[2]);
    else printf("(no plugin library given: its mkw_ui_init is not tested)\n");
    printf("test_ui_core: OK\n");
    return 0;
}
