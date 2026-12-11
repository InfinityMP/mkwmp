// Friends without a launcher (work package M4 of docs/native-ui/PHASE3-MOD-ONLINE.md): online/friendwatch.c,
// online/friendsvc.c and ui/page_friends.c against the fake "ui" extension (fake_ui.h) and a fake seat server on
// 127.0.0.1 (tests/fake_seat.py: its address is the first argument, an empty folder the second). Runs on the host,
// Windows or Linux, with no runtime and no game:
//
//   python native/probe/build_plugin.py --test-ui        (also part of --test on Linux)
//
//   - pure: the launcher's FriendWatch tests (the first list is quiet, then changes notify; a friend who comes back
//     within five minutes is quiet; the switches), and every answer of the friends routes to its note;
//   - the page with nothing set up, on each network; no server, no gamertag, no consent;
//   - the service: the sign-in, the first list (no toast), the long poll (a change shows and toasts), the switches of
//     Options > Notifications, the badges of the dock icon, the side entry and the tab's entry, every action from the
//     page (accept, decline, add with its refusals, cancel, remove with its second press), a 429 obeyed, another
//     account (the first one's presence ended), the game's own friend list, the stop (presence ended, the held poll
//     let go, no thread left), 20 starts and stops, the game's process;
//   - the Nextendo variant from a list made here (no provider is contacted: its address is one nothing listens on).
// Nothing here talks to a real server.
#undef NDEBUG
#include "fake_ui.h"

#include "../src/online/core.h"
#include "../src/online/friendsvc.h"
#include "../src/online/friendwatch.h"
#include "../src/online/nextendo_auth.h"
#include "../src/online/nx_friends.h"
#include "../src/plat.h"
#include "../src/plat_http.h"
#include "../src/seatapi.h"
#include "../src/ui/page_friends.h"
#include "../src/ui/ui.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEAD "http://127.0.0.1:9"   // nothing listens there
#define DOT " \xC2\xB7 "

static char g_text[65536];
static const char *g_server;

#define EXPECT_HAS(line)                                                                                 \
    do {                                                                                                 \
        if (!strstr(g_text, (line))) {                                                                   \
            fprintf(stderr, "%s:%d: no line\n%s\nin\n%s\n", __FILE__, __LINE__, (line), g_text);         \
            assert(!"the page does not say it");                                                         \
        }                                                                                                \
    } while (0)
#define EXPECT_NOT(line)                                                                                 \
    do {                                                                                                 \
        if (strstr(g_text, (line))) {                                                                    \
            fprintf(stderr, "%s:%d: the line\n%s\nis in\n%s\n", __FILE__, __LINE__, (line), g_text);     \
            assert(!"the page says it");                                                                 \
        }                                                                                                \
    } while (0)
#define WAIT(cond)                                                                                       \
    do {                                                                                                 \
        uint64_t until_ = plat_ms() + 20000;                                                             \
        while (!(cond)) {                                                                                \
            if (plat_ms() > until_) {                                                                    \
                fprintf(stderr, "%s:%d: waited for %s\n%s\n", __FILE__, __LINE__, #cond, g_text);        \
                assert(!"it did not happen");                                                            \
            }                                                                                            \
            plat_sleep_ms(2);                                                                            \
        }                                                                                                \
    } while (0)

// ---- pure: the launcher's FriendWatchTests
static SeatApiFriends list_of(const char *const *friends, int n, const char *const *incoming, int n_in) {
    static SeatApiFriends l;
    memset(&l, 0, sizeof l);
    for (int i = 0; i < n; i++) {
        snprintf(l.friends[i].name, sizeof l.friends[i].name, "%s", friends[2 * i]);
        snprintf(l.friends[i].state, sizeof l.friends[i].state, "%s", friends[2 * i + 1]);
    }
    l.nfriends = n;
    for (int i = 0; i < n_in; i++) snprintf(l.incoming[i].name, sizeof l.incoming[i].name, "%s", incoming[i]);
    l.nincoming = n_in;
    return l;
}

static void test_watch(void) {
    static FriendWatch w;
    FriendEvent ev[8];
    const uint64_t t = 1000000;
    SeatApiFriends l;
    // First_list_is_quiet_then_changes_notify
    friendwatch_reset(&w);
    l = list_of((const char *[]){"Ana", "online", "Bia", "offline"}, 2, (const char *[]){"Cid"}, 1);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t, ev, 8) == 0);
    l = list_of((const char *[]){"Ana", "playing", "Bia", "online"}, 2, (const char *[]){"Cid", "Dan"}, 2);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t, ev, 8) == 3);
    assert(ev[0].kind == FRIEND_EV_PLAYING && !strcmp(ev[0].name, "Ana") && ev[1].kind == FRIEND_EV_ONLINE &&
           !strcmp(ev[1].name, "Bia") && ev[2].kind == FRIEND_EV_REQUEST && !strcmp(ev[2].name, "Dan"));
    // going offline and back within the five minutes: quiet
    l = list_of((const char *[]){"Ana", "playing", "Bia", "offline"}, 2, NULL, 0);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t, ev, 8) == 0);
    l = list_of((const char *[]){"Ana", "playing", "Bia", "online"}, 2, NULL, 0);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t + 60000, ev, 8) == 0);
    l = list_of((const char *[]){"Ana", "playing", "Bia", "offline"}, 2, NULL, 0);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t, ev, 8) == 0);
    l = list_of((const char *[]){"Ana", "playing", "Bia", "online"}, 2, NULL, 0);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t + FRIENDWATCH_DEBOUNCE_MS, ev, 8) == 1 && ev[0].kind == FRIEND_EV_ONLINE &&
           !strcmp(ev[0].name, "Bia"));
    // the same friend in another letter case is the same friend for the five minutes
    l = list_of((const char *[]){"Ana", "playing", "bia", "offline"}, 2, NULL, 0);
    friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t + FRIENDWATCH_DEBOUNCE_MS, ev, 8);
    l = list_of((const char *[]){"Ana", "playing", "bia", "online"}, 2, NULL, 0);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t + FRIENDWATCH_DEBOUNCE_MS + 1000, ev, 8) == 0);

    // Settings_switch_kinds_off
    friendwatch_reset(&w);
    l = list_of((const char *[]){"Ana", "offline"}, 1, NULL, 0);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL & ~FRIEND_NOTIFY_ONLINE, t, ev, 8) == 0);
    l = list_of((const char *[]){"Ana", "online"}, 1, NULL, 0);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL & ~FRIEND_NOTIFY_ONLINE, t, ev, 8) == 0);
    // a kind that was switched off did not start its five minutes: switched on, the next time notifies
    l = list_of((const char *[]){"Ana", "offline"}, 1, NULL, 0);
    friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t, ev, 8);
    l = list_of((const char *[]){"Ana", "online"}, 1, (const char *[]){"Eva"}, 1);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL & ~FRIEND_NOTIFY_REQUESTS, t + 1, ev, 8) == 1 && ev[0].kind == FRIEND_EV_ONLINE);
    // playing and requests have their own switches; a new friend who is online already notifies (offline before)
    l = list_of((const char *[]){"Ana", "playing", "Zoe", "online"}, 2, (const char *[]){"Eva", "Fay"}, 2);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ONLINE, t + 2, ev, 8) == 1 && !strcmp(ev[0].name, "Zoe"));
    l = list_of((const char *[]){"Ana", "online", "Zoe", "online"}, 2, (const char *[]){"Eva", "Fay", "Gil"}, 3);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t + 3, ev, 8) == 1 && ev[0].kind == FRIEND_EV_REQUEST && !strcmp(ev[0].name, "Gil"));
    // playing to online is no news; the cap of out is kept
    l = list_of((const char *[]){"Ana", "playing", "Zoe", "playing"}, 2, NULL, 0);
    assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t + 4, ev, 1) == 1 && !strcmp(ev[0].name, "Ana"));
    // another game is news, once for each; a server that does not say the game changes nothing
    friendwatch_reset(&w);
    l = list_of((const char *[]){"Ana", "online"}, 1, NULL, 0);
    friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t, ev, 8);
    static const struct { const char *game, *name; int news; } steps[] = {
        {"starfoxmp", "StarFox", 1}, {"starfoxmp", "StarFox", 0}, {"mkwmp", "MKW", 1}, {"", "", 0}, {"starfoxmp", "StarFox", 0}, {"other", "", 1}};
    for (int i = 0; i < 6; i++) {
        l = list_of((const char *[]){"Ana", "playing"}, 1, NULL, 0);
        snprintf(l.friends[0].game, sizeof l.friends[0].game, "%s", steps[i].game);
        snprintf(l.friends[0].game_name, sizeof l.friends[0].game_name, "%s", steps[i].name);
        assert(friendwatch_diff(&w, &l, FRIEND_NOTIFY_ALL, t + 10 + (uint64_t)i, ev, 8) == steps[i].news);
        assert(!steps[i].news || (ev[0].kind == FRIEND_EV_PLAYING && !strcmp(ev[0].game, steps[i].game) && !strcmp(ev[0].game_name, steps[i].name)));
    }
    printf("friendwatch: the first list is quiet, changes notify once per five minutes, the switches\n");
}

static void test_notes(void) {
    static const struct { int action, status; const char *code; int accepted; FriendsNote note; } k[] = {
        {FRIENDS_ADD, 200, "", 0, FRIENDS_REQUEST_SENT},      {FRIENDS_ADD, 200, "", 1, FRIENDS_NOW},
        {FRIENDS_ACCEPT, 204, "", 0, FRIENDS_NOW},            {FRIENDS_DECLINE, 204, "", 0, FRIENDS_REQUEST_DECLINED},
        {FRIENDS_CANCEL, 204, "", 0, FRIENDS_REQUEST_CANCELLED}, {FRIENDS_REMOVE, 204, "", 0, FRIENDS_REMOVED},
        {0, 200, "", 0, FRIENDS_NOTE_NONE},
        {FRIENDS_ADD, 404, "FRIEND_UNKNOWN", 0, FRIENDS_E_UNKNOWN}, {FRIENDS_ADD, 400, "FRIEND_SELF", 0, FRIENDS_E_SELF},
        {FRIENDS_ADD, 409, "FRIEND_EXISTS", 0, FRIENDS_E_EXISTS},   {FRIENDS_ADD, 409, "FRIEND_PENDING", 0, FRIENDS_E_PENDING},
        {FRIENDS_ADD, 409, "FRIEND_LIMIT", 0, FRIENDS_E_LIMIT},     {FRIENDS_ACCEPT, 404, "REQUEST_NOT_FOUND", 0, FRIENDS_E_REQUEST_GONE},
        {FRIENDS_ADD, 429, "RATE_LIMITED", 0, FRIENDS_E_RATE_LIMITED}, {0, 429, "HTTP_429", 0, FRIENDS_E_RATE_LIMITED},
        {FRIENDS_ADD, 400, "NAME_INVALID", 0, FRIENDS_E_NAME_INVALID}, {0, 403, "PRIVACY_REQUIRED", 0, FRIENDS_E_PRIVACY},
        {0, 401, "PIN_WRONG", 0, FRIENDS_E_PIN_WRONG},        {0, 404, "PROFILE_NOT_FOUND", 0, FRIENDS_E_NOT_REGISTERED},
        {0, 409, "NAME_REGISTERED", 0, FRIENDS_E_NOT_REGISTERED}, {0, 403, "BANNED", 0, FRIENDS_E_BANNED},
        {FRIENDS_ADD, 401, "PRESENCE_NOT_FOUND", 0, FRIENDS_E_UNREACHABLE}, {0, 0, "OFFLINE", 0, FRIENDS_E_UNREACHABLE},
        {0, 500, "REGISTRY_ERROR", 0, FRIENDS_E_UNREACHABLE}, {0, 400, "REQUEST_INVALID", 0, FRIENDS_E_REFUSED},
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        SeatApiResult r = {.status = k[i].status};
        snprintf(r.code, sizeof r.code, "%s", k[i].code);
        if (friendsvc_note_of(k[i].action, &r, k[i].accepted) != k[i].note) {
            fprintf(stderr, "note %d of %d %s\n", (int)i, k[i].status, k[i].code);
            assert(!"the note differs");
        }
    }
    assert(!friends_note_failed(FRIENDS_REMOVED) && friends_note_failed(FRIENDS_E_UNREACHABLE));
    printf("notes: every answer of the friends routes has its line\n");
}

// ---- the fake server's own routes
static void fake_post(const char *json) {
    char url[300], out[512];
    snprintf(url, sizeof url, "%s/test/v1/friends", g_server);
    assert(plat_http("POST", url, NULL, json, out, sizeof out, 5000).status == 204);
}
static int fake_gets(void) {
    char url[300], out[2048];
    long long n = -1;
    snprintf(url, sizeof url, "%s/test/v1/friends", g_server);
    assert(plat_http("GET", url, NULL, NULL, out, sizeof out, 5000).status == 200 && seatapi_json_int(out, "gets", &n));
    return (int)n;
}
static int fake_present(const char *name) {
    char url[300], out[2048], want[40];
    snprintf(url, sizeof url, "%s/test/v1/friends", g_server);
    assert(plat_http("GET", url, NULL, NULL, out, sizeof out, 5000).status == 200);
    const char *b, *e;
    assert(seatapi_json_span(out, "presences", &b, &e));
    snprintf(want, sizeof want, "\"%s\"", name);
    const char *at = strstr(b, want);
    return at && at < e;
}

static FriendsvcView g_v;
static const FriendsvcView *view(void) {
    friendsvc_view(&g_v);
    return &g_v;
}
static int build(int opened) { return fake_ui_build(MKW_UI_PAGE, "friends", opened, g_text, sizeof g_text); }
static void dump(void) { fake_ui_dump(g_text, sizeof g_text); }
static int has_toast(const char *title) {
    char want[200];
    static char text[16384];
    fake_ui_dump(text, sizeof text);
    snprintf(want, sizeof want, "\"%s\"", title);
    for (const char *p = text; (p = strstr(p, "toast ")) != NULL; p++) {
        const char *end = strchr(p, '\n');
        const char *at = strstr(p, want);
        if (at && end && at < end) return 1;
    }
    return 0;
}
static int nx_loaded(void) {
    NxView v;
    nextendo_view(&v);
    return v.loaded;
}
static int state_of(const char *name) {   // 2 playing, 1 online, 0 offline, -1 no such friend
    const FriendsvcView *v = view();
    for (int i = 0; i < v->list.nfriends; i++)
        if (!strcmp(v->list.friends[i].name, name)) return !strcmp(v->list.friends[i].state, "playing") ? 2 : !strcmp(v->list.friends[i].state, "online");
    return -1;
}
static void start(uint32_t host) {
    assert(fake_ui_api()->host == host);
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    WAIT(nx_loaded());
}
static void account(const char *name, const char *pin) {
    fake_ui_setting("play_on", "mkwmp");
    fake_ui_setting("server", g_server);
    fake_ui_setting("pin_name", name);
    fake_ui_setting("pin", pin);
    fake_ui_setting("consent18", "1");
    char json[64];
    snprintf(json, sizeof json, "{\"accept\":[\"%s\"]}", name);   // as the server has it
    fake_post(json);
}
// A press on the page that asks the server for something: built again once it ended.
static void act(void) {
    build(0);
    WAIT(!view()->busy && view()->note != FRIENDS_NOTE_NONE);
    build(0);
}

static void test_service(void) {
    char pin[SEATAPI_PIN_LEN + 1];
    const char *const extra[] = {"Ana", "Bia", "Dan", "Eva"};
    for (int i = 0; i < 4; i++) assert(seatapi_register_with(g_server, extra[i], "111111", pin).status == 201);

    // ---- PLAY goes to Nextendo Network (chosen: MKWMP is the default), nobody is signed in, no MKWMP server is asked
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    fake_ui_setting("play_on", "nextendo");
    friendsvc_set_pace(20, 100);   // a "second" is 100 ms here
    start(MKW_UI_HOST_LAUNCHER);
    WAIT(view()->state == FRIENDSVC_OTHER_NETWORK);
    build(1);
    EXPECT_HAS("card fr.locked \"Your Nextendo friends\" \"Link your Nextendo account to see your friends");
    EXPECT_NOT("section \"Friends\"");   // a drawer: the title is its header's
    assert(friendsvc_threads() == 1 && !friendsvc_act(FRIENDS_ADD, "!") && view()->note == FRIENDS_E_NAME_INVALID);
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/notifications", 1, g_text, sizeof g_text) >= 1);
    WAIT((fake_ui_build(MKW_UI_NAV_ITEM, "options/notifications", 0, g_text, sizeof g_text), strstr(g_text, "row_toggle")));
    EXPECT_HAS("text dim \"Link your Nextendo account to get friend notifications (Mods > MKWRecompMP > Options > Profile).\"\n");
    assert(fake_ui_close() == 1 && friendsvc_threads() == 0 && view()->state == FRIENDSVC_OFF);

    // ---- MKWMP servers, step by step: no server, no gamertag, no consent
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    fake_ui_setting("play_on", "mkwmp");
    start(MKW_UI_HOST_LAUNCHER);
    WAIT((build(1), strstr(g_text, "card fr.locked")));
    EXPECT_HAS("card fr.locked \"Friends live on an MKWRecompMP server\" \"Choose a server to add friends");
    fake_ui_setting("server", g_server);
    online_core_reload();
    WAIT((build(1), strstr(g_text, "Register your gamertag to add friends")));
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/notifications", 1, g_text, sizeof g_text) >= 1);
    WAIT((fake_ui_build(MKW_UI_NAV_ITEM, "options/notifications", 0, g_text, sizeof g_text), strstr(g_text, "row_toggle")));
    EXPECT_HAS("text dim \"Friend notifications need a server (Mods > MKWRecompMP > Options > Servers).\"\n");
    fake_ui_setting("pin_name", "Luz");
    fake_ui_setting("pin", "333333");
    online_core_reload();
    WAIT((build(1), strstr(g_text, "text warn \"Accept the server's privacy policy to see your friends")));
    assert(view()->state == FRIENDSVC_NO_CONSENT && !fake_present("Luz") && fake_gets() == 0);   // nothing was asked yet

    // ---- the consent: the sign-in and the first list. Luz has two friends, one online, and one request waiting.
    fake_post("{\"friends\":[[\"Luz\",\"Ana\"],[\"Luz\",\"Bia\"]],\"requests\":[[\"Dan\",\"Luz\"]],\"states\":{\"Ana\":\"online\"}}");
    fake_ui_setting("consent18", "1");
    build(1);   // a page that opens looks at the account again
    WAIT(view()->loaded);
    assert(view()->state == FRIENDSVC_ON && view()->online == 1 && view()->list.nfriends == 2 && view()->list.nincoming == 1 &&
           !strcmp(view()->name, "Luz") && fake_present("Luz"));
    build(0);
    // the drawer: no title and no count in the content (its header has both), then the old launcher's panel
    assert(!strncmp(g_text, "row_text fr.add ", 16));
    EXPECT_HAS("row_text fr.add \"Add a friend\" \"\" cap=17 flags=0 hint=\"Add a friend by gamertag\"\n" FAKE_PASTE("fr.add.paste")
               "button fr.add.go \"Add\" primary\n"
               "text dim \"Friends are kept on the server, and are your friends in the game.\"\n"
               "section \"REQUESTS" DOT "1\"\nlist_begin fr.in\n"
               "list_item fr.in.Dan \"Dan\" \"wants to be friends\" icon=avatar [Accept|Decline]\nlist_end\n"
               "section \"FRIENDS" DOT "1 ONLINE\"\nlist_begin fr.list\n"
               "list_item fr.f.Ana \"Ana\" \"Online\" icon=avatar [Remove Friend]\n"
               "list_item fr.f.Bia \"Bia\" \"Offline\" icon=avatar [Remove Friend]\nlist_end\n");
    EXPECT_NOT("SENT");
    // the same content is the entry Friends of the page "online", with its section and count (no drawer header there)
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/friends", 0, g_text, sizeof g_text) > 5);
    EXPECT_HAS("section \"Friends\"\ntext dim \"1 of 2 online\"\n");
    EXPECT_HAS("list_item fr.f.Ana \"Ana\" \"Online\" icon=avatar [Remove Friend]\n");
    // the badges: requests on the dock icon, the home bar's Y shortcut and the tab's entry; "1 of 2 online" in the
    // drawer's header; no side entry (the chip of before). No toast for the first list.
    WAIT((dump(), strstr(g_text, "page friends content \"Friends\" drawer icon=friends \"1 of 2 online\"\n")));
    EXPECT_HAS("nav online/friends \"Friends\" icon=friends order=20 badge=1\n");
    EXPECT_HAS("home friends dock \"Friends\" icon=friends page=friends order=0 badge=1 tone=info\n");
    EXPECT_HAS("home friends-y shortcut \"Friends\" icon=friends page=friends order=0 badge=1 button=y tone=info\n");
    EXPECT_NOT("friends-online");
    assert(fake_ui_count(MKW_UI_TOAST) == 0);
    // the game's own friend list reads the same list
    char buf[4096];
    const char *body = NULL;
    assert(friendsvc_local_request(buf, sizeof buf, &body) == 200 && body == buf);
    assert(!strcmp(buf, "{\"friends\":[{\"name\":\"Ana\",\"online\":true},{\"name\":\"Bia\",\"online\":false}]}"));

    // ---- the long poll: a change comes without asking, and notifies
    int gets = fake_gets();
    plat_sleep_ms(400);
    assert(fake_gets() - gets <= 1);   // held by the server, not asked again and again
    fake_post("{\"states\":{\"Bia\":\"playing\"},\"requests\":[[\"Rafa\",\"Luz\"]]}");
    WAIT(state_of("Bia") == 2 && view()->list.nincoming == 2);
    WAIT(has_toast("Bia is playing") && has_toast("Rafa wants to be your friend"));
    assert(!has_toast("Ana is online") && fake_ui_count(MKW_UI_TOAST) == 2);
    dump();
    EXPECT_HAS(" ok \"Bia is playing\" \"Your friend is in MKW online.\"\n");
    EXPECT_HAS(" info \"Rafa wants to be your friend\" \"Open Friends to accept or decline.\"\n");
    WAIT((dump(), strstr(g_text, "home friends-y shortcut \"Friends\" icon=friends page=friends order=0 badge=2 button=y tone=info\n")));
    WAIT((dump(), strstr(g_text, "page friends content \"Friends\" drawer icon=friends \"2 of 2 online\"\n")));
    EXPECT_HAS("home friends dock \"Friends\" icon=friends page=friends order=0 badge=2 tone=info\n");
    build(0);
    EXPECT_HAS("list_item fr.f.Bia \"Bia\" \"Racing\" icon=avatar [Remove Friend]\nlist_item fr.f.Ana \"Ana\" \"Online\"");

    // ---- an Identity Provider says the game: its name, or that it is another one
    fake_post("{\"states\":{\"Ana\":\"playing\"},\"games\":{\"Ana\":[\"starfoxmp\",\"StarFox\"]}}");
    WAIT(has_toast("Ana is playing StarFox"));
    dump();
    EXPECT_NOT("\"Ana is playing StarFox\" \"Your friend is in MKW online.\"");
    WAIT((build(0), strstr(g_text, "list_item fr.f.Ana \"Ana\" \"Playing StarFox\" icon=avatar")));
    fake_post("{\"states\":{\"Ana\":\"online\"}}");
    WAIT(state_of("Ana") == 1);
    fake_post("{\"states\":{\"Bia\":\"playing\"},\"games\":{\"Bia\":[\"mkwmp\",\"MKW\"]}}");
    WAIT((build(0), strstr(g_text, "list_item fr.f.Bia \"Bia\" \"Playing MKW\" icon=avatar")));
    fake_post("{\"states\":{\"Bia\":\"playing\"},\"games\":{\"Bia\":[\"another-game\"]}}");
    WAIT((build(0), strstr(g_text, "list_item fr.f.Bia \"Bia\" \"Playing\" icon=avatar")));

    // ---- Options > Notifications: the switches are the settings the service reads
#define NOTIFY(opened) fake_ui_build(MKW_UI_NAV_ITEM, "options/notifications", opened, g_text, sizeof g_text)
    NOTIFY(1);
    WAIT((NOTIFY(0), strstr(g_text, "row_toggle")));
    EXPECT_HAS("section \"Notifications\"\ntext normal \"Notify Me When\"\n"
               "row_toggle ntf.online \"A friend comes online\" on\n"
               "row_toggle ntf.playing \"A friend starts playing\" on\n"
               "row_toggle ntf.requests \"Someone sends me a friend request\" on\n"
               "row_action ntf.test \"Show a Test Notification\"\n");
    fake_ui_value_int("ntf.online", 0);
    NOTIFY(0);
    EXPECT_HAS("row_toggle ntf.online \"A friend comes online\" off\n");
    WAIT(fake_ui_setting_is("notify_online", "0"));
    fake_post("{\"states\":{\"Ana\":\"offline\"}}");
    WAIT(state_of("Ana") == 0);
    fake_post("{\"states\":{\"Ana\":\"online\"}}");
    WAIT(state_of("Ana") == 1);
    plat_sleep_ms(50);
    assert(!has_toast("Ana is online"));   // switched off
    fake_ui_value_int("ntf.online", 1);
    NOTIFY(0);
    WAIT(fake_ui_setting_is("notify_online", "1"));
    fake_post("{\"states\":{\"Ana\":\"offline\"}}");
    WAIT(state_of("Ana") == 0);
    fake_post("{\"states\":{\"Ana\":\"online\"}}");
    WAIT(has_toast("Ana is online"));
    int toasts = fake_ui_count(MKW_UI_TOAST);
    fake_post("{\"states\":{\"Ana\":\"offline\"}}");
    WAIT(state_of("Ana") == 0);
    fake_post("{\"states\":{\"Ana\":\"online\"}}");
    WAIT(state_of("Ana") == 1);
    plat_sleep_ms(50);
    assert(fake_ui_count(MKW_UI_TOAST) == toasts);   // within five minutes: quiet
    // the switches as the settings have them when the page opens, and the test
    fake_ui_setting("notify_requests", "0");
    NOTIFY(1);
    WAIT((NOTIFY(0), strstr(g_text, "row_toggle ntf.requests \"Someone sends me a friend request\" off\n")));
    fake_ui_setting("notify_requests", "1");
    fake_ui_press("ntf.test");
    NOTIFY(0);
    assert(has_toast("Luna is online"));

    // ---- actions from the page
    fake_ui_press_action("fr.in.Dan", 0);
    act();
    EXPECT_HAS("text ok \"You and Dan are friends now.\"\n");
    WAIT(state_of("Dan") == 0);
    fake_ui_press_action("fr.in.Rafa", 1);
    act();
    EXPECT_HAS("text ok \"Request from Rafa declined.\"\n");
    WAIT(view()->list.nincoming == 0);
    build(0);
    EXPECT_NOT("REQUESTS");
    // add: a name that is none, one nobody has, the player's own, a friend, then a real one
    fake_ui_value_text("fr.add", "no way!");
    build(0);
    build(0);
    EXPECT_HAS("row_text fr.add \"Add a friend\" \"noway!\" cap=17");   // a gamertag has no spaces
    gets = fake_gets();
    fake_ui_press("fr.add.go");
    build(0);
    build(0);
    EXPECT_HAS("text error \"3-16 letters, digits, - or _ (no spaces)\"\n");
    assert(!view()->busy);
    static const struct { const char *typed, *line; } kAdds[] = {
        {"Nobody", "text error \"Nobody has that gamertag on this server.\"\n"},
        {"luz", "text error \"That is your own gamertag.\"\n"},
        {"Ana", "text error \"You are friends already.\"\n"},
        {"Eva", "text ok \"Request sent to Eva.\"\n"},
        {"Eva", "text error \"You already asked them. They have to accept.\"\n"},
    };
    for (size_t i = 0; i < sizeof kAdds / sizeof kAdds[0]; i++) {
        fake_ui_value_text("fr.add", kAdds[i].typed);
        build(0);
        fake_ui_press("fr.add.go");
        act();
        EXPECT_HAS(kAdds[i].line);
    }
    EXPECT_HAS("row_text fr.add \"Add a friend\" \"\" cap=17");   // sent: the field is empty again
    WAIT((build(0), strstr(g_text, "section \"SENT" DOT "1\"\nlist_begin fr.out\nlist_item fr.out.Eva \"Eva\" \"request sent\" icon=avatar [Cancel]\nlist_end\n")));
    fake_ui_press_action("fr.out.Eva", 0);
    act();
    EXPECT_HAS("text ok \"Request to Eva cancelled.\"\n");
    WAIT(view()->list.noutgoing == 0);
    // someone who asked first: adding them accepts
    fake_post("{\"requests\":[[\"Eva\",\"Luz\"]]}");
    WAIT(view()->list.nincoming == 1);
    fake_ui_value_text("fr.add", "Eva");
    build(0);
    fake_ui_press("fr.add.go");
    act();
    EXPECT_HAS("text ok \"You and Eva are friends now.\"\n");
    WAIT(state_of("Eva") == 0);
    // remove asks for a second press
    fake_ui_press_action("fr.f.Eva", 0);
    build(0);
    build(0);
    EXPECT_HAS("list_item fr.f.Eva \"Eva\" \"Offline\" icon=avatar [Press again to remove]\n");
    assert(state_of("Eva") == 0 && !view()->busy);
    fake_ui_press_action("fr.f.Eva", 0);
    act();
    EXPECT_HAS("text ok \"Eva removed from your friends.\"\n");
    WAIT(state_of("Eva") == -1);
    build(1);   // the page opened again: the last outcome is gone
    EXPECT_HAS("text dim \"Friends are kept on the server, and are your friends in the game.\"\n");

    // ---- too many requests: the wait the server asked for is kept, then the list comes again
    fake_post("{\"fail\":{\"status\":429,\"code\":\"RATE_LIMITED\",\"retry\":8,\"count\":1}}");
    WAIT(view()->state == FRIENDSVC_WAITING);
    assert(view()->note == FRIENDS_E_RATE_LIMITED && view()->note_seconds == 8 && view()->loaded);
    build(0);
    EXPECT_HAS("text error \"Too many tries. Wait 1 min, then try again.\"\n");
    EXPECT_HAS("list_item fr.f.Ana");   // the last list stays
    gets = fake_gets();
    plat_sleep_ms(400);
    assert(fake_gets() == gets);         // 8 "seconds": nothing is asked meanwhile
    WAIT(view()->state == FRIENDSVC_ON && view()->note == FRIENDS_NOTE_NONE);
    // a server in trouble: tried again by itself, the list kept
    fake_post("{\"fail\":{\"status\":503,\"code\":\"REGISTRY_ERROR\",\"retry\":0,\"count\":1}}");
    WAIT(view()->state == FRIENDSVC_WAITING && view()->note == FRIENDS_E_UNREACHABLE);
    WAIT(view()->state == FRIENDSVC_ON && view()->note == FRIENDS_NOTE_NONE && view()->loaded);

    // ---- another account in the settings: the first one's presence ends, the other's list comes
    fake_post("{\"friends\":[[\"Rafa\",\"Bia\"]]}");
    fake_ui_setting("pin_name", "Rafa");
    fake_ui_setting("pin", "222222");
    build(1);
    WAIT(view()->loaded && !strcmp(view()->name, "Rafa"));
    assert(view()->list.nfriends == 1 && !strcmp(view()->list.friends[0].name, "Bia") && fake_present("Rafa"));
    WAIT(!fake_present("Luz"));
    // a PIN the server does not take: said, and not tried in a loop
    fake_ui_setting("pin", "999999");
    build(1);
    WAIT(view()->state == FRIENDSVC_WAITING && view()->note == FRIENDS_E_PIN_WRONG);
    build(0);
    EXPECT_HAS("text error \"The server does not take the saved PIN. Check it in Mods > MKWRecompMP > Options > Profile.\"\n");
    assert(!fake_present("Rafa"));
    fake_ui_setting("pin", "222222");
    build(1);
    WAIT(view()->loaded && view()->state == FRIENDSVC_ON && fake_present("Rafa"));

    // ---- the stop: the presence is ended, which lets the held poll go; nothing is left
    plat_sleep_ms(300);   // the poll is being held now
    uint64_t t0 = plat_ms();
    assert(fake_ui_close() == 1);
    uint64_t took = plat_ms() - t0;
    assert(friendsvc_threads() == 0 && online_core_threads() == 0 && nextendo_service_threads() == 0);
    assert(!fake_present("Rafa") && view()->state == FRIENDSVC_OFF && !view()->loaded);
    if (took >= 2000) fprintf(stderr, "the stop took %u ms\n", (unsigned)took);
    assert(took < 2000);
    assert(friendsvc_local_request(buf, sizeof buf, &body) == 503 && !friendsvc_act(FRIENDS_ADD, "Ana"));
    printf("service: sign-in, first list, long poll, toasts and switches, badges, actions, 429, another account, stop in %u ms\n",
           (unsigned)took);

    // ---- 20 starts and stops, some in the middle of the sign-in
    for (int i = 0; i < 20; i++) {
        fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
        account("Luz", "333333");
        assert(mkwmp_ui_start(fake_ui_api(), "test") && friendsvc_threads() == 1);
        if (i % 4 == 0) WAIT(view()->loaded);
        else if (i % 4 == 1) plat_sleep_ms((uint32_t)i);
        assert(fake_ui_close() == 1 && friendsvc_threads() == 0 && online_core_threads() == 0);
    }
    WAIT(!fake_present("Luz"));
    printf("service: 20 starts and stops leave no thread and no presence\n");

    // ---- the game's process: it signs in again, the page is the same, the game's friend list waits for the first list
    fake_ui_reset(MKW_UI_HOST_GAME, NULL);
    account("Luz", "333333");
    start(MKW_UI_HOST_GAME);
    int status = friendsvc_local_request(buf, sizeof buf, &body);
    assert(status == 503 || status == 200);
    WAIT(view()->loaded);
    assert(friendsvc_local_request(buf, sizeof buf, &body) == 200 && strstr(buf, "{\"name\":\"Ana\",\"online\":true}"));
    build(1);
    EXPECT_HAS("list_item fr.f.Ana \"Ana\" \"Online\" icon=avatar [Remove Friend]\n");
    assert(fake_ui_close() == 1 && friendsvc_threads() == 0);
    WAIT(!fake_present("Luz"));
    printf("service: the game's process signs in again and ends its presence when the game ends\n");
}

// ---- the Nextendo variant, from a list made here
static NxView g_nx_account;
static NxFriendsView g_nx_view;
static void build_nx(const MkwUiBuilder *b, void *user) {
    (void)user;
    mkwmp_page_friends_build_nx(b, &g_nx_account, &g_nx_view);
}
static NxPerson person(int64_t pid, const char *name, const char *code, int state, int favorite) {
    NxPerson p = {.pid = pid, .state = state, .favorite = favorite};
    snprintf(p.name, sizeof p.name, "%s", name);
    snprintf(p.friend_code, sizeof p.friend_code, "%s", code);
    return p;
}
static int nx_build(int opened) { return fake_ui_build(MKW_UI_PAGE, "nxtest", opened, g_text, sizeof g_text); }

static void test_nextendo_variant(void) {
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    start(MKW_UI_HOST_LAUNCHER);
    assert(ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "nxtest", .title = "t", .build = build_nx}));
    // not signed in
    assert(nx_build(1) == 1);
    EXPECT_HAS("card fr.locked \"Your Nextendo friends\"");
    // signed in, the list on its way
    g_nx_account.linked = 1, g_nx_account.mode = 1, g_nx_account.play_on = NX_PLAY_NEXTENDO;
    snprintf(g_nx_account.username, sizeof g_nx_account.username, "luz");
    snprintf(g_nx_account.friend_code, sizeof g_nx_account.friend_code, "SW-1111-2222-3333");
    g_nx_view.on = 1, g_nx_view.rev = 1;
    nx_build(1);
    EXPECT_HAS("row_action fr.nx.code \"Your friend code\" \"SW-1111-2222-3333\"\n"
               "row_text fr.add \"Add a friend\" \"\" cap=40 flags=0 hint=\"Add a friend by friend code\"\n" FAKE_PASTE("fr.add.paste")
               "button fr.add.go \"Add\" primary\nbusy \"Loading your friends...\"\n");
    EXPECT_NOT("list_begin");
    // the lists
    NxFriendList *l = &g_nx_view.list;
    l->friends[0] = person(11, "Zed", "SW-0000-0000-0011", NX_STATE_OFFLINE, 0);
    l->friends[1] = person(12, "bea", "SW-0000-0000-0012", NX_STATE_ONLINE, 0);
    l->friends[2] = person(13, "Ana", "SW-0000-0000-0013", NX_STATE_ONLINE, 1);
    l->friends[3] = person(14, "Kim", "SW-0000-0000-0014", NX_STATE_PLAYING, 0);
    snprintf(l->friends[3].game, sizeof l->friends[3].game, "MKW");
    snprintf(l->friends[3].detail, sizeof l->friends[3].detail, "Online");
    l->friends[4] = person(15, "Old", "", NX_STATE_ONLINE, 0);
    l->friends[4].banned = 1;
    l->n_friends = 5;
    l->incoming[0] = person(21, "", "SW-0000-0000-0021", 0, 0);
    l->n_incoming = 1;
    l->sent[0] = person(31, "Sol", "", 0, 0);
    l->n_sent = 1;
    g_nx_view.recent[0] = person(41, "Met", "SW-0000-0000-0041", 0, 0);
    g_nx_view.recent[1] = person(42, "NoCode", "", 0, 0);
    g_nx_view.n_recent = 2;
    g_nx_view.loaded = 1, g_nx_view.rev = 2;
    nx_build(0);
    EXPECT_HAS("text dim \"3 of 5 online\"\n");
    EXPECT_HAS("text dim \"These are your Nextendo friends. Add someone by their friend code.\"\n"
               "section \"REQUESTS" DOT "1\"\nlist_begin fr.in\n"
               "list_item fr.nxin.21 \"SW-0000-0000-0021\" \"wants to be friends\" icon=avatar [Accept|Decline]\nlist_end\n"
               "section \"FRIENDS" DOT "3 ONLINE\"\nlist_begin fr.list\n"
               "list_item fr.nx.14 \"Kim\" \"Playing MKW" DOT "Online\" icon=avatar [Add to Favorites|Remove Friend|Block]\n"
               "list_item fr.nx.13 \"Ana\" \"Favorite" DOT "Online\" icon=avatar [Remove from Favorites|Remove Friend|Block]\n"
               "list_item fr.nx.12 \"bea\" \"Online\" icon=avatar [Add to Favorites|Remove Friend|Block]\n"
               "list_item fr.nx.15 \"Old\" \"Account closed\" icon=avatar [Add to Favorites|Remove Friend|Block]\n"
               "list_item fr.nx.11 \"Zed\" \"Offline\" icon=avatar [Add to Favorites|Remove Friend|Block]\nlist_end\n"
               "section \"SENT" DOT "1\"\nlist_begin fr.out\nlist_item fr.nxout.31 \"Sol\" \"request sent\" icon=avatar\nlist_end\n"
               "section \"PLAYERS YOU MET" DOT "2\"\nlist_begin fr.met\n"
               "list_item fr.nxmet.41 \"Met\" \"SW-0000-0000-0041\" icon=avatar [Add]\n"
               "list_item fr.nxmet.42 \"NoCode\" \"\" icon=avatar\nlist_end\n");
    // something typed that is no friend code; Block asks for a second press; a note of the network's
    fake_ui_value_text("fr.add", "hello");
    nx_build(0);
    fake_ui_press("fr.add.go");
    nx_build(0);
    nx_build(0);
    EXPECT_HAS("text error \"A friend code looks like SW-1234-5678-9012.\"\n");
    fake_ui_press_action("fr.nx.12", 2);
    nx_build(0);
    nx_build(0);
    EXPECT_HAS("list_item fr.nx.12 \"bea\" \"Online\" icon=avatar [Add to Favorites|Remove Friend|Press again to block]\n");
    fake_ui_press_action("fr.nx.14", 1);   // another item's Remove: the armed one is this one now
    nx_build(0);
    nx_build(0);
    EXPECT_HAS("list_item fr.nx.14 \"Kim\" \"Playing MKW" DOT "Online\" icon=avatar [Add to Favorites|Press again to remove|Block]\n");
    EXPECT_HAS("list_item fr.nx.12 \"bea\" \"Online\" icon=avatar [Add to Favorites|Remove Friend|Block]\n");
    fake_ui_value_text("fr.add", "");   // typing takes the page's own line away
    nx_build(0);
    snprintf(g_nx_view.note, sizeof g_nx_view.note, "That friend code is nobody's.");
    g_nx_view.note_error = 1, g_nx_view.rev = 3;
    nx_build(1);
    EXPECT_HAS("text error \"That friend code is nobody's.\"\n");
    // more friends than a build holds: the rest is a count
    g_nx_view.note[0] = 0;
    for (int i = 0; i < NX_FRIENDS_MAX; i++) {
        char name[32];
        snprintf(name, sizeof name, "p%03d", i);
        l->friends[i] = person(1000 + i, name, "", NX_STATE_OFFLINE, 0);
    }
    l->n_friends = NX_FRIENDS_MAX, g_nx_view.rev = 4;
    int n = nx_build(1);
    assert(n < 512);
    EXPECT_HAS("list_item fr.nx.1249 \"p249\" \"Offline\" icon=avatar [Add to Favorites|Remove Friend|Block]\nlist_end\ntext dim \"and 50 more\"\n");
    EXPECT_NOT("fr.nx.1250");
    assert(fake_ui_close() == 1 && friendsvc_threads() == 0);
    printf("nextendo variant: locked, loading, the four lists in their order, the second press, the cap of a build\n");
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    test_watch();
    test_notes();
    if (argc != 3 || strncmp(argv[1], "http://127.0.0.1:", 17)) {
        fprintf(stderr, "usage: test_friendsvc http://127.0.0.1:<port of tests/fake_seat.py> <an empty folder>\n");
        return 2;
    }
    g_server = argv[1];
    nextendo_auth_set_origin(DEAD);        // never the real provider
    nextendo_auth_set_data_dir(argv[2]);   // nor the user's own files
    test_service();
    test_nextendo_variant();
    printf("test_friendsvc: OK\n");
    return 0;
}
