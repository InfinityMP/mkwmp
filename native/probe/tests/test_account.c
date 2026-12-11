// The account without a launcher (work package M1 of docs/native-ui/PHASE3-MOD-ONLINE.md): online/account.c,
// seatapi.c's additions and Options > Profile (ui/page_profile.c), against the fake "ui" extension (fake_ui.h) and a
// fake seat server on 127.0.0.1 (tests/fake_seat.py; its address is the only argument). Runs on the host, Windows or
// Linux, with no runtime and no game:
//
//   python native/probe/build_plugin.py --test-ui        (also part of --test on Linux)
//
//   - pure: every error code of the seat server (rust/seat/src/http.rs) to its result and to the line the page
//     shows; every result has a line; the key a server's profile is kept under;
//   - seatapi.c: ping, profile_get, the sign-in's privacy fields, privacy_get, privacy_put;
//   - the page, by its descriptors: no account, a name that is no name, Register (the PIN shown once), Show PIN, the
//     check, each refusal of the server as the page words it, "I already have a PIN" (wrong, right, a purged profile
//     restored, one someone else took), a server that does not answer (the PIN kept), the PIN per server, the consent
//     the server keeps, Sign Out, Delete with its question, the game's process (nothing can be changed), and a close
//     in the middle of an action.
// The PIN is never in the core's snapshot, and nothing here talks to a real server.
#undef NDEBUG
#include "../src/ui/page_online.h"
#include "fake_ui.h"

#include "../src/online/account.h"
#include "../src/online/core.h"
#include "../src/online/servers.h"
#include "../src/plat.h"
#include "../src/plat_http.h"
#include "../src/seatapi.h"
#include "../src/ui/page_profile.h"
#include "../src/ui/ui.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEAD "http://127.0.0.1:9"   // nothing listens there: a server that does not answer
#define DOTS "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"

static char g_text[16384];
static const char *g_server;   // the fake seat server: http://127.0.0.1:port
static char g_host[64];        // 127.0.0.1:port

#define EXPECT_TEXT(got, want)                                                                 \
    do {                                                                                       \
        if (strcmp((got), (want))) {                                                           \
            fprintf(stderr, "%s:%d: got\n%s\nwanted\n%s\n", __FILE__, __LINE__, (got), (want)); \
            assert(!"the text differs");                                                       \
        }                                                                                      \
    } while (0)
#define EXPECT_HAS(line)                                                                                 \
    do {                                                                                                 \
        if (!strstr(g_text, (line))) {                                                                   \
            fprintf(stderr, "%s:%d: no line\n%s\nin\n%s\n", __FILE__, __LINE__, (line), g_text);         \
            assert(!"the page does not say it");                                                         \
        }                                                                                                \
    } while (0)

static OnlineSnapshot snap(void) {
    OnlineSnapshot s;
    online_core_snapshot(&s);
    return s;
}

static void wait_read(void) {
    for (uint64_t until = plat_ms() + 10000; plat_ms() < until; plat_sleep_ms(1))
        if (snap().account_read) return;
    assert(!"the account was not read");
}

// Waits until an action ended after seq (and none runs).
static void wait_done(uint32_t seq) {
    for (uint64_t until = plat_ms() + 30000; plat_ms() < until; plat_sleep_ms(1)) {
        OnlineSnapshot s = snap();
        if (s.acct.seq != seq && !s.acct.busy) return;
    }
    assert(!"the action did not end");
}

static int build(int opened) { return fake_ui_build(MKW_UI_NAV_ITEM, "options/profile", opened, g_text, sizeof g_text); }
static void press(const char *id) {
    fake_ui_press(id);
    build(0);
}
static void type(const char *id, const char *text) {
    fake_ui_value_text(id, text);
    build(0);
}
// A press that asks the server for something: built again once the worker is done.
static int act(const char *id) {
    uint32_t seq = snap().acct.seq;
    press(id);
    wait_done(seq);
    build(0);
    return snap().acct.result;
}
// The same for an action a test asks for itself.
static int done(int queued) {
    assert(queued);
    for (uint64_t until = plat_ms() + 30000; plat_ms() < until; plat_sleep_ms(1))
        if (!snap().acct.busy) {
            build(0);
            return snap().acct.result;
        }
    assert(!"the action did not end");
    return 0;
}

// A job that keeps the worker until the test lets go: what is queued behind it has not started.
static PlatEvent *g_hold;
static void job_hold(void *arg) {
    (void)arg;
    plat_event_wait(g_hold, 20000);
}

// Something that is the worker's to do, done there, and waited for.
static PlatEvent *g_ran;
static char g_listed[ACCOUNT_SERVERS_MAX][256];
static int g_nlisted;
static void job_select(void *arg) {
    servers_on_selected(arg, "");
    plat_event_set(g_ran);
}
static void job_list(void *arg) {
    (void)arg;
    g_nlisted = account_servers(g_listed, ACCOUNT_SERVERS_MAX);
    plat_event_set(g_ran);
}
static void on_worker(void (*job)(void *), const char *arg) {
    if (!g_ran) g_ran = plat_event_new(0);
    assert(g_ran && online_core_post(job, (void *)(uintptr_t)arg) && plat_event_wait(g_ran, 20000));
}
static int listed(const char *server) {
    for (int i = 0; i < g_nlisted; i++)
        if (!strcmp(g_listed[i], server)) return 1;
    return 0;
}

static int setting_is(const char *key, const char *value) { return fake_ui_setting_is(key, value); }
static int setting_none(const char *key) {
    char v[8];
    return !fake_ui_api()->setting_get(fake_ui_api()->ctx, key, v, sizeof v);
}
static const char *slot_key(const char *server, const char *field) {
    static char key[64], slot[17];
    assert(account_server_key(server, slot));
    snprintf(key, sizeof key, "acct.%s.%s", slot, field);
    return key;
}
static void saved_pin(char out[16]) {
    out[0] = 0;
    fake_ui_api()->setting_get(fake_ui_api()->ctx, "pin", out, 16);
}

// The fake server's own switch (fake_seat.py POST /test/v1/config).
static void server_config(const char *json) {
    char url[128], out[64];
    snprintf(url, sizeof url, "%s/test/v1/config", g_server);
    assert(plat_http("POST", url, NULL, json, out, sizeof out, 5000).status == 204);
}

// ---- pure
static void test_pure(void) {
    // every error code a seat server answers an account call with (rust/seat/src/http.rs), to its result and its line
    static const struct { int status; const char *code; int op, result; const char *line; } codes[] = {
        {400, "NAME_INVALID", ACCOUNT_OP_REGISTER, ACCOUNT_E_NAME_INVALID, "3-16 letters, digits, - or _ (no spaces)"},
        {409, "NAME_REGISTERED", ACCOUNT_OP_REGISTER, ACCOUNT_E_NAME_TAKEN, "That gamertag is registered. If it's yours, enter its PIN."},
        {409, "NAME_REGISTERED", ACCOUNT_OP_USE_PIN, ACCOUNT_E_EXPIRED_TAKEN, "Nia expired on the server and someone else registered it: pick another gamertag"},
        {409, "NAME_REGISTERED", ACCOUNT_OP_CHECK, ACCOUNT_E_EXPIRED_TAKEN, "Nia expired on the server and someone else registered it: pick another gamertag"},
        {403, "NAME_RESERVED", ACCOUNT_OP_REGISTER, ACCOUNT_E_NAME_RESERVED, "That gamertag is set aside on this server. If it is yours, enter its PIN."},
        {401, "PIN_WRONG", ACCOUNT_OP_USE_PIN, ACCOUNT_E_PIN_WRONG, "Wrong PIN for this gamertag"},
        {401, "PIN_WRONG", ACCOUNT_OP_DELETE, ACCOUNT_E_PIN_WRONG, "Wrong PIN for this gamertag"},
        {404, "PROFILE_NOT_FOUND", ACCOUNT_OP_CHECK, ACCOUNT_E_NOT_REGISTERED, "Register this gamertag first"},
        {403, "BANNED", ACCOUNT_OP_REGISTER, ACCOUNT_E_BANNED, "This server does not let this gamertag or this connection in (banned)."},
        {403, "BANNED", ACCOUNT_OP_DELETE, ACCOUNT_E_BANNED, "This server does not let this gamertag or this connection in (banned)."},
        {429, "RATE_LIMITED", ACCOUNT_OP_USE_PIN, ACCOUNT_E_RATE_LIMITED, "Too many tries. Wait 15 min, then try again."},
        {429, "HTTP_429", ACCOUNT_OP_REGISTER, ACCOUNT_E_RATE_LIMITED, "Too many tries. Wait 15 min, then try again."},
        {409, "NAME_TAKEN", ACCOUNT_OP_CHECK, ACCOUNT_E_NAME_IN_USE, "This gamertag is online from somewhere else right now."},
        {403, "PRIVACY_REQUIRED", ACCOUNT_OP_CHECK, ACCOUNT_E_PRIVACY_REQUIRED, "Confirm you're 18 or older and accept the privacy policy (Options > Privacy)"},
        {409, "PRIVACY_VERSION", ACCOUNT_OP_CONSENT, ACCOUNT_E_PRIVACY_VERSION, "The privacy policy changed: read it again before you accept."},
        {401, "PRESENCE_NOT_FOUND", ACCOUNT_OP_CONSENT, ACCOUNT_E_SIGNED_OUT, "The sign-in lapsed: try again."},
        {503, "QUEUE_FULL", ACCOUNT_OP_CHECK, ACCOUNT_E_SERVER, "The server is in trouble right now: try again later."},
        {500, "REGISTRY_ERROR", ACCOUNT_OP_REGISTER, ACCOUNT_E_SERVER, "The server is in trouble right now: try again later."},
        {502, "HTTP_502", ACCOUNT_OP_REGISTER, ACCOUNT_E_SERVER, "The server is in trouble right now: try again later."},
        {400, "REQUEST_INVALID", ACCOUNT_OP_CONSENT, ACCOUNT_E_REFUSED, "The server refused: the server's words"},
        {404, "SESSION_NOT_FOUND", ACCOUNT_OP_CHECK, ACCOUNT_E_REFUSED, "The server refused: the server's words"},
        {422, "HTTP_422", ACCOUNT_OP_CONSENT, ACCOUNT_E_REFUSED, "The server refused: the server's words"},
        {403, "HTTP_403", ACCOUNT_OP_DELETE, ACCOUNT_E_PIN_WRONG, "Wrong PIN for this gamertag"},   // a gateway's own 403
        {403, "HTTP_403", ACCOUNT_OP_REGISTER, ACCOUNT_E_REFUSED, "The server refused: the server's words"},
        {0, "OFFLINE", ACCOUNT_OP_REGISTER, ACCOUNT_E_UNREACHABLE, "Server unreachable: retry"},
        {0, "BAD_ANSWER", ACCOUNT_OP_REGISTER, ACCOUNT_E_BAD_ANSWER, "The answer was not an MKWRecompMP server's: check the server (Options > Servers)."},
        {200, "", ACCOUNT_OP_REGISTER, ACCOUNT_E_BAD_ANSWER, "The answer was not an MKWRecompMP server's: check the server (Options > Servers)."},
        {302, "", ACCOUNT_OP_CHECK, ACCOUNT_E_BAD_ANSWER, "The answer was not an MKWRecompMP server's: check the server (Options > Servers)."},
    };
    char line[400];
    for (size_t i = 0; i < sizeof codes / sizeof codes[0]; i++) {
        SeatApiResult r = {.status = codes[i].status, .retry_after = codes[i].status == 429 ? 841 : 0};
        snprintf(r.code, sizeof r.code, "%s", codes[i].code);
        snprintf(r.message, sizeof r.message, "the server's\nwords");
        int result = account_result_of((AccountOp)codes[i].op, &r);
        if (result != codes[i].result) fprintf(stderr, "%d %s (action %d): result %d\n", r.status, r.code, codes[i].op, result);
        assert(result == codes[i].result && account_failed(result));
        page_profile_result_line(result, codes[i].op, "Nia", "seat.test", r.retry_after, r.message, line, sizeof line);
        EXPECT_TEXT(line, codes[i].line);
    }
    // every result has its own line (but the two that say nothing), and the lines the mod makes itself
    static const int results[] = {
        ACCOUNT_REGISTERED, ACCOUNT_SIGNED_IN, ACCOUNT_RESTORED, ACCOUNT_PIN_KEPT, ACCOUNT_DELETED, ACCOUNT_SIGNED_OUT,
        ACCOUNT_CONSENT_STORED, ACCOUNT_CONSENT_HERE, ACCOUNT_CONSENT_WITHDRAWN, ACCOUNT_E_NAME_INVALID,
        ACCOUNT_E_PIN_INVALID, ACCOUNT_E_NO_SERVER, ACCOUNT_E_NO_ACCOUNT, ACCOUNT_E_IN_GAME, ACCOUNT_E_BUSY,
        ACCOUNT_E_NAME_TAKEN, ACCOUNT_E_NAME_RESERVED, ACCOUNT_E_EXPIRED_TAKEN, ACCOUNT_E_PIN_WRONG,
        ACCOUNT_E_NOT_REGISTERED, ACCOUNT_E_BANNED, ACCOUNT_E_RATE_LIMITED, ACCOUNT_E_NAME_IN_USE,
        ACCOUNT_E_PRIVACY_REQUIRED, ACCOUNT_E_PRIVACY_VERSION, ACCOUNT_E_SIGNED_OUT, ACCOUNT_E_UNREACHABLE,
        ACCOUNT_E_BAD_ANSWER, ACCOUNT_E_SERVER, ACCOUNT_E_REFUSED, ACCOUNT_E_NOT_SAVED, ACCOUNT_E_CONSENT_NOT_STORED};
    enum { N = sizeof results / sizeof results[0] };
    assert(results[N - 1] == ACCOUNT_E_CONSENT_NOT_STORED && N == 9 + (ACCOUNT_E_CONSENT_NOT_STORED - ACCOUNT_E_FIRST + 1));
    for (int i = 0; i < N; i++) {
        const char *text = page_profile_result_text(results[i], ACCOUNT_OP_CHECK);
        assert(text[0]);
        for (int k = 0; k < i; k++) assert(strcmp(text, page_profile_result_text(results[k], ACCOUNT_OP_CHECK)));
    }
    assert(!page_profile_result_text(ACCOUNT_NONE, 0)[0] && !page_profile_result_text(ACCOUNT_SERVER_SET, 0)[0]);
    assert(strcmp(page_profile_result_text(ACCOUNT_E_NOT_SAVED, ACCOUNT_OP_REGISTER),
                  page_profile_result_text(ACCOUNT_E_NOT_SAVED, ACCOUNT_OP_DELETE)));
    page_profile_result_line(ACCOUNT_REGISTERED, ACCOUNT_OP_REGISTER, "Nia", "seat.test:8905", 0, "", line, sizeof line);
    EXPECT_TEXT(line, "Nia is registered on seat.test:8905. This is its PIN.");
    page_profile_result_line(ACCOUNT_E_RATE_LIMITED, ACCOUNT_OP_REGISTER, "Nia", "x", 0, "", line, sizeof line);
    EXPECT_TEXT(line, "Too many tries. Wait 1 min, then try again.");
    page_profile_result_line(ACCOUNT_E_REFUSED, ACCOUNT_OP_REGISTER, "Nia", "x", 0, "", line, sizeof line);
    EXPECT_TEXT(line, "The server refused: -");
    char tiny[12];
    page_profile_result_line(ACCOUNT_E_EXPIRED_TAKEN, ACCOUNT_OP_CHECK, "A_very_long_name", "x", 0, "", tiny, sizeof tiny);
    EXPECT_TEXT(tiny, "A_very_long");   // cut, never past the buffer

    // one server however it is typed; another port, another scheme or another host is another server
    char a[17], b[17];
    assert(account_server_key("mkw.example", a) && strlen(a) == 16);
    assert(account_server_key("https://MKW.example/", b) && !strcmp(a, b));
    assert(account_server_key("  https://mkw.example  ", b) && !strcmp(a, b));
    assert(account_server_key("http://mkw.example", b) && strcmp(a, b));
    assert(account_server_key("mkw.example:8905", b) && strcmp(a, b));
    assert(!account_server_key("", b) && !b[0] && !account_server_key(NULL, b) && !account_server_key("a b", b));
    // the official server moved: its old address reads as the new one, and both keep the old address's key
    assert(seatapi_retired("https://mkw.anarqz.dev") && seatapi_retired(" HTTPS://MKW.anarqz.dev/ ") &&
           !seatapi_retired("http://mkw.anarqz.dev") && !seatapi_retired("https://mkw.anarqz.dev.example") && !seatapi_retired(NULL));
    char base[300];
    assert(seatapi_base("https://mkw.anarqz.dev/", base, sizeof base) && !strcmp(base, "http://216.238.102.237:7000"));
    assert(seatapi_base("", base, sizeof base) && !strcmp(base, "http://216.238.102.237:7000"));
    assert(account_server_key(SEATAPI_RETIRED_SERVER, a) && !strcmp(a, "d7d3d6c1b5ac669f"));   // a profile's key before the move
    assert(account_server_key(SEATAPI_DEFAULT_SERVER, b) && !strcmp(a, b));
    char host[64];
    account_server_host("https://Mkw.example/", host, sizeof host);
    EXPECT_TEXT(host, "Mkw.example");
    account_server_host("127.0.0.1:8905", host, sizeof host);
    EXPECT_TEXT(host, "127.0.0.1:8905");
    printf("pure: %d server answers to their result and line, %d results with a line each, the server key\n",
           (int)(sizeof codes / sizeof codes[0]), (int)N);
}

// ---- seatapi.c's additions, against the fake server
static void test_seatapi(void) {
    int ms = -1;
    SeatApiResult r = seatapi_ping(g_server, 3000, &ms);
    assert(r.status == 204 && ms >= 0 && ms < 3000);
    r = seatapi_ping(DEAD, 1500, &ms);
    assert(r.status == 0 && !strcmp(r.code, "OFFLINE") && ms == 0);

    SeatApiProfile p;
    assert(seatapi_profile_get(g_server, "Rafa", &p).status == 200 && p.registered && !p.reserved);
    assert(seatapi_profile_get(g_server, "rafa", &p).status == 200 && p.registered);   // names ignore letter case
    assert(seatapi_profile_get(g_server, "Nobody_9", &p).status == 200 && !p.registered && !p.reserved);
    assert(seatapi_profile_get(g_server, "admin", &p).status == 200 && !p.registered && p.reserved);
    r = seatapi_profile_get(g_server, "a b", &p);
    assert(r.status == 400 && !strcmp(r.code, "NAME_INVALID"));   // no call was made
    r = seatapi_profile_get(g_server, "T_garbage", &p);
    assert(r.status == 0 && !strcmp(r.code, "BAD_ANSWER"));
    r = seatapi_profile_get(g_server, "T_limited", &p);
    assert(r.status == 429 && !strcmp(r.code, "RATE_LIMITED") && r.retry_after == 120);

    // the policy: its text, and the version and the enforcement the status has
    static char text[4096];
    SeatApiPrivacy pv;
    r = seatapi_privacy_get(g_server, text, sizeof text, &pv);
    assert(r.status == 200 && !strncmp(text, "# Privacy\n", 10) && strlen(pv.version) == 64 && !pv.enforced && !pv.truncated);
    char cut[16];
    SeatApiPrivacy pc;
    assert(seatapi_privacy_get(g_server, cut, sizeof cut, &pc).status == 200 && pc.truncated && !strcmp(cut, "# Privacy\n\nThe "));
    SeatApiStatus st;
    assert(seatapi_status(g_server, &st).status == 200 && !strcmp(st.privacy_version, pv.version) && !st.privacy_enforced &&
           !strcmp(st.name, "fake") && st.lobby_ca);
    free(st.lobby_ca);

    // a sign-in says what the server holds of the consent; the old call still gives the token alone
    SeatApiPresence in;
    r = seatapi_sign_in(g_server, "luz", "333333", &in);
    assert(r.status == 200 && in.token[0] && !strcmp(in.name, "Luz") && in.privacy_known && !in.privacy_accepted &&
           !in.privacy_enforced && !strcmp(in.privacy_version, pv.version));
    char token[160];
    assert(seatapi_presence(g_server, "Luz", "333333", token, sizeof token).status == 200 && token[0]);
    assert(seatapi_presence_end(g_server, token).status == 204);
    r = seatapi_sign_in(g_server, "Luz", "000000", &in);
    assert(r.status == 401 && !strcmp(r.code, "PIN_WRONG") && !in.token[0]);
    assert(seatapi_sign_in(g_server, "Luz", "333333", &in).status == 200);

    // the consent: only to the version that is current, withdrawn without one
    r = seatapi_privacy_put(g_server, in.token, 1, NULL);
    assert(r.status == 400 && !strcmp(r.code, "REQUEST_INVALID"));   // no call was made
    assert(seatapi_privacy_put(g_server, in.token, 1, "not\"hex").status == 400);
    r = seatapi_privacy_put(g_server, in.token, 1, "00ff");
    assert(r.status == 409 && !strcmp(r.code, "PRIVACY_VERSION"));
    assert(seatapi_privacy_put(g_server, in.token, 1, pv.version).status == 204);
    SeatApiPresence again;
    assert(seatapi_sign_in(g_server, "Luz", "333333", &again).status == 200 && again.privacy_accepted);
    assert(seatapi_privacy_put(g_server, again.token, 0, NULL).status == 204);
    seatapi_presence_end(g_server, again.token);
    assert(seatapi_sign_in(g_server, "Luz", "333333", &again).status == 200 && !again.privacy_accepted);
    seatapi_presence_end(g_server, again.token);
    seatapi_presence_end(g_server, in.token);
    r = seatapi_privacy_put(g_server, in.token, 0, NULL);
    assert(r.status == 401 && !strcmp(r.code, "PRESENCE_NOT_FOUND"));

    // a server before 1.3.1: no policy, and a sign-in that says nothing of one
    server_config("{\"legacy\":true}");
    r = seatapi_privacy_get(g_server, text, sizeof text, &pv);
    assert(r.status == 404 && !text[0] && !pv.version[0]);
    assert(seatapi_sign_in(g_server, "Luz", "333333", &in).status == 200 && !in.privacy_known && !in.privacy_version[0]);
    seatapi_presence_end(g_server, in.token);
    assert(seatapi_status(g_server, &st).status == 200 && !st.privacy_version[0]);
    free(st.lobby_ca);
    server_config("{\"legacy\":false}");

    // registering with a PIN gives the PIN the server kept
    char got[SEATAPI_PIN_LEN + 1];
    assert(seatapi_register_with(g_server, "Zed_restored", "424242", got).status == 201 && !strcmp(got, "424242"));
    assert(seatapi_register_with(g_server, "Zed_restored", "12345", got).status == 400 && !got[0]);
    assert(seatapi_profile_delete(g_server, "Zed_restored", "424242").status == 204);
    printf("seatapi: ping %d ms, profile_get, privacy_get and privacy_put, the sign-in's privacy fields\n", ms);
}

// ---- the page and the account behind it
static void start(uint32_t host, const char *server) {
    fake_ui_reset(host, NULL);
    if (server) fake_ui_setting("server", server);
}

static void test_page(void) {
    char want[4096], pin[16], first_pin[16];
    start(MKW_UI_HOST_LAUNCHER, NULL);
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    wait_read();

    // no server chosen: the page says so, and no server is asked whatever the player presses
    build(1);
    EXPECT_TEXT(g_text, "section \"Profile\"\n"
                        "text warn \"Choose a server first (Options > Servers).\"\n"
                        "disabled off\n"
                        "row_text profile.name \"Gamertag\" \"\" cap=17 flags=0 hint=\"your gamertag\"\n"
                        "button profile.register \"Register\" primary\n"
                        "row_action profile.have_pin \"I already have a PIN for this gamertag\"\n"
                        "disabled off\n");
    type("profile.name", "Nia_1");
    assert(act("profile.register") == ACCOUNT_E_NO_SERVER);
    EXPECT_HAS("text error \"Choose a server first (Options > Servers).\"\n");
    assert(setting_none("pin_name") && setting_none("pin"));

    // the servers page chooses one
    assert(done(account_set_server(g_server, NULL)) == ACCOUNT_SERVER_SET && setting_is("server", g_server));
    build(1);
    snprintf(want, sizeof want,
             "section \"Profile\"\n"
             "text normal \"Register a gamertag to play. You'll get a 6-digit PIN.\"\n"
             "text dim \"It will be registered on %s.\"\n"
             "disabled off\n"
             "row_text profile.name \"Gamertag\" \"\" cap=17 flags=0 hint=\"your gamertag\"\n"
             "button profile.register \"Register\" primary\n"
             "row_action profile.have_pin \"I already have a PIN for this gamertag\"\n"
             "disabled off\n", g_host);
    EXPECT_TEXT(g_text, want);

    // a name that is none: said at once and again at Register, and nothing is sent (the builder has no name keyboard)
    uint32_t seq = snap().acct.seq;
    type("profile.name", "a b!");
    build(0);
    EXPECT_HAS("row_text profile.name \"Gamertag\" \"ab!\" cap=17 flags=0");   // spaces are not kept
    EXPECT_HAS("text error \"3-16 letters, digits, - or _ (no spaces)\"\n");
    press("profile.register");
    build(0);
    EXPECT_HAS("text error \"3-16 letters, digits, - or _ (no spaces)\"\n");
    assert(snap().acct.seq == seq && !snap().acct.busy);
    type("profile.name", "Nia_1");
    build(0);
    assert(!strstr(g_text, "text error"));

    // Register: the server gives the PIN; it is saved, kept for this server, and shown until "I Wrote It Down"
    g_hold = plat_event_new(1);
    assert(g_hold && online_core_post(job_hold, NULL));
    press("profile.register");
    assert(snap().acct.busy == ACCOUNT_OP_REGISTER);   // claimed before the press returned
    assert(!account_register("Other_1") && !account_check() && !account_delete());   // one action at a time
    build(0);
    snprintf(want, sizeof want,
             "section \"Profile\"\n"
             "text normal \"Register a gamertag to play. You'll get a 6-digit PIN.\"\n"
             "text dim \"It will be registered on %s.\"\n"
             "busy \"Asking the server...\"\n"
             "disabled on\n"
             "row_text profile.name \"Gamertag\" \"Nia_1\" cap=17 flags=0 hint=\"your gamertag\"\n"
             "button profile.register \"Register\" primary\n"
             "row_action profile.have_pin \"I already have a PIN for this gamertag\"\n"
             "disabled off\n", g_host);
    EXPECT_TEXT(g_text, want);
    plat_event_set(g_hold);
    wait_done(seq);
    OnlineSnapshot s = snap();
    assert(s.acct.result == ACCOUNT_REGISTERED && s.acct.op == ACCOUNT_OP_REGISTER && !strcmp(s.acct.about, "Nia_1"));
    assert(s.acct.pin_new && s.acct.pin_shown && s.acct.checked && s.has_pin && !strcmp(s.name, "Nia_1") && !s.consent);
    assert(s.acct.privacy_known && !s.acct.privacy_accepted && strlen(s.acct.privacy_version) == 64);
    saved_pin(first_pin);
    assert(seatapi_pin_ok(first_pin) && setting_is("pin_name", "Nia_1") && setting_is("consent18", "0"));
    assert(setting_is(slot_key(g_server, "name"), "Nia_1") && setting_is(slot_key(g_server, "pin"), first_pin) &&
           setting_is(slot_key(g_server, "server"), g_server) && setting_is(slot_key(g_server, "consent"), "0"));
    assert(account_pin(pin) && !strcmp(pin, first_pin));
    for (size_t i = 0; i + SEATAPI_PIN_LEN <= sizeof s; i++)   // the PIN is not in the state a page copies
        assert(memcmp((const char *)&s + i, first_pin, SEATAPI_PIN_LEN));
    build(0);
    snprintf(want, sizeof want,
             "section \"Profile\"\n"
             "card profile.card \"Nia_1\" \"Registered on %s\" icon=user ok\n"
             "text ok \"Nia_1 is registered on %s. This is its PIN.\"\n"
             "text warn \"Write it down. It is the only key to this gamertag on another device, and the server keeps only a hash of it.\"\n"
             "disabled off\n"
             "row_action profile.pin \"PIN\" \"%s\"\n"
             "button profile.pin_ok \"I Wrote It Down\" primary\n"
             "row_action profile.check \"Check Sign-In\" \"The server took this PIN\"\n"
             "disabled off\n"
             "row_action profile.change \"Use Another Gamertag\"\n"
             "button profile.sign_out \"Sign Out on This Device\" normal\n"
             "section \"Delete\"\n"
             "text dim \"Removes the gamertag and its PIN from this server. Anyone can then register it.\"\n"
             "button profile.delete \"Delete My Profile on This Server\" danger\n"
             "disabled off\n", g_host, g_host, first_pin);
    EXPECT_TEXT(g_text, want);
    press("profile.pin_ok");
    assert(!snap().acct.pin_new && !snap().acct.pin_shown && !account_pin(pin) && !pin[0]);
    build(0);
    EXPECT_HAS("row_action profile.pin \"PIN\" \"" DOTS "\"\n");
    assert(!strstr(g_text, first_pin) && !strstr(g_text, "profile.pin_ok"));

    // Show PIN reads it on the worker; Hide forgets it at once
    uint32_t inv = fake_ui_invalidations();
    press("profile.pin");
    assert(fake_ui_wait_invalidations(inv, 5000) && snap().acct.pin_shown);
    build(0);
    snprintf(want, sizeof want, "row_action profile.pin \"PIN\" \"%s\"\n", first_pin);
    EXPECT_HAS(want);
    press("profile.pin");
    assert(!snap().acct.pin_shown && !account_pin(pin));
    build(0);
    EXPECT_HAS("row_action profile.pin \"PIN\" \"" DOTS "\"\n");

    // the page shown anew says its usual line, not what the last action said
    build(1);
    EXPECT_HAS("text dim \"Your PIN: keep it to use this gamertag on another device.\"\n");
    assert(act("profile.check") == ACCOUNT_SIGNED_IN);
    EXPECT_HAS("text ok \"Signed in as Nia_1.\"\n");

    // each refusal of the server, as the page words it; the account there is stays as it is
    press("profile.change");
    build(0);
    snprintf(want, sizeof want,
             "section \"Profile\"\n"
             "text normal \"Register a gamertag to play. You'll get a 6-digit PIN.\"\n"
             "text dim \"It will be registered on %s.\"\n"
             "disabled off\n"
             "row_text profile.name \"Gamertag\" \"\" cap=17 flags=0 hint=\"your gamertag\"\n"
             "button profile.register \"Register\" primary\n"
             "row_action profile.have_pin \"I already have a PIN for this gamertag\"\n"
             "text dim \"Nothing changes until you press Register or Use.\"\n"
             "button profile.keep \"Keep My Gamertag\" normal\n"
             "disabled off\n", g_host);
    EXPECT_TEXT(g_text, want);
    static const struct { const char *name; int result; const char *line; int asks_pin; } refusals[] = {
        {"Rafa", ACCOUNT_E_NAME_TAKEN, "text warn \"That gamertag is registered. If it's yours, enter its PIN.\"\n", 1},
        {"admin", ACCOUNT_E_NAME_RESERVED, "text warn \"That gamertag is set aside on this server. If it is yours, enter its PIN.\"\n", 1},
        {"T_banned", ACCOUNT_E_BANNED, "text error \"This server does not let this gamertag or this connection in (banned).\"\n", 0},
        {"T_limited", ACCOUNT_E_RATE_LIMITED, "text error \"Too many tries. Wait 2 min, then try again.\"\n", 0},
        {"T_broken", ACCOUNT_E_SERVER, "text error \"The server is in trouble right now: try again later.\"\n", 0},
        {"T_refused", ACCOUNT_E_REFUSED, "text error \"The server refused: request invalid\"\n", 0},
        {"T_inuse", ACCOUNT_E_NAME_IN_USE, "text error \"This gamertag is online from somewhere else right now.\"\n", 0},
        {"T_garbage", ACCOUNT_E_BAD_ANSWER, "text error \"The answer was not an MKWRecompMP server's: check the server (Options > Servers).\"\n", 0},
    };
    for (size_t i = 0; i < sizeof refusals / sizeof refusals[0]; i++) {
        type("profile.name", refusals[i].name);
        build(0);
        assert(!strstr(g_text, "text error") && !strstr(g_text, "text warn"));   // another name: what was said is gone
        int result = act("profile.register");
        if (result != refusals[i].result) fprintf(stderr, "%s: result %d\n%s", refusals[i].name, result, g_text);
        assert(result == refusals[i].result);
        EXPECT_HAS(refusals[i].line);
        // a name that is someone's: its PIN is asked for, with Use in the place of Register
        assert(!!strstr(g_text, "row_text profile.pin_entry \"PIN\" \"\" cap=7 flags=3 hint=\"PIN (6 digits)\"\n" FAKE_PASTE("profile.pin_paste")) == refusals[i].asks_pin);
        assert(!!strstr(g_text, "button profile.use \"Use\" primary\n") == refusals[i].asks_pin);
        assert(!!strstr(g_text, "text dim \"Not yours? Type another name above.\"\n") == refusals[i].asks_pin);
        assert((strstr(g_text, "profile.register") == NULL) == refusals[i].asks_pin);
        assert(setting_is("pin_name", "Nia_1") && setting_is("pin", first_pin));
    }
    press("profile.keep");
    build(0);
    EXPECT_HAS("card profile.card \"Nia_1\"");

    // "I already have a PIN": a wrong one saves nothing, the right one is the account from then on
    press("profile.change");
    press("profile.have_pin");
    type("profile.name", "rafa");
    build(0);
    snprintf(want, sizeof want,
             "section \"Profile\"\n"
             "text normal \"Register a gamertag to play. You'll get a 6-digit PIN.\"\n"
             "text dim \"It will be registered on %s.\"\n"
             "disabled off\n"
             "row_text profile.name \"Gamertag\" \"rafa\" cap=17 flags=0 hint=\"your gamertag\"\n"
             "row_text profile.pin_entry \"PIN\" \"\" cap=7 flags=3 hint=\"PIN (6 digits)\"\n" FAKE_PASTE("profile.pin_paste")
             "button profile.use \"Use\" primary\n"
             "row_action profile.have_pin \"I have no PIN yet\"\n"
             "text dim \"Nothing changes until you press Register or Use.\"\n"
             "button profile.keep \"Keep My Gamertag\" normal\n"
             "disabled off\n", g_host);
    EXPECT_TEXT(g_text, want);
    seq = snap().acct.seq;
    type("profile.pin_entry", "12x45");
    press("profile.use");
    build(0);
    EXPECT_HAS("text error \"A PIN has 6 digits.\"\n");
    assert(snap().acct.seq == seq);
    type("profile.pin_entry", "000000");
    assert(act("profile.use") == ACCOUNT_E_PIN_WRONG);
    EXPECT_HAS("text error \"Wrong PIN for this gamertag\"\n");
    EXPECT_HAS("row_text profile.pin_entry \"PIN\" \"\" cap=7");   // the typed PIN does not stay in the form
    assert(setting_is("pin_name", "Nia_1") && setting_is("pin", first_pin));
    type("profile.pin_entry", "222222");
    assert(act("profile.use") == ACCOUNT_SIGNED_IN);
    snprintf(want, sizeof want, "card profile.card \"Rafa\" \"Registered on %s\" icon=user ok\n", g_host);   // the server's spelling
    EXPECT_HAS(want);
    EXPECT_HAS("text ok \"Signed in as Rafa.\"\n");
    EXPECT_HAS("row_action profile.pin \"PIN\" \"" DOTS "\"\n");
    assert(setting_is("pin_name", "Rafa") && setting_is("pin", "222222") && setting_is(slot_key(g_server, "name"), "Rafa") &&
           setting_is(slot_key(g_server, "pin"), "222222"));
    assert(!snap().acct.pin_new && snap().acct.checked);

    // a profile the server purged comes back with the PIN its player has; one someone else took since does not
    assert(done(account_use_pin("Ghost_9", "123456")) == ACCOUNT_RESTORED);
    EXPECT_HAS("text ok \"Ghost_9 had expired on the server: it is registered again with your PIN.\"\n");
    assert(setting_is("pin_name", "Ghost_9") && setting_is("pin", "123456") && setting_is("consent18", "0"));
    SeatApiProfile profile;
    assert(seatapi_profile_get(g_server, "Ghost_9", &profile).status == 200 && profile.registered);
    assert(done(account_use_pin("T_lapsed", "123456")) == ACCOUNT_E_EXPIRED_TAKEN);
    EXPECT_HAS("text error \"T_lapsed expired on the server and someone else registered it: pick another gamertag\"\n");
    assert(setting_is("pin_name", "Ghost_9") && setting_is("pin", "123456"));
    assert(done(account_use_pin("no", "123456")) == ACCOUNT_E_NAME_INVALID && done(account_use_pin("Ghost_9", "12345")) == ACCOUNT_E_PIN_INVALID);

    // the consent is the server's to keep: stored there with the version of its policy, then here; a sign-in follows
    // what the server holds
    assert(done(account_set_consent(1, NULL)) == ACCOUNT_CONSENT_STORED);
    s = snap();
    assert(s.consent && s.acct.privacy_known && s.acct.privacy_accepted && setting_is("consent18", "1"));
    assert(setting_is(slot_key(g_server, "consent"), "1") && setting_is(slot_key(g_server, "privacy"), s.acct.privacy_version));
    char old_version[80];
    snprintf(old_version, sizeof old_version, "%s", s.acct.privacy_version);
    server_config("{\"text\":\"# Privacy\\n\\nA new policy.\\n\"}");
    assert(done(account_set_consent(1, old_version)) == ACCOUNT_E_PRIVACY_VERSION && setting_is("consent18", "1"));
    assert(done(account_check()) == ACCOUNT_SIGNED_IN);   // the server has no consent to the policy it has now
    s = snap();
    assert(!s.consent && !s.acct.privacy_accepted && strcmp(s.acct.privacy_version, old_version) && setting_is("consent18", "0"));
    assert(setting_is(slot_key(g_server, "consent"), "0") && setting_none(slot_key(g_server, "privacy")));
    assert(done(account_set_consent(1, s.acct.privacy_version)) == ACCOUNT_CONSENT_STORED && snap().consent);
    // a seat refused for a policy that is a new one: the mod's pages ask for it again
    server_config("{\"text\":\"# Privacy\\n\\nOne more policy.\\n\"}");
    mkwmp_online_seat(&(SeatdSeat){.state = SEATD_SEAT_REFUSED, .code = "PRIVACY_REQUIRED", .message = "accept it first"});
    for (uint64_t until = plat_ms() + 10000; snap().consent && plat_ms() < until; plat_sleep_ms(5)) {}
    s = snap();
    assert(!s.consent && setting_is("consent18", "0") && s.acct.privacy_known && !s.acct.privacy_accepted);
    mkwmp_online_seat(NULL);
    assert(done(account_set_consent(1, s.acct.privacy_version)) == ACCOUNT_CONSENT_STORED && snap().consent);
    assert(done(account_set_consent(0, NULL)) == ACCOUNT_CONSENT_WITHDRAWN && !snap().consent && setting_is("consent18", "0"));
    server_config("{\"legacy\":true}");   // a server that keeps none: here alone
    assert(done(account_set_consent(1, NULL)) == ACCOUNT_CONSENT_HERE && snap().consent && setting_is("consent18", "1"));
    assert(done(account_check()) == ACCOUNT_SIGNED_IN && snap().consent && !snap().acct.privacy_known);   // and left alone
    server_config("{\"legacy\":false}");

    // a PIN belongs to one name on one server: another server starts without it, and it is back with its server
    assert(done(account_set_server(DEAD, NULL)) == ACCOUNT_SERVER_SET);
    s = snap();
    assert(!strcmp(s.server, DEAD) && !strcmp(s.name, "Ghost_9") && !s.has_pin && !s.consent && !s.acct.checked);
    assert(setting_none("pin") && setting_is("consent18", "0") && setting_is(slot_key(g_server, "pin"), "123456"));
    build(0);
    EXPECT_HAS("text dim \"It will be registered on 127.0.0.1:9.\"\n");
    assert(!strstr(g_text, "profile.card"));
    // a server that does not answer: Register says so; a PIN typed for it is kept and tried later
    seatapi_set_timeout_ms(1500);
    type("profile.name", "Ghost_9");
    assert(act("profile.register") == ACCOUNT_E_UNREACHABLE);
    EXPECT_HAS("text error \"Server unreachable: retry\"\n");
    assert(setting_none("pin"));
    assert(done(account_check()) == ACCOUNT_E_NO_ACCOUNT);
    EXPECT_HAS("text error \"Register your gamertag, or enter its 6-digit PIN\"\n");
    assert(done(account_use_pin("Ghost_9", "654321")) == ACCOUNT_PIN_KEPT);
    EXPECT_HAS("card profile.card \"Ghost_9\" \"On 127.0.0.1:9. The PIN has not been checked with the server yet.\" icon=user normal\n");
    EXPECT_HAS("text warn \"The server could not be asked right now. The PIN is kept and tried the next time you go online.\"\n");
    EXPECT_HAS("row_action profile.check \"Check Sign-In\" \"Not checked yet\"\n");
    assert(setting_is("pin", "654321") && setting_is(slot_key(DEAD, "pin"), "654321") && !snap().acct.checked);
    assert(act("profile.check") == ACCOUNT_E_UNREACHABLE && setting_is("pin", "654321"));
    seatapi_set_timeout_ms(0);
    assert(done(account_set_server(g_server, NULL)) == ACCOUNT_SERVER_SET);
    assert(setting_is("pin", "123456") && setting_is("pin_name", "Ghost_9") && setting_is("consent18", "1"));
    assert(setting_is(slot_key(DEAD, "pin"), "654321"));
    // the same server spelt another way is the same server: nothing but the setting changes
    char spelt[128];
    snprintf(spelt, sizeof spelt, "http://%s/", g_host);
    assert(done(account_set_server(spelt, NULL)) == ACCOUNT_SERVER_SET && setting_is("server", spelt) && setting_is("pin", "123456"));
    assert(done(account_set_server("a b", NULL)) == ACCOUNT_E_NO_SERVER && setting_is("server", spelt));
    assert(done(account_set_server(g_server, NULL)) == ACCOUNT_SERVER_SET);
    // The servers page's own way in (online/servers.h servers_on_selected: its job calls it right before it writes
    // `server`): the same swap, and no action of the account's. And the list it measures: the servers with a profile.
    assert(servers_on_selected == account_server_selected);
    seq = snap().acct.seq;
    on_worker(job_select, DEAD);
    s = snap();
    assert(setting_is("pin", "654321") && setting_is("pin_name", "Ghost_9") && s.has_pin && !s.acct.checked);
    assert(s.acct.seq == seq && !s.acct.busy && s.acct.result == ACCOUNT_SERVER_SET);
    on_worker(job_select, g_server);
    assert(setting_is("pin", "123456") && setting_is("consent18", "1") && snap().acct.seq == seq);
    on_worker(job_list, NULL);
    assert(g_nlisted == 2 && listed(g_server) && listed(DEAD));

    // Sign Out asks first, then forgets here and asks nothing of the server
    build(1);
    press("profile.sign_out");
    build(0);
    snprintf(want, sizeof want,
             "section \"Profile\"\n"
             "card profile.card \"Ghost_9\" \"On %s. The PIN has not been checked with the server yet.\" icon=user normal\n"
             "text dim \"Your PIN: keep it to use this gamertag on another device.\"\n"
             "disabled off\n"
             "row_action profile.pin \"PIN\" \"" DOTS "\"\n"
             "row_action profile.check \"Check Sign-In\" \"Not checked yet\"\n"
             "disabled off\n"
             "section \"Sign out on this device?\"\n"
             "text warn \"\"Ghost_9\" and its PIN will be forgotten on this device. The profile stays on %s: only its PIN brings it back, so write the PIN down first.\"\n"
             "button profile.sign_out_yes \"Sign Out\" danger\n"
             "button profile.cancel \"Cancel\" normal\n"
             "disabled off\n", g_host, g_host);
    EXPECT_TEXT(g_text, want);
    press("profile.cancel");
    build(0);
    assert(strstr(g_text, "button profile.sign_out \"Sign Out on This Device\" normal\n") && setting_is("pin", "123456"));
    press("profile.sign_out");
    assert(act("profile.sign_out_yes") == ACCOUNT_SIGNED_OUT);
    EXPECT_HAS("text info \"Signed out on this device. The profile is still on the server.\"\n");
    EXPECT_HAS("button profile.register \"Register\" primary\n");
    assert(setting_none("pin") && setting_none("pin_name") && setting_is("consent18", "0") && setting_none(slot_key(g_server, "pin")) &&
           setting_none(slot_key(g_server, "name")) && setting_is("server", g_server));
    assert(seatapi_profile_get(g_server, "Ghost_9", &profile).status == 200 && profile.registered);
    assert(done(account_delete()) == ACCOUNT_E_NO_ACCOUNT);

    // Delete asks first; a wrong PIN keeps everything, the right one removes the profile there and here
    fake_ui_setting("mutes.1", "77:Rafa");
    assert(done(account_use_pin("Ghost_9", "123456")) == ACCOUNT_SIGNED_IN);
    fake_ui_setting("pin", "999999");   // (as if the server's admin gave the profile a new PIN)
    build(1);
    press("profile.delete");
    build(0);
    snprintf(want, sizeof want,
             "section \"Delete your profile from server?\"\n"
             "text warn \"\"Ghost_9\" and its PIN will be removed from %s. Anyone can then register this gamertag there.\"\n"
             "button profile.delete_yes \"Delete\" danger\n"
             "button profile.cancel \"Cancel\" normal\n"
             "disabled off\n", g_host);
    EXPECT_HAS(want);
    assert(!strstr(g_text, "profile.change") && !strstr(g_text, "button profile.delete \""));
    assert(act("profile.delete_yes") == ACCOUNT_E_PIN_WRONG);
    EXPECT_HAS("text error \"Wrong PIN for this gamertag\"\n");
    EXPECT_HAS("button profile.delete \"Delete My Profile on This Server\" danger\n");
    assert(setting_is("pin_name", "Ghost_9") && setting_is("mutes.1", "77:Rafa"));
    assert(seatapi_profile_get(g_server, "Ghost_9", &profile).status == 200 && profile.registered);
    assert(act("profile.check") == ACCOUNT_E_PIN_WRONG && !snap().acct.checked);
    fake_ui_setting("pin", "123456");
    press("profile.delete");
    assert(act("profile.delete_yes") == ACCOUNT_DELETED);
    EXPECT_HAS("text info \"Profile deleted. Pick a gamertag to create a new one.\"\n");
    EXPECT_HAS("row_text profile.name \"Gamertag\" \"\" cap=17");
    assert(setting_none("pin") && setting_none("pin_name") && setting_none(slot_key(g_server, "pin")));
    for (int i = 0; i < 500 && !setting_none("mutes.1"); i++) plat_sleep_ms(10);   // the job right after the deletion's
    assert(setting_none("mutes.1"));
    assert(seatapi_profile_get(g_server, "Ghost_9", &profile).status == 200 && !profile.registered);
    // a profile the server no longer has is as good as deleted
    fake_ui_setting("pin_name", "Ghost_9");
    fake_ui_setting("pin", "123456");
    assert(done(account_delete()) == ACCOUNT_DELETED && setting_none("pin") && setting_none("pin_name"));
    // an account the launcher wrote with no server at all is on the default one: its slot, and never a request here
    char slot[17], key[64];
    assert(account_server_key(SEATAPI_DEFAULT_SERVER, slot));
    snprintf(key, sizeof key, "acct.%s.pin", slot);
    fake_ui_setting("server", NULL);
    fake_ui_setting("pin_name", "Luz");
    fake_ui_setting("pin", "333333");
    assert(done(account_set_server(g_server, NULL)) == ACCOUNT_SERVER_SET && setting_is(key, "333333") && setting_none("pin") &&
           setting_is("pin_name", "Luz"));

    // Play or Quit in the middle of an action: on_close returns with the worker gone, and the next start is clean
    assert(done(account_use_pin("Luz", "333333")) == ACCOUNT_SIGNED_IN);
    assert(account_check());
    assert(fake_ui_close() == 1 && online_core_threads() == 0 && !online_core_running());
    assert(!account_check() && !account_register("Nia_2") && !account_show_pin(1) && !account_pin(pin));
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    wait_read();
    s = snap();
    assert(!s.acct.busy && !s.acct.seq && !s.acct.result && !s.acct.checked && !strcmp(s.name, "Luz") && s.has_pin);
    assert(build(1) > 0);
    EXPECT_HAS("card profile.card \"Luz\"");
    EXPECT_HAS("text dim \"Your PIN: keep it to use this gamertag on another device.\"\n");
    assert(done(account_check()) == ACCOUNT_SIGNED_IN);
    // tidy up for the next run against the same fake server
    assert(done(account_use_pin("Nia_1", first_pin)) == ACCOUNT_SIGNED_IN && done(account_delete()) == ACCOUNT_DELETED);
    assert(done(account_set_server("", NULL)) == ACCOUNT_SERVER_SET && setting_none("server"));
    on_worker(job_list, NULL);   // what is left: the two servers a profile is still kept on
    assert(g_nlisted == 2 && listed(DEAD) && listed(SEATAPI_DEFAULT_SERVER));
    assert(fake_ui_close() == 1 && online_core_threads() == 0);
    printf("page: register, the PIN shown once, %d refusals worded, use a PIN, restore, consent, PIN per server, sign out, delete\n",
           (int)(sizeof refusals / sizeof refusals[0]));
}

// ---- the game's process once it went online: the game signed in with the account, so the page only shows it (before,
// the game sets it up as the start screen does: online/core.h online_core_setup_locked)
static void test_game(void) {
    char want[2048];
    start(MKW_UI_HOST_GAME, g_server);
    fake_ui_setting("pin_name", "Luz");
    fake_ui_setting("pin", "333333");
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    wait_read();
    assert(!online_core_setup_locked());   // not online yet: the game may change it
    online_core_mark_online();
    assert(online_core_setup_locked());
    build(1);
    snprintf(want, sizeof want,
             "section \"Profile\"\n"
             "text dim \"Online play started with this setup: start the game again to change it.\"\n"
             "card profile.card \"Luz\" \"On %s. The PIN has not been checked with the server yet.\" icon=user normal\n"
             "text dim \"Your PIN: keep it to use this gamertag on another device.\"\n"
             "disabled off\n"
             "row_action profile.pin \"PIN\" \"" DOTS "\"\n"
             "row_action profile.check \"Check Sign-In\" \"Not checked yet\"\n"
             "disabled on\n"
             "row_action profile.change \"Use Another Gamertag\"\n"
             "button profile.sign_out \"Sign Out on This Device\" normal\n"
             "section \"Delete\"\n"
             "text dim \"Removes the gamertag and its PIN from this server. Anyone can then register it.\"\n"
             "button profile.delete \"Delete My Profile on This Server\" danger\n"
             "disabled off\n", g_host);
    EXPECT_TEXT(g_text, want);
    // refused at once, with nothing asked of the server or written
    uint32_t seq = snap().acct.seq;
    assert(account_register("Nia_3") && snap().acct.result == ACCOUNT_E_IN_GAME && snap().acct.seq == seq + 1 && !snap().acct.busy);
    assert(account_delete() && account_sign_out() && account_use_pin("Rafa", "222222") && account_set_server(DEAD, NULL));
    assert(snap().acct.result == ACCOUNT_E_IN_GAME && snap().acct.seq == seq + 5);
    build(0);
    EXPECT_HAS("text error \"Close the game to change your profile.\"\n");
    assert(setting_is("pin_name", "Luz") && setting_is("pin", "333333") && setting_is("server", g_server));
    SeatApiProfile profile;
    assert(seatapi_profile_get(g_server, "Nia_3", &profile).status == 200 && !profile.registered);
    // looking is allowed: the check, and the PIN
    assert(act("profile.check") == ACCOUNT_SIGNED_IN);
    EXPECT_HAS("row_action profile.check \"Check Sign-In\" \"The server took this PIN\"\n");
    press("profile.pin");
    for (int i = 0; i < 5000 && !snap().acct.pin_shown; i++) plat_sleep_ms(1);
    build(0);
    EXPECT_HAS("row_action profile.pin \"PIN\" \"333333\"\n");
    assert(fake_ui_close() == 1 && online_core_threads() == 0);
    printf("game: the account is shown, checked and never changed\n");
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    test_pure();
    if (argc != 2 || strncmp(argv[1], "http://127.0.0.1:", 17)) {
        fprintf(stderr, "usage: test_account http://127.0.0.1:PORT   (tests/fake_seat.py; build_plugin.py --test-ui starts it)\n");
        return 2;
    }
    g_server = argv[1];
    snprintf(g_host, sizeof g_host, "%s", g_server + 7);
    test_seatapi();
    test_page();
    test_game();
    printf("test_account: OK\n");
    return 0;
}
