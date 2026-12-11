// The page "online" behind the overlay's tab (work package M5 of docs/native-ui/PHASE3-MOD-ONLINE.md):
// ui/page_online.c against the fake "ui" extension (fake_ui.h), with a fake seat server on 127.0.0.1 for the friends
// service that runs beside it (tests/fake_seat.py: its address is the first argument, an empty folder the second).
//
//   python native/probe/build_plugin.py --test-ui        (also part of --test on Linux)
//
//   - Status in the start screen: each network with nothing set up, no server, no gamertag, no consent, ready;
//   - Status in the game, a snapshot per seat state: none, in line (the toast replaced in place as the line moves),
//     seated (with and without a room), refused (the server's code in the page's words), not reachable, given back;
//   - the hacks card, there and gone;
//   - the entries that come later, and the registrations.
// The seat itself is the game's (seatd.c): the page is told. Nothing here talks to a real server.
#undef NDEBUG
#include "../src/plat_http.h"
#include "fake_ui.h"

#include "../src/online/core.h"
#include "../src/online/friendsvc.h"
#include "../src/online/nextendo_auth.h"
#include "../src/plat.h"
#include "../src/ui/page_online.h"
#include "../src/ui/ui.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static char g_text[16384];
static char g_host[64];

#define EXPECT_TEXT(got, want)                                                                 \
    do {                                                                                       \
        if (strcmp((got), (want))) {                                                           \
            fprintf(stderr, "%s:%d: got\n%s\nwanted\n%s\n", __FILE__, __LINE__, (got), (want)); \
            assert(!"the text differs");                                                       \
        }                                                                                      \
    } while (0)

static int build(void) { return fake_ui_build(MKW_UI_NAV_ITEM, "online/status", 0, g_text, sizeof g_text); }
static void ready(void) {   // the settings read by the core and by the other network's service
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until; plat_sleep_ms(2)) {
        build();
        if (!strstr(g_text, "busy \"Reading...\"")) return;
    }
    assert(!"the settings were not read");
}
static void expect_status(const char *rest) {
    char want[4096];
    snprintf(want, sizeof want, "section \"Status\"\n%s", rest);
    build();
    EXPECT_TEXT(g_text, want);
}
static int toast_is(const char *line) {
    static char text[16384];
    fake_ui_dump(text, sizeof text);
    return strstr(text, line) != NULL;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 3 || strncmp(argv[1], "http://127.0.0.1:", 17)) {
        fprintf(stderr, "usage: test_page_online http://127.0.0.1:<port of tests/fake_seat.py> <an empty folder>\n");
        return 2;
    }
    const char *server = argv[1];
    snprintf(g_host, sizeof g_host, "%s", server + 7);
    nextendo_auth_set_origin("http://127.0.0.1:9");   // never the real provider
    nextendo_auth_set_data_dir(argv[2]);
    friendsvc_set_pace(20, 100);
    char want[4096];

    // ---- the start screen. PLAY goes to Nextendo Network (chosen: unset means MKWMP), nobody is signed in
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    fake_ui_setting("play_on", "nextendo");
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    assert(fake_ui_has(MKW_UI_TAB, "online") && fake_ui_has(MKW_UI_NAV_ITEM, "online/status") &&
           fake_ui_has(MKW_UI_NAV_ITEM, "online/friends") && fake_ui_has(MKW_UI_NAV_ITEM, "online/lobby") &&
           fake_ui_has(MKW_UI_NAV_ITEM, "online/races") && fake_ui_has(MKW_UI_NAV_ITEM, "online/voice"));
    ready();
    expect_status("card on.network \"Nextendo Network\" \"Not linked. Link a Nextendo account from Mods > MKWRecompMP > Options > Profile.\" icon=globe warn\n"
                  "text dim \"Online play goes to Nextendo Network. No MKWRecompMP server is contacted.\"\n");
    // a seat told while the game goes to the other network is not shown; the hacks card is
    mkwmp_online_hacks("Turbo is on: online play is off while mkw-recomp's hacks are on. Turn it off in Settings > Hacks, then choose Online Play again.");
    build();
    assert(strstr(g_text, "card on.hacks \"Online play is off\" \"Turbo is on: online play is off while mkw-recomp's hacks are on. Turn it "
                          "off in Settings > Hacks, then choose Online Play again.\" icon=shield error\n"));
    mkwmp_online_hacks(NULL);
    build();
    assert(!strstr(g_text, "on.hacks"));
    // the entries that come with later packages
    // (Current Lobby and Previous Races are M6's now: tests/test_lobby.c; here only that they are the page's entries)
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/lobby", 1, g_text, sizeof g_text) >= 2 && strstr(g_text, "section \"Current Lobby\"\n"));
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/races", 1, g_text, sizeof g_text) >= 2 && strstr(g_text, "section \"Previous Races\"\n"));
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/voice", 1, g_text, sizeof g_text) == 3 && strstr(g_text, "section \"Voice\"\n"));
    assert(fake_ui_close() == 1);

    // ---- MKWMP servers in the start screen: no server, no gamertag, no consent, ready
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    fake_ui_setting("play_on", "mkwmp");
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    ready();
    expect_status("card on.network \"No server chosen\" \"You play offline. Choose a server in Mods > MKWRecompMP > Options > Servers.\" icon=globe warn\n");
    fake_ui_setting("server", server);
    online_core_reload();
    snprintf(want, sizeof want, "card on.network \"%s\" \"No gamertag yet. Register one in Mods > MKWRecompMP > Options > Profile.\" icon=globe warn\n", g_host);
    for (int i = 0; i < 5000 && (build(), !strstr(g_text, g_host)); i++) plat_sleep_ms(2);
    expect_status(want);
    fake_ui_setting("pin_name", "Luz");
    fake_ui_setting("pin", "333333");
    online_core_reload();
    for (int i = 0; i < 5000 && (build(), !strstr(g_text, "privacy")); i++) plat_sleep_ms(2);
    snprintf(want, sizeof want, "card on.network \"%s\" \"Accept the server's privacy policy to play online (Mods > MKWRecompMP > Options > Privacy).\" icon=globe warn\n", g_host);
    expect_status(want);
    fake_ui_setting("consent18", "1");
    online_core_reload();
    for (int i = 0; i < 5000 && (build(), !strstr(g_text, "on.seat")); i++) plat_sleep_ms(2);
    snprintf(want, sizeof want, "card on.network \"%s\" \"Gamertag: Luz\" icon=globe normal\n"
             "card on.seat \"No seat yet\" \"A seat is taken when you choose Online Play in the game.\" icon=signal normal\n", g_host);
    expect_status(want);
    // the start screen never shows a seat (the game's process takes it), whatever was told
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_SEATED, .total = 24});
    expect_status(want);
    mkwmp_online_seat(NULL);
    assert(!strstr(g_text, "cannot change them while it runs"));
    assert(fake_ui_close() == 1);
    printf("status (start screen): each network with nothing set up, no server, no gamertag, no consent, ready\n");

    // ---- the game: a snapshot per seat state
    fake_ui_reset(MKW_UI_HOST_GAME, NULL);
    fake_ui_setting("play_on", "mkwmp");
    fake_ui_setting("server", server);
    fake_ui_setting("pin_name", "Luz");
    fake_ui_setting("pin", "333333");
    fake_ui_setting("consent18", "1");
    {   // as the server has it
        char url[160], out[64];
        snprintf(url, sizeof url, "%s/test/v1/config", server);
        assert(plat_http("POST", url, NULL, "{\"accept\":[\"Luz\"]}", out, sizeof out, 5000).status == 204);
    }
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    ready();
    char head[512];
    snprintf(head, sizeof head, "card on.network \"%s\" \"Gamertag: Luz\" icon=globe normal\n", g_host);
#define IN_GAME "text dim \"The network and the server are chosen in the start screen. The game cannot change them while it runs.\"\n"
#define SEAT(card) (snprintf(want, sizeof want, "%s%s" IN_GAME, head, card), expect_status(want))
    SEAT("card on.seat \"No seat yet\" \"A seat is taken when you choose Online Play.\" icon=signal normal\n");
    assert(fake_ui_count(MKW_UI_TOAST) == 0);
    // in line: one toast, replaced in place as the line moves
    uint32_t inv = fake_ui_invalidations();
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_QUEUED, .position = 3, .total = 24});
    assert(fake_ui_invalidations() > inv);
    SEAT("card on.seat \"In line: place 3\" \"All 24 seats are taken. You get one as soon as it is free.\" icon=signal info\n");
    assert(toast_is("toast seat info \"In line for a seat\" \"You are #3 in line (24 seats).\"\n") && fake_ui_count(MKW_UI_TOAST) == 1);
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_QUEUED, .position = 3, .total = 24});   // the same again: said once
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_QUEUED, .position = 2, .total = 24});
    SEAT("card on.seat \"In line: place 2\" \"All 24 seats are taken. You get one as soon as it is free.\" icon=signal info\n");
    assert(toast_is("toast seat info \"In line for a seat\" \"You are #2 in line (24 seats).\"\n") && fake_ui_count(MKW_UI_TOAST) == 1);
    // seated: the same toast becomes "connected"; the heartbeats after it say nothing
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_SEATED, .total = 24});
    SEAT("card on.seat \"You have a seat\" \"24 seats on this server.\" icon=signal ok\n");
    assert(toast_is("toast seat ok \"Connected\" \"You have a seat on the server.\"\n") && fake_ui_count(MKW_UI_TOAST) == 1);
    inv = fake_ui_invalidations();
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_SEATED, .total = 24});
    assert(fake_ui_invalidations() == inv);
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_SEATED, .total = 24, .room_players = 3});
    SEAT("card on.seat \"You have a seat\" \"In a room with 3 players. 24 seats on this server.\" icon=signal ok\n");
    // the server does not answer a heartbeat, then does again
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_UNAVAILABLE, .code = "OFFLINE", .message = "no answer"});
    SEAT("card on.seat \"The server cannot be reached\" \"You play offline until it answers again.\" icon=signal warn\n");
    assert(toast_is("toast seat warn \"Server not reachable\" \"You play offline until it answers again.\"\n"));
    // refused: the server's code in the page's words; one it has no words for, in the server's own
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_REFUSED, .code = "PIN_WRONG", .message = "pin wrong"});
    SEAT("card on.seat \"The server refused the seat\" \"Wrong PIN for this gamertag. Check it in Mods > MKWRecompMP > Options > Profile.\" icon=signal error\n");
    assert(toast_is("toast seat error \"The server refused the seat\" \"Wrong PIN for this gamertag. Check it in Mods > MKWRecompMP > Options > Profile.\"\n"));
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_REFUSED, .code = "NAME_TAKEN", .message = "name taken"});
    SEAT("card on.seat \"The server refused the seat\" \"This gamertag is already online from somewhere else.\" icon=signal error\n");
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_REFUSED, .code = "HTTP_403", .message = "the server is closed for the night"});
    SEAT("card on.seat \"The server refused the seat\" \"the server is closed for the night\" icon=signal error\n");
    assert(fake_ui_count(MKW_UI_TOAST) == 1);   // every one of them was the one toast "seat"
    // the hacks card under the seat's
    mkwmp_online_hacks("Same randomness every time is on: online play is off while mkw-recomp's hacks are on. Turn it off in Settings > Hacks, then start the game again.");
    SEAT("card on.seat \"The server refused the seat\" \"the server is closed for the night\" icon=signal error\n"
         "card on.hacks \"Online play is off\" \"Same randomness every time is on: online play is off while mkw-recomp's hacks are on. "
         "Turn it off in Settings > Hacks, then start the game again.\" icon=shield error\n");
    mkwmp_online_hacks("");
    // the game ends
    mkwmp_online_seat(NULL);
    SEAT("card on.seat \"No seat yet\" \"A seat is taken when you choose Online Play.\" icon=signal normal\n");
    assert(fake_ui_close() == 1 && friendsvc_threads() == 0 && online_core_threads() == 0);
    assert(!ui_toast(MKW_UI_TONE_INFO, "seat", "late", NULL));
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_QUEUED, .position = 1, .total = 2});   // told after the close: nothing breaks
    mkwmp_online_seat(NULL);
    printf("status (game): none, in line with one toast replaced in place, seated, a room, unreachable, refused, the hacks card\n");
    printf("test_page_online: OK\n");
    return 0;
}
