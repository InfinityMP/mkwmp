// Work package M8 (docs/native-ui/PHASE3-MOD-ONLINE.md): the mod's own account on the other network the game can
// play on. Built for the host by build_plugin.py --test-ui with the sources alone (online/core.c, ui/ui.c,
// online/nx_*.c, online/nextendo_auth.c, ui/page_nextendo.c and the plat files they call) and the fake "ui" extension.
//
//     test_nx_account                      the pure parts: SHA-256 (FIPS 180-4 vectors), base64url (RFC 4648), PKCE
//                                        (RFC 7636 appendix B), the browser's answer, the answers' readers, friends,
//                                        the watch, pictures' names, the protected file
//     test_nx_account ORIGIN FOLDER        then end to end against tests/fake_nextendo.py at ORIGIN (http://127.0.0.1:N),
//                                        with every file under FOLDER: the sign-in through the page and a "browser",
//                                        the rotating refresh token (also with a crash between its write and its use,
//                                        and renewed by another process), the game's session, friends, presence,
//                                        blocked players, pictures, the lobby count, the sign-out, the game's host
// No real service is contacted: every address is ORIGIN or 127.0.0.1.
#undef NDEBUG   // zig cc -O1 defines it: the asserts are the test
#include "fake_ui.h"

#include "../src/plat_net.h"   // before plat.h

#include "../src/online/core.h"
#include "../src/online/nextendo_auth.h"
#include "../src/online/nx_avatars.h"
#include "../src/online/nx_crypto.h"
#include "../src/online/nx_friends.h"
#include "../src/online/nx_json.h"
#include "../src/plat_http.h"
#include "../src/ui/avatar_pic.h"
#include "../src/ui/page_nextendo.h"
#include "../src/ui/page_profile.h"
#include "../src/ui/page_servers.h"
#include "../src/ui/ui.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif

static char g_text[16384];

#define EXPECT_TEXT(got, want)                                                                 \
    do {                                                                                       \
        if (strcmp((got), (want))) {                                                           \
            fprintf(stderr, "%s:%d: got\n%s\nwanted\n%s\n", __FILE__, __LINE__, (got), (want)); \
            assert(!"the text differs");                                                       \
        }                                                                                      \
    } while (0)

// ui/pages.c's part for this test: the Options page and this package's entry, nothing of the other packages.
int mkwmp_ui_pages_register(void) {
    if (!ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_SIDEBAR_CONTENT, .id = "options", .title = "MKWMP"})) return 0;
    page_profile_register(10);         // the account while Nextendo is the provider
    mkwmp_page_servers_register(20);   // the provider choice, with the Nextendo network's state
    mkwmp_page_nextendo_register(60);
    return 1;
}

// ---- SHA-256, base64url, PKCE --------------------------------------------------------------------------------------
static void expect_sha(const void *data, size_t n, const char *hex) {
    char got[65];
    nx_sha256_hex(data, n, got, 64);
    EXPECT_TEXT(got, hex);
}

static void test_crypto(void) {
    // FIPS 180-4 / NIST CAVS: the empty message, one block, two blocks (56 bytes: the length goes into a second
    // block), a million 'a'
    expect_sha("", 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    expect_sha("abc", 3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    expect_sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56,
               "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    expect_sha("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu", 112,
               "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
    char *million = malloc(1000000);
    assert(million);
    memset(million, 'a', 1000000);
    expect_sha(million, 1000000, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    free(million);
    char cut[9];
    nx_sha256_hex("abc", 3, cut, 8);
    EXPECT_TEXT(cut, "ba7816bf");

    // RFC 4648 section 10, without the padding; and the two characters that differ from plain base64
    static const char *const kPlain[] = {"", "f", "fo", "foo", "foob", "fooba", "foobar"};
    static const char *const kCoded[] = {"", "Zg", "Zm8", "Zm9v", "Zm9vYg", "Zm9vYmE", "Zm9vYmFy"};
    char out[64];
    for (int i = 0; i < 7; i++) {
        assert(nx_b64url(kPlain[i], strlen(kPlain[i]), out, sizeof out) == strlen(kCoded[i]));
        EXPECT_TEXT(out, kCoded[i]);
    }
    assert(nx_b64url("\xfb\xff\xbe", 3, out, sizeof out) == 4 && !strcmp(out, "-_--"));
    assert(nx_b64url("foobar", 6, out, 8) == 0 && !out[0]);   // 8 characters and the NUL do not fit in 8

    // RFC 7636 appendix B: the octets, the verifier they make, its S256 challenge
    static const uint8_t kOctets[32] = {116, 24, 223, 180, 151, 153, 224, 37, 79, 250, 96, 125, 216, 173, 187, 186,
                                        22, 212, 37, 77, 105, 214, 191, 240, 91, 88, 5, 88, 83, 132, 141, 121};
    char verifier[NX_PKCE_VERIFIER], challenge[NX_PKCE_CHALLENGE], state[NX_PKCE_STATE], second[NX_PKCE_VERIFIER];
    assert(nx_b64url(kOctets, 32, verifier, sizeof verifier) == 43);
    EXPECT_TEXT(verifier, "dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk");
    nx_pkce_challenge(verifier, challenge);
    EXPECT_TEXT(challenge, "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
    // a verifier of our own: 43 characters of the unreserved set (RFC 7636 section 4.1), never the same twice
    assert(nx_pkce_verifier(verifier) && nx_pkce_verifier(second) && strlen(verifier) == 43 && strcmp(verifier, second));
    assert(strspn(verifier, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") == 43);
    assert(nx_pkce_state(state) && strlen(state) == 22);
    uint8_t a[16] = {0}, b[16] = {0};
    assert(plat_random(a, sizeof a) && plat_random(b, sizeof b) && memcmp(a, b, sizeof a));
    assert(nx_same_text("good", "good") && !nx_same_text("good", "goo") && !nx_same_text("goo", "good") &&
           !nx_same_text("good", "") && !nx_same_text("", "good") && !nx_same_text("good", "gooD") && nx_same_text("", ""));
    printf("crypto: SHA-256 (5 vectors), base64url (RFC 4648), PKCE S256 (RFC 7636 appendix B), random bytes\n");
}

// ---- the JSON reader -------------------------------------------------------------------------------------------------
static void test_json(void) {
    const char *v = nxj_value("  {\"a\":{\"b\":[1,\"two\",{\"c\":true}],\"s\":\"x\\\"y\\\\\\n\\u00e9\\ud83d\\ude00\"},\"n\":-12,\"id\":\"345\",\"f\":false,\"z\":null} ");
    char text[64];
    int64_t n = 0;
    int flag = 1;
    assert(nxj_is_object(v) && nxj_end(v) && *nxj_end(v) == ' ');
    const char *arr = nxj_get(nxj_get(v, "a"), "b");
    assert(nxj_is_array(arr) && nxj_int(nxj_first(arr), &n) && n == 1);
    assert(nxj_str(nxj_next(nxj_first(arr)), text, sizeof text) && !strcmp(text, "two"));
    assert(nxj_bool(nxj_get(nxj_next(nxj_next(nxj_first(arr))), "c"), &flag) && flag == 1);
    assert(!nxj_next(nxj_next(nxj_next(nxj_first(arr)))));
    assert(nxj_str(nxj_get(nxj_get(v, "a"), "s"), text, sizeof text) && !strcmp(text, "x\"y\\\n\xc3\xa9\xf0\x9f\x98\x80"));
    assert(nxj_int(nxj_get(v, "n"), &n) && n == -12 && nxj_id(nxj_get(v, "id"), &n) && n == 345 && !nxj_id(nxj_get(v, "n"), &n));
    assert(nxj_bool(nxj_get(v, "f"), &flag) && !flag && !nxj_bool(nxj_get(v, "z"), &flag) && !nxj_get(v, "missing"));
    assert(!nxj_get(v, "b") && !nxj_get(v, "c"));   // keys of inner objects are not the outer one's
    // what does not fit: nothing (a token must not be used cut), or cut between two characters (a name)
    assert(!nxj_str(nxj_value("\"abcdef\""), text, 4) && !text[0]);
    assert(nxj_text(nxj_value("\"ab\\u00e9\\u00e9\""), text, 5) && !strcmp(text, "ab\xc3\xa9"));
    // malformed and hostile text: no value, never a walk past the end
    assert(!nxj_end(nxj_value("{\"a\":")) && !nxj_get(nxj_value("{\"a\":1"), "a") && !nxj_end(nxj_value("\"open")));
    assert(!nxj_first(nxj_value("[1,")) && !nxj_get(NULL, "a") && !nxj_str(NULL, text, sizeof text) && !nxj_first(NULL));
    char deep[200];
    memset(deep, '[', 100), memset(deep + 100, ']', 99), deep[199] = 0;
    assert(!nxj_end(deep));
    assert(nxj_escape("a\"b\\c\n", text, sizeof text) == 13 && !strcmp(text, "a\\\"b\\\\c\\u000a"));
    printf("json: nested values, escapes and surrogate pairs, cut and malformed text\n");
}

// ---- the sign-in's pure parts ---------------------------------------------------------------------------------------
static void expect_callback(const char *target, NxCallback kind, const char *value) {
    char got[64] = "?";
    if (nextendo_callback_parse(target, "good", got, sizeof got) != kind || strcmp(got, value)) {
        fprintf(stderr, "callback %s: got \"%s\"\n", target, got);
        assert(!"the callback differs");
    }
}

static void test_auth_pure(void) {
    // the launcher's cases (NextendoTests, Only_an_answer_with_this_sign_in_s_state_counts)
    expect_callback("/callback?code=abc&state=good", NX_CB_CODE, "abc");
    expect_callback("/callback?state=good&code=a%2Fb", NX_CB_CODE, "a/b");
    expect_callback("/callback?error=access_denied&state=good", NX_CB_DENIED, "access_denied");
    expect_callback("/callback?state=good", NX_CB_DENIED, "");
    expect_callback("/callback?code=abc&state=bad", NX_CB_IGNORED, "");
    expect_callback("/callback?code=abc&state=goo", NX_CB_IGNORED, "");
    expect_callback("/callback?code=abc", NX_CB_IGNORED, "");
    expect_callback("/callback", NX_CB_IGNORED, "");
    expect_callback("/other?code=abc&state=good", NX_CB_IGNORED, "");
    expect_callback("/callback/x?code=abc&state=good", NX_CB_IGNORED, "");
    expect_callback("/favicon.ico", NX_CB_IGNORED, "");
    expect_callback("/callback?code=a%zzb&state=good", NX_CB_IGNORED, "");   // not an escape
    char small[4];
    assert(nextendo_callback_parse("/callback?code=abcdef&state=good", "good", small, sizeof small) == NX_CB_IGNORED && !small[0]);

    char url[900], redirect[64];
    assert(nextendo_redirect_uri(redirect, sizeof redirect, 51234) && !strcmp(redirect, "http://127.0.0.1:51234/callback"));
    assert(!nextendo_redirect_uri(redirect, sizeof redirect, 0) && !nextendo_redirect_uri(redirect, 8, 51234));
    // the console's LAN sign-in: a dotted IPv4 address and nothing else goes into the address
    assert(nextendo_redirect_uri_at(redirect, sizeof redirect, "192.168.68.23", 58085) &&
           !strcmp(redirect, "http://192.168.68.23:58085/callback"));
    assert(!nextendo_redirect_uri_at(redirect, sizeof redirect, "evil.test", 58085) &&
           !nextendo_redirect_uri_at(redirect, sizeof redirect, "1.2.3.4/x?", 58085) &&
           !nextendo_redirect_uri_at(redirect, sizeof redirect, "1.2.3", 58085) &&
           !nextendo_redirect_uri_at(redirect, sizeof redirect, NULL, 58085) &&
           !nextendo_redirect_uri_at(redirect, sizeof redirect, "10.0.0.2", 0));
    assert(nextendo_authorize_url(url, sizeof url, NX_ORIGIN, "http://127.0.0.1:51234/callback", "chal", "st8"));
    EXPECT_TEXT(url, "https://nextendo.network/api/oauth/authorize?response_type=code&client_id=nxc_n38IaT09cMAh"
                     "&redirect_uri=http%3A%2F%2F127.0.0.1%3A51234%2Fcallback&code_challenge=chal&code_challenge_method=S256"
                     "&scope=identity%20friends%20presence%20game.matchmaking&state=st8");
    const char *pairs[] = {"a b", "c&d=e", "k", "~-._"};
    assert(nextendo_form_encode(url, sizeof url, pairs, 2) && !strcmp(url, "a%20b=c%26d%3De&k=~-._"));
    assert(!nextendo_form_encode(url, 6, pairs, 2));

    assert(nextendo_status_error(200, 1) == NXE_OK && nextendo_status_error(204, 0) == NXE_OK && nextendo_status_error(0, 1) == NXE_UNREACHABLE);
    assert(nextendo_status_error(401, 1) == NXE_SIGNED_OUT && nextendo_status_error(403, 1) == NXE_SCOPE && nextendo_status_error(403, 0) == NXE_BAD);
    assert(nextendo_status_error(429, 1) == NXE_LIMITED && nextendo_status_error(503, 1) == NXE_UNREACHABLE && nextendo_status_error(404, 1) == NXE_BAD);
    assert(nextendo_retry_after(0) == 60 && nextendo_retry_after(7) == 7 && nextendo_retry_after(99999) == 3600);

    // the token endpoint: the refresh token rotates; a server that sends none left the old one good
    NxTokens *t = malloc(sizeof *t);
    assert(t && nextendo_parse_tokens("{\"access_token\":\"A1\",\"refresh_token\":\"R2\",\"expires_in\":120}", "R1", t));
    assert(!strcmp(t->access, "A1") && !strcmp(t->refresh, "R2") && t->expires_in == 120);
    assert(nextendo_parse_tokens("{\"access_token\":\"A1\"}", "R1", t) && !strcmp(t->refresh, "R1") && t->expires_in == 3600);
    assert(!nextendo_parse_tokens("{\"access_token\":\"A1\"}", NULL, t) && !nextendo_parse_tokens("{\"refresh_token\":\"R2\"}", "R1", t));
    assert(!nextendo_parse_tokens("{\"access_token\":\"A 1\",\"refresh_token\":\"R2\"}", NULL, t) && !nextendo_parse_tokens("nonsense", "R1", t));
    assert(nextendo_parse_tokens("{\"access_token\":\"A\",\"refresh_token\":\"R\",\"expires_in\":9999999}", NULL, t) && t->expires_in == 86400);
    free(t);

    NxUser u;
    assert(nextendo_parse_user("{\"pid\":\"1001\",\"username\":\"bia\",\"friend_code\":\"SW-1\",\"nsa\":\"3E9\"}", &u));
    assert(u.pid == 1001 && !strcmp(u.username, "bia") && !strcmp(u.display_name, "bia") && !strcmp(u.account, "00000000000003e9"));
    assert(!nextendo_parse_user("{\"pid\":0,\"username\":\"bia\"}", &u) && !nextendo_parse_user("{\"pid\":5}", &u) &&
           !nextendo_parse_user("{\"pid\":5,\"username\":\"a\\nb\"}", &u));
    char hex[17];
    assert(!nextendo_account_hex("{\"nsa\":\"0000\"}", hex) && !nextendo_account_hex("{\"nsa\":\"xyz\"}", hex) &&
           !nextendo_account_hex("{\"nsa\":\"12345678901234567\"}", hex) && !nextendo_account_hex("{\"nsa\":7}", hex));
    assert(nextendo_account_hex("{\"nsa\":\"0\",\"account_hex\":\"AbC\"}", hex) && !strcmp(hex, "0000000000000abc"));

    NxGameToken *g = malloc(sizeof *g);
    assert(g && nextendo_parse_game_token("{\"nex_token\":\"nx2abc\",\"pid\":7,\"username\":\"bia\",\"expires_in\":86400}", g));
    assert(!strcmp(g->token, "nx2abc") && g->user.pid == 7 && g->expires_in == 86400);
    assert(!nextendo_parse_game_token("{\"nex_token\":\"abc\",\"pid\":7,\"username\":\"bia\"}", g) && !g->token[0]);   // not a game token
    assert(!nextendo_parse_game_token("{\"nex_token\":\"nx2a\\\"b\",\"pid\":7,\"username\":\"bia\"}", g));           // it goes into JSON as it is
    free(g);

    char *pem = malloc(NX_CA_MAX);
    NxNetwork net = {.ca_pem = pem};
    assert(pem && nextendo_parse_network("{\"server_host\":\"nex.example\",\"nat_host\":\"nat.example\",\"ca_pem\":"
                                         "\"\\r\\n-----BEGIN CERTIFICATE-----\\r\\nAAA\\r\\n-----END CERTIFICATE-----\\r\\n\\r\\n\"}", &net));
    EXPECT_TEXT(pem, "-----BEGIN CERTIFICATE-----\nAAA\n-----END CERTIFICATE-----\n");
    assert(!nextendo_parse_network("{\"server_host\":\"nex example\",\"nat_host\":\"n\",\"ca_pem\":\"-----BEGIN CERTIFICATE-----x-----END CERTIFICATE-----\"}", &net));
    assert(!nextendo_parse_network("{\"server_host\":\"a\",\"nat_host\":\"n\",\"ca_pem\":\"no certificate\"}", &net) && !pem[0]);
    free(pem);

    int allow = 1;
    char reason[24];
    assert(nextendo_parse_online("{\"allow\":false,\"reason\":\"unverified\"}", &allow, reason, sizeof reason) && !allow && !strcmp(reason, "unverified"));
    assert(nextendo_parse_online("{\"allow\":false}", &allow, reason, sizeof reason) && !strcmp(reason, "unknown"));
    assert(nextendo_parse_online("{\"allow\":true,\"reason\":\"x\"}", &allow, reason, sizeof reason) && allow && !reason[0]);
    assert(!nextendo_parse_online("{\"reason\":\"x\"}", &allow, reason, sizeof reason));

    // where PLAY goes online: the choice as it is; unset, Nextendo (the default provider) unless an MKWMP PIN is kept
    assert(nextendo_play_on("nextendo", "s", "1") == NX_PLAY_NEXTENDO && nextendo_play_on("mkwmp", "", "") == NX_PLAY_MKWMP);
    assert(nextendo_play_on("", "", "") == NX_PLAY_NEXTENDO && nextendo_play_on(NULL, "http://s", "123456") == NX_PLAY_MKWMP &&
           nextendo_play_on("", "http://s", "") == NX_PLAY_NEXTENDO && nextendo_play_on("", "", "123456") == NX_PLAY_MKWMP &&
           nextendo_play_on(NULL, NULL, NULL) == NX_PLAY_NEXTENDO);
    assert(nextendo_mode_of("", "1001", "", "") && nextendo_mode_of("nextendo", "1001", "", "") && !nextendo_mode_of("nextendo", "", "", "") && !nextendo_mode_of("mkwmp", "1001", "", "") &&
           !nextendo_mode_of("", "1001", "http://s", "123456") && nextendo_mode_of("nextendo", "1001", "http://s", "123456"));
    printf("sign-in: the browser's answer (13 cases), the authorize address, the answers' readers, the choice of network\n");
}

// ---- friends, the watch, the lobby count ----------------------------------------------------------------------------
#define MAKER "Nin" "tendo"   // the console maker's name, as another game's title may carry it: never shown

static void test_friends_pure(void) {
    static const char kList[] =
        "{\"friends\":["
        "{\"pid\":3,\"name\":\"  Cai\\u0007o  \",\"friend_code\":\"SW-3\",\"nsa\":\"C\",\"presence\":{\"status\":1},\"color\":\"#ABC\",\"avatar\":\"i1\"},"
        "{\"pid\":\"2\",\"username\":\"ana\",\"account_hex\":\"00B\",\"presence\":{\"status\":2,\"app_id\":\"0400C3F00006E000\",\"title\":\"x\",\"app_detail\":\"Online\"},\"favorite\":true},"
        "{\"pid\":4,\"name\":\"Dan\",\"nsa\":\"d\",\"presence\":{\"status\":2,\"app_id\":\"0100\",\"title\":\"Super " MAKER " Land\"}},"
        "{\"pid\":5,\"name\":\"Eli\",\"nsa\":\"e\",\"presence\":{\"status\":3,\"app_id\":\"0100\",\"app_name\":\"Puzzle Game\"}},"
        "{\"pid\":6,\"name\":\"Fay\",\"nsa\":\"f\",\"banned\":true,\"presence\":{\"status\":2}},"
        "{\"pid\":7,\"name\":\"Gil\",\"presence\":{\"status\":1}},"
        "{\"pid\":3,\"name\":\"twice\"},{\"name\":\"no pid\"},{\"pid\":-1},17,"
        "{\"pid\":1,\"name\":\"Me\",\"nsa\":\"a\",\"presence\":{\"status\":1}},"
        "{\"pid\":8,\"name\":\"Hal\",\"nsa\":\"c\"}],"
        "\"requests\":[{\"pid\":9,\"name\":\"Ivo\"},10,\"11\",{\"pid\":9}]}";
    NxFriendList *list = calloc(1, sizeof *list);
    assert(list && nx_friends_parse(kList, list));
    assert(list->n_friends == 8 && list->n_incoming == 3 && list->n_sent == 0);
    const NxPerson *f = list->friends;
    assert(f[0].pid == 3 && !strcmp(f[0].name, "Caio") && f[0].state == NX_STATE_ONLINE && !strcmp(f[0].account, "000000000000000c") &&
           !strcmp(f[0].color, "#aabbcc") && strlen(f[0].look) == 16);
    assert(f[1].pid == 2 && !strcmp(f[1].name, "ana") && f[1].state == NX_STATE_PLAYING && !strcmp(f[1].game, "MKW") &&
           !strcmp(f[1].detail, "Online") && f[1].favorite && !strcmp(f[1].account, "000000000000000b"));
    assert(!strcmp(f[2].game, "") && f[2].state == NX_STATE_PLAYING);   // a title with the maker's name is not shown
    assert(!strcmp(f[3].game, "Puzzle Game") && f[4].banned && f[4].state == NX_STATE_OFFLINE && !f[4].game[0]);
    assert(f[5].pid == 7 && !f[5].account[0] && f[6].pid == 1 && f[7].pid == 8);
    assert(list->incoming[0].pid == 9 && list->incoming[1].pid == 10 && list->incoming[2].pid == 11 && !list->incoming[1].name[0]);
    assert(!nx_friends_parse("{\"requests\":[]}", list) && !nx_friends_parse("[]", list) && !nx_friends_parse("", list));
    assert(nx_friends_parse(kList, list));

    // the friends the game can know: an id, never the player (pid 1) nor the player's own id, nobody twice (Hal has
    // Caio's id); who plays, who is online, who is offline, by name in each
    int order[NX_GAME_FRIENDS];
    int n = nx_friends_for_game(list, 1, "000000000000000a", order, NX_GAME_FRIENDS);
    assert(n == 5 && f[order[0]].pid == 2 && f[order[1]].pid == 4 && f[order[2]].pid == 5 && f[order[3]].pid == 3 && f[order[4]].pid == 6);
    assert(nx_friends_for_game(list, 1, "000000000000000a", order, 2) == 2);
    char json[2048];
    assert(nx_friends_game_json(list, 1, "", json, sizeof json));
    EXPECT_TEXT(json, "{\"friends\":[{\"name\":\"ana\",\"online\":true,\"account\":\"000000000000000b\"},"
                      "{\"name\":\"Dan\",\"online\":true,\"account\":\"000000000000000d\"},"
                      "{\"name\":\"Eli\",\"online\":true,\"account\":\"000000000000000e\"},"
                      "{\"name\":\"Caio\",\"online\":true,\"account\":\"000000000000000c\"},"
                      "{\"name\":\"Fay\",\"online\":false,\"account\":\"000000000000000f\"}]}");
    assert(!nx_friends_game_json(list, 1, "", json, 40));
    NxPerson people[4];
    assert(nx_people_parse("{\"blocked\":[{\"pid\":7,\"name\":\"Old\"},8]}", "blocked", people, 4) == 2 && people[1].pid == 8);
    assert(nx_people_parse("{\"blocked\":[]}", "blocked", people, 4) == 0 && nx_people_parse("{}", "blocked", people, 4) == -1);

    char code[20];
    assert(nx_friend_code(" sw 1234 5678 9012 ", code) && !strcmp(code, "SW-1234-5678-9012"));
    assert(nx_friend_code("1234-5678-9012", code) && nx_friend_code("123456789012", code) && nx_friend_code("SW-1234.5678.9012", code));
    assert(nx_friend_code("\xef\xbc\x91" "234\xe2\x80\x93" "5678\xef\xbc\x8d" "9012", code) && !strcmp(code, "SW-1234-5678-9012"));
    assert(!nx_friend_code("1234-5678-901", code) && !nx_friend_code("1234-5678-90123", code) && !nx_friend_code("SW-1234-5678-901x", code) &&
           !nx_friend_code("", code) && !nx_friend_code(NULL, code) && !code[0]);
    assert(nx_backoff_s(0) == 30 && nx_backoff_s(1) == 30 && nx_backoff_s(2) == 60 && nx_backoff_s(3) == 120 && nx_backoff_s(4) == 240 &&
           nx_backoff_s(5) == 300 && nx_backoff_s(50) == 300);

    // the players in the game's lobbies: every lobby's count, else the players it lists; what is not known is no number
    static const char kLive[] = "{\"games\":[{\"titles\":[\"0100\"],\"lobbies\":[{\"count\":40}]},"
                                "{\"titles\":[\"0400C3F00006E000\"],\"lobbies\":[{\"count\":3},{\"count\":-2},{\"players\":[1,2]},7]}]}";
    assert(nx_lobby_players(kLive, NX_TITLE_ID) == 5 && nx_lobby_players(kLive, "0999") == 0 && nx_lobby_players("{}", NX_TITLE_ID) == -1);
    assert(nx_lobby_players("{\"games\":[{\"titles\":[\"" NX_TITLE_ID "\"],\"roomsAvailable\":false,\"lobbies\":[{\"count\":3}]}]}", NX_TITLE_ID) == -1);
    assert(nx_lobby_players("{\"games\":[{\"titles\":[\"" NX_TITLE_ID "\"]}]}", NX_TITLE_ID) == -1);

    // the watch (the launcher's NextendoFriendWatch): the first list is one count, then news, each once per 5 minutes
    NxFriendWatch *w = nx_watch_new();
    NxFriendEvent ev[8];
    char title[200], text[120];
    int all = NX_NOTIFY_ONLINE | NX_NOTIFY_PLAYING | NX_NOTIFY_REQUESTS;
    assert(w && nx_watch_diff(w, list, all, 1, 1000, ev, 8) == 1 && ev[0].kind == NX_EV_SUMMARY && ev[0].online == 5 && ev[0].requests == 3);
    nx_event_text(&ev[0], title, sizeof title, text, sizeof text);
    assert(!strcmp(title, "Friends online: 5") && !strcmp(text, "Friend requests: 3"));
    assert(nx_watch_diff(w, list, all, 1, 2000, ev, 8) == 0);   // nothing new
    list->friends[0].state = NX_STATE_OFFLINE;
    assert(nx_watch_diff(w, list, all, 1, 3000, ev, 8) == 0);   // going offline is not news
    list->friends[0].state = NX_STATE_ONLINE;
    list->incoming[list->n_incoming].pid = 12, snprintf(list->incoming[list->n_incoming++].name, 100, "Jo");
    assert(nx_watch_diff(w, list, all, 1, 4000, ev, 8) == 2 && ev[0].kind == NX_EV_ONLINE && !strcmp(ev[0].name, "Caio") &&
           ev[1].kind == NX_EV_REQUEST && !strcmp(ev[1].name, "Jo"));
    nx_event_text(&ev[0], title, sizeof title, text, sizeof text);
    assert(!strcmp(title, "Caio is online") && !strcmp(text, "Nextendo Network"));
    // a presence that flickers: not again within five minutes, again after
    list->friends[0].state = NX_STATE_OFFLINE;
    nx_watch_diff(w, list, all, 1, 5000, ev, 8);
    list->friends[0].state = NX_STATE_ONLINE;
    assert(nx_watch_diff(w, list, all, 1, 6000, ev, 8) == 0);
    list->friends[0].state = NX_STATE_OFFLINE;
    nx_watch_diff(w, list, all, 1, 7000, ev, 8);
    list->friends[0].state = NX_STATE_PLAYING, snprintf(list->friends[0].game, sizeof list->friends[0].game, "MKW");
    assert(nx_watch_diff(w, list, all, 1, 4000 + 5 * 60000, ev, 8) == 1 && ev[0].kind == NX_EV_PLAYING);   // another kind: told
    nx_event_text(&ev[0], title, sizeof title, text, sizeof text);
    assert(!strcmp(title, "Caio is playing MKW"));
    list->friends[0].state = NX_STATE_OFFLINE;
    nx_watch_diff(w, list, all, 1, 400000, ev, 8);
    list->friends[0].state = NX_STATE_ONLINE;
    assert(nx_watch_diff(w, list, all, 1, 4000 + 5 * 60000 + 1, ev, 8) == 1 && ev[0].kind == NX_EV_ONLINE);
    // the switches: nothing about presence when both are off; and the player themself is never news
    list->friends[5].state = NX_STATE_OFFLINE, list->friends[6].state = NX_STATE_OFFLINE;
    nx_watch_diff(w, list, all, 1, 900000, ev, 8);
    list->friends[5].state = NX_STATE_ONLINE, list->friends[6].state = NX_STATE_ONLINE;
    assert(nx_watch_diff(w, list, NX_NOTIFY_REQUESTS, 1, 901000, ev, 8) == 0);
    // someone the player had asked is a friend now; more than three arrivals at once are one count
    NxFriendList *next = calloc(1, sizeof *next);
    assert(next);
    *next = *list;
    next->sent[next->n_sent++].pid = 20;
    nx_watch_diff(w, next, all, 1, 2000000, ev, 8);
    next->n_sent = 0;
    next->friends[next->n_friends].pid = 20, snprintf(next->friends[next->n_friends++].name, 100, "Kim");
    for (int i = 0; i < next->n_friends; i++) next->friends[i].state = NX_STATE_OFFLINE;
    nx_watch_diff(w, next, all, 1, 2001000, ev, 8);
    assert(nx_watch_diff(w, next, all, 1, 2002000, ev, 8) == 0);
    for (int i = 0; i < 5; i++) next->friends[i].state = NX_STATE_ONLINE, next->friends[i].banned = 0;
    n = nx_watch_diff(w, next, all, 1, 9000000, ev, 8);
    assert(n == 1 && ev[0].kind == NX_EV_SUMMARY && ev[0].online == 5 && ev[0].requests == 0);
    nx_watch_free(w);
    w = nx_watch_new();
    *next = *list;
    next->n_friends = 2, next->n_sent = 1, next->sent[0].pid = 20;
    assert(nx_watch_diff(w, next, 0, 1, 1, ev, 8) == 0);   // every switch off: not even the first count
    next->n_sent = 0, next->friends[2] = (NxPerson){.pid = 20, .name = "Kim", .state = NX_STATE_ONLINE}, next->n_friends = 3;
    assert(nx_watch_diff(w, next, all, 1, 2, ev, 8) == 1 && ev[0].kind == NX_EV_ACCEPTED && !strcmp(ev[0].name, "Kim"));
    nx_watch_free(w);
    free(next), free(list);

    // pictures: the colour, the key that tells a change, a file's name
    char color[8], key[17], key2[17], id[21], id2[21];
    assert(nx_hex_color(" #3AF ", color) && !strcmp(color, "#33aaff") && nx_hex_color("#A1b2C3", color) && !strcmp(color, "#a1b2c3"));
    assert(!nx_hex_color("#12", color) && !nx_hex_color("red", color) && !nx_hex_color("#12345g", color) && !nx_hex_color(NULL, color) && !color[0]);
    nx_look_of("{\"pid\":3,\"color\":\"#ABC\",\"avatar\":\"i1\"}", color, key);
    nx_look_of("{\"pid\":3,\"color\":\"#ABC\",\"avatar\":\"i2\"}", color, key2);
    assert(strlen(key) == 16 && strcmp(key, key2) && !strcmp(color, "#aabbcc"));
    nx_look_of("{\"pid\":9,\"color\":\"#aabbcc\",\"avatar\":\"i1\"}", color, key2);
    assert(!strcmp(key, key2));   // of the look, not of the person
    nx_avatar_id(1002, id), nx_avatar_id(1003, id2);
    assert(strlen(id) == 20 && strcmp(id, id2) && !strstr(id, "1002"));
    static const uint8_t kJpeg[16] = {0xFF, 0xD8, 0xFF, 0xE0}, kPng[16] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    assert(nx_avatar_is_picture(kJpeg, 16) && nx_avatar_is_picture(kPng, 16) && !nx_avatar_is_picture(kJpeg, 15) &&
           !nx_avatar_is_picture("<html><body>....", 16) && !nx_avatar_is_picture(NULL, 16));
    printf("friends: the lists, the game's friends, friend codes, the lobby count, the watch (first count, news, 5 min), pictures' names\n");
}

// ---- files -------------------------------------------------------------------------------------------------------------
static char g_dir[600];

static const char *in_dir(const char *name) {
    static char path[4][800];
    static int at;
    char *p = path[at++ & 3];
#ifdef _WIN32
    snprintf(p, 800, "%s\\%s", g_dir, name);
#else
    snprintf(p, 800, "%s/%s", g_dir, name);
#endif
    return p;
}

static int file_holds(const char *path, const char *text) {
    static char raw[8192];
    long n = plat_read_file(path, raw, sizeof raw);
    size_t k = strlen(text);
    for (long i = 0; n >= (long)k && i + (long)k <= n; i++)
        if (!memcmp(raw + i, text, k)) return 1;
    return 0;
}

static void test_secret(void) {
    const char *path = in_dir("secret.dat");
    char out[128];
    assert(plat_mkdirs(in_dir("a/b")) || plat_mkdirs(in_dir("a\\b")));
    assert(plat_secret_get(path, "purpose", out, sizeof out) < 0);   // none yet
    assert(plat_secret_set(path, "purpose", "refresh-token-one", 17));
    assert(plat_secret_get(path, "purpose", out, sizeof out) == 17 && !memcmp(out, "refresh-token-one", 17));
    assert(plat_secret_set(path, "purpose", "refresh-token-two!", 18));   // replaced in one step: no temporary stays
    assert(plat_secret_get(path, "purpose", out, sizeof out) == 18 && !memcmp(out, "refresh-token-two!", 18));
    assert(plat_read_file(in_dir("secret.dat.tmp"), out, sizeof out) < 0);
    assert(plat_secret_get(path, "purpose", out, 4) < 0);   // never a part of it
#ifdef _WIN32
    assert(!file_holds(path, "refresh-token"));                       // protected for this user (DPAPI)
    assert(plat_secret_get(path, "another purpose", out, sizeof out) < 0);
    assert(plat_write_private(path, "not a protected blob", 20) && plat_secret_get(path, "purpose", out, sizeof out) < 0);
#else
    struct stat st;
    assert(!stat(path, &st) && (st.st_mode & 0777) == 0600);          // this user only
    assert(!chmod(path, 0644) && plat_secret_get(path, "purpose", out, sizeof out) < 0);   // opened up: not a secret any more
#endif
    plat_secret_clear(path);
    assert(plat_read_file(path, out, sizeof out) < 0 && plat_secret_get(path, "purpose", out, sizeof out) < 0);
    plat_secret_clear(path);   // twice is nothing
    assert(!plat_open_url("file:///etc/passwd") && !plat_open_url("calc.exe") && !plat_open_url(NULL));   // an address only
    printf("secret: kept, replaced in one step, read whole or not at all, %s, cleared\n",
#ifdef _WIN32
           "protected for this user (not readable in the file, not with another purpose)"
#else
           "mode 0600 (and refused once others can read it)"
#endif
    );
}

// ---- end to end against the fake provider ---------------------------------------------------------------------------
static char g_origin[128];
static char g_body[65536];

static int fake(const char *method, const char *path, const char *json) {
    char url[400];
    snprintf(url, sizeof url, "%s%s", g_origin, path);
    PlatHttpRequest q = {.method = method, .url = url, .body = json, .body_len = json ? strlen(json) : 0, .timeout_ms = 5000, .no_redirect = 1};
    return plat_http_ex(&q, g_body, sizeof g_body).status;
}

static const char *state_of(const char *key) {   // a value of GET /fake/state
    assert(fake("GET", "/fake/state", NULL) == 200);
    return nxj_get(nxj_value(g_body), key);
}

static int64_t state_int(const char *key) {
    int64_t n = -1;
    nxj_int(state_of(key), &n);
    return n;
}

static void state_text(const char *key, char *out, size_t cap) {
    if (!nxj_str(state_of(key), out, cap)) out[0] = 0;
}

static int64_t calls(const char *path) {
    int64_t n = 0;
    nxj_int(nxj_get(state_of("calls"), path), &n);
    return n;
}

static int presence_said(void) {   // the status last said, -1 when none
    int64_t n = -1;
    nxj_int(nxj_get(state_of("presence"), "status"), &n);
    return (int)n;
}

#define WAIT(cond)                                                                 \
    do {                                                                           \
        int waited_ = 0;                                                           \
        while (!(cond) && waited_++ < 1500) plat_sleep_ms(10);                     \
        if (!(cond)) {                                                             \
            fprintf(stderr, "%s:%d: waited 15 s for %s\n", __FILE__, __LINE__, #cond); \
            assert(!"it never happened");                                          \
        }                                                                          \
    } while (0)

static NxView view(void) {
    NxView v;
    nextendo_view(&v);
    return v;
}

// The "browser": the page asks the system to open the address; the test keeps it and plays the player.
static char g_opened[1000];
static int32_t g_opens;
static int browser(const char *url) {
    snprintf(g_opened, sizeof g_opened, "%s", url);
    plat_inc(&g_opens);
    return 1;
}
static int no_browser(const char *url) {
    snprintf(g_opened, sizeof g_opened, "%s", url);
    plat_inc(&g_opens);
    return 0;
}

static int get(const char *url) {
    PlatHttpRequest q = {.method = "GET", .url = url, .timeout_ms = 5000, .no_redirect = 1};
    return plat_http_ex(&q, g_body, sizeof g_body).status;
}

// Signs in on the fake provider's page (or refuses there) and comes back to the mod's 127.0.0.1 address.
static int browser_goes(const char *how) {
    char url[1100], back[1100];
    snprintf(url, sizeof url, "%s&fake=%s", g_opened, how);
    assert(get(url) == 200 && nxj_str(nxj_get(nxj_value(g_body), "redirect"), back, sizeof back));
    assert(!strncmp(back, "http://127.0.0.1:", 17));
    return get(back);
}

// Options > Servers with the provider Nextendo: the choice, then the account (the announcer is a closed local port: a
// switch to MKWMP servers in this test never reaches a real one).
#define PROVIDER_NX "section \"Choose your provider\"\nrow_choice srv.provider \"Provider\" 1 [MKWMP|Nextendo]\n"
// Options > Profile: the Nextendo account; Options > Servers: the provider and the network's state
static int build_page(void) { return fake_ui_build(MKW_UI_NAV_ITEM, "options/profile", 0, g_text, sizeof g_text); }
static int build_servers(void) { return fake_ui_build(MKW_UI_NAV_ITEM, "options/servers", 0, g_text, sizeof g_text); }

static void vault(char *out, size_t cap) {   // the refresh token the protected file holds now ("" when none)
    static char path[1000];
    char key[64], id[17], name[48];
    int n = snprintf(key, sizeof key, "mkwmp nextendo vault %d", 1001);
    nx_sha256_hex(key, (size_t)n, id, 16);
    snprintf(name, sizeof name, "nextendo-%s.dat", id);
    assert(nextendo_data_path(path, sizeof path, name));
    long got = plat_secret_get(path, "mkwmp/nextendo/refresh-token/v1", out, cap - 1);
    out[got > 0 ? got : 0] = 0;
#ifdef _WIN32
    if (got > 0) assert(!file_holds(path, out));
#endif
}

#ifdef _WIN32
enum { HAVE_CLIPBOARD = 1 };   // the page's "Copy" rows: only where the mod reaches a clipboard
#else
enum { HAVE_CLIPBOARD = 0 };
#endif

static void sign_in_and_use(void) {
    char data[800], home[800], disk[NX_REFRESH_MAX], good[NX_REFRESH_MAX], before[NX_REFRESH_MAX];
    snprintf(data, sizeof data, "%s", in_dir("data"));
    snprintf(home, sizeof home, "%s", in_dir("home"));
    assert(plat_mkdirs(home));
    plat_set_home(home);
    nextendo_auth_set_origin(g_origin);
    nextendo_auth_set_data_dir(data);
    nextendo_auth_set_browser(no_browser);
    nx_avatars_enable(0);

    // ---- the start screen: nobody is signed in
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, home);
    fake_ui_setting("play_on", "nextendo");
    fake_ui_setting("beholder", "http://127.0.0.1:9");
    assert(mkwmp_ui_start(fake_ui_api(), "test") && nextendo_service_threads() == 1);
    nx_avatars_enable(0);   // the page turned them on (the fake has textures): the pictures section below does it itself
    fake_ui_dump(g_text, sizeof g_text);
    EXPECT_TEXT(g_text, "page options sidebar \"MKWMP\"\nnav options/profile \"Profile\" icon=user order=10\nnav options/servers \"Servers\" icon=globe order=20\npage hidden-servers content \"Hidden servers\"\n"
                        "page blocked content \"Blocked Players\"\n");
    WAIT(view().loaded);
    assert(!view().linked && view().play_on == NX_PLAY_NEXTENDO && !view().mode && !view().in_game);
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/servers", 1, g_text, sizeof g_text) == 5);
    EXPECT_TEXT(g_text,
                PROVIDER_NX
                "section \"Nextendo Network\"\n"
                "text warn \"No Nextendo account linked.\"\n"
                "text dim \"Your Nextendo account is in Options > Profile.\"\n");
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/profile", 1, g_text, sizeof g_text) == 5);
    EXPECT_TEXT(g_text,
                "section \"Nextendo Network\"\n"
                "text normal \"Link your Nextendo account to race online on Nextendo Network.\"\n"
                "text dim \"Linking opens nextendo.network in your browser and stays on this device. Nothing of it is sent to MKWMP servers.\"\n"
                "button nx.signin \"Link Nextendo account\" primary\n"
                "row_action nx.create \"Create a Nextendo Account\"\n");
    NxSession *session = calloc(1, sizeof *session);
    assert(session);
    nextendo_auth_session(session);
    assert(session->state == NX_REFUSED && !strcmp(session->reason, "unlinked") && calls("/api/oauth/token") == 0);
    assert(fake_ui_build(MKW_UI_PAGE, "blocked", 1, g_text, sizeof g_text) == 1);
    EXPECT_TEXT(g_text, "text normal \"Blocked players are kept on Nextendo Network. MKWMP servers have no block list.\"\n");

    // ---- a sign-in where no browser opens (Steam's Game Mode): the address is on the page; cancelled
    fake_ui_press("nx.signin");
    build_page();
    WAIT(view().linking && view().link_url[0]);
    assert(!view().browser_opened && plat_load(&g_opens) == 1 && !strcmp(view().link_url, g_opened));
    assert(strstr(g_opened, "/api/oauth/authorize?response_type=code&client_id=nxc_n38IaT09cMAh&redirect_uri=http%3A%2F%2F127.0.0.1%3A") &&
           strstr(g_opened, "&code_challenge_method=S256&scope=identity%20friends%20presence%20game.matchmaking&state="));
    int n = build_page();
    assert(strstr(g_text, "busy \"Waiting for the browser\"\ntext normal \"No browser could be opened from here. Open this address in a "
                          "browser on this device:\"\ntext dim \"http://127.0.0.1:") &&
           strstr(g_text, "button nx.cancel \"Cancel\" normal\n") && n >= 5 && !strstr(g_text, "nx.signin"));
    assert(!nextendo_sign_in());   // one at a time
    fake_ui_press("nx.cancel");
    build_page();
    WAIT(!view().linking);
    assert(!view().linked && !strcmp(view().note, "Linking cancelled.") && !view().note_error);

    // ---- refused on the provider's page
    nextendo_auth_set_browser(browser);
    fake_ui_press("nx.signin");
    build_page();
    WAIT(view().linking && plat_load(&g_opens) == 2 && view().browser_opened);
    assert(browser_goes("deny") == 200 && strstr(g_body, "The sign-in did not work"));
    WAIT(!view().linking);
    assert(!view().linked && view().note_error && strstr(view().note, "not allowed"));

    // ---- the real one. What is not this sign-in's answer changes nothing: another path, a wrong state, a POST.
    fake_ui_press("nx.signin");
    build_page();
    WAIT(view().linking && plat_load(&g_opens) == 3);
    char local[200], url[400];
    const char *port = strstr(g_opened, "127.0.0.1%3A");
    assert(port);
    snprintf(local, sizeof local, "http://127.0.0.1:%d", atoi(port + 12));
    snprintf(url, sizeof url, "%s/favicon.ico", local);
    assert(get(url) == 404);
    snprintf(url, sizeof url, "%s/callback?code=stolen&state=guess", local);
    assert(get(url) == 400);
    snprintf(url, sizeof url, "%s/callback", local);
    PlatHttpRequest post = {.method = "POST", .url = url, .body = "x", .body_len = 1, .timeout_ms = 5000, .no_redirect = 1};
    assert(plat_http_ex(&post, g_body, sizeof g_body).status == 405);
    {   // a connection that says nothing does not hold up the answer
        plat_net_init();
        PlatSock idle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        struct sockaddr_in sa = {0};
        sa.sin_family = AF_INET, sa.sin_port = htons((unsigned short)atoi(port + 12)), sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        assert(idle != PLAT_NO_SOCK && !connect(idle, (struct sockaddr *)&sa, sizeof sa));
        assert(view().linking && calls("/api/oauth/token") == 0);
        assert(browser_goes("json") == 200 && strstr(g_body, "You are signed in") && !strstr(g_body, "code"));
        plat_sock_close(idle);
    }
    WAIT(view().linked && !view().linking);
    NxView v = view();
    assert(v.pid == 1001 && !strcmp(v.username, "bia") && !strcmp(v.friend_code, "SW-1111-2222-3333") && v.mode &&
           !strcmp(v.note, "Signed in as bia.") && !v.note_error && !v.link_url[0]);
    assert(fake_ui_setting_is("nx_pid", "1001") && fake_ui_setting_is("nx_username", "bia") &&
           fake_ui_setting_is("nx_friend_code", "SW-1111-2222-3333") && fake_ui_setting_is("play_on", "nextendo"));
    // the refresh token: in the protected file (and nowhere in the settings), the one the provider holds good
    vault(disk, sizeof disk);
    state_text("refresh", good, sizeof good);
    assert(disk[0] && !strcmp(disk, good) && !strncmp(disk, "rt_", 3));
    assert(calls("/api/oauth/token") == 1 && state_int("refreshes") == 0);
    snprintf(url, sizeof url, "%s/callback?code=late&state=x", local);
    assert(get(url) == 0);   // the port is closed once the answer came

    // who the account is and whether it may go online: asked once, shown
    WAIT(view().standing == NX_STANDING_ALLOWED && !view().checking);
    assert(build_page() >= 9);
    WAIT((build_servers(), nx_friends_lobby_players() == 10));   // the count is asked for while Servers shows it
    assert(build_servers() == 6);
    EXPECT_TEXT(g_text,
                PROVIDER_NX
                "section \"Nextendo Network\"\n"
                "text ok \"Connected to Nextendo Network.\"\n"
                "text dim \"Players in lobbies now: 10\"\n"
                "text dim \"Your Nextendo account is in Options > Profile.\"\n");
    assert(build_page() == 10 + HAVE_CLIPBOARD);
    EXPECT_TEXT(g_text,
                "section \"Nextendo Network\"\n"
                "card nx.account \"bia\" \"Friend code SW-1111-2222-3333\" icon=avatar ok\n"
                "text dim \"Account ID: 1001\"\n"
                "text ok \"This account can go online.\"\n"
                "row_action nx.check \"Check again\"\n"
#ifdef _WIN32
                "row_action nx.copycode \"Copy friend code\" \"SW-1111-2222-3333\"\n"
#endif
                "row_toggle nx.show \"Show me online to friends\" on\n"
                "row_action nx.blocked \"Blocked players\"\n"
                "text dim \"Unlinking forgets the account on this device. You can link it again any time.\"\n"
                "button nx.signout \"Unlink\" danger\n"
                "text info \"Signed in as bia.\"\n");
    assert(!strstr(g_text, "rt_") && !strstr(g_text, "at_") && !strstr(g_text, "nx2"));   // no token is ever on a page

    // ---- friends: the first list, the presence, the notice
    static NxFriendsView fv;
    WAIT((nx_friends_view(&fv), fv.loaded));
    assert(fv.on && fv.list.n_friends == 2 && fv.list.n_incoming == 1 && fv.list.n_sent == 0);
    assert(fv.list.friends[0].pid == 1002 && !strcmp(fv.list.friends[0].name, "Luna") && fv.list.friends[0].state == NX_STATE_ONLINE &&
           !strcmp(fv.list.friends[0].account, "a1b2c3d4e5f60708") && !strcmp(fv.list.friends[0].color, "#33aaff"));
    int online = 0, requests = 0;
    nx_friends_counts(&online, &requests);
    assert(online == 1 && requests == 1);
    WAIT(presence_said() == 1);   // online, in the start screen
    WAIT(fake_ui_count(MKW_UI_TOAST) == 1);
    fake_ui_dump(g_text, sizeof g_text);
    assert(strstr(g_text, "info \"Friends online: 1\" \"Friend requests: 1\"\n"));
    // what the game is given (GET /local/v1/friends): friends with an id, never the player
    char buf[4096];
    const char *body;
    assert(nx_local_request("GET", "/local/v1/friends", NULL, buf, sizeof buf, &body) == 200 && body == buf);
    EXPECT_TEXT(buf, "{\"friends\":[{\"name\":\"Luna\",\"online\":true,\"account\":\"a1b2c3d4e5f60708\"},"
                     "{\"name\":\"Rafa\",\"online\":false,\"account\":\"0000000000000bbb\"}]}");
    assert(nx_local_request("GET", "/local/v1/voice", NULL, buf, sizeof buf, &body) == 200 && !strcmp(buf, "{\"enabled\":false}"));
    assert(nx_local_request("POST", "/local/v1/seat", NULL, buf, sizeof buf, &body) == 404);

    // ---- the refresh token rotates: the newest is on disk before the access token it came with is used
    // (the service's thread is held meanwhile: this thread's calls are the only ones that renew anything)
    nextendo_auth_hold(1);
    snprintf(before, sizeof before, "%s", disk);
    assert(fake("POST", "/fake/control", "{\"expire_access\":true}") == 200);
    assert(nextendo_call("GET", "/api/oauth/userinfo", NULL, buf, sizeof buf, NULL, NULL) == NXE_OK && strstr(buf, "\"bia\""));
    vault(disk, sizeof disk);
    state_text("refresh", good, sizeof good);
    assert(strcmp(disk, before) && !strcmp(disk, good) && state_int("refreshes") == 1);

    // ---- a crash between the write and the use: the process dies right after the new token is on disk
    snprintf(before, sizeof before, "%s", disk);
    nextendo_auth_crash_after_save(1);
    nextendo_auth_expire_access();
    assert(nextendo_call("GET", "/api/oauth/userinfo", NULL, buf, sizeof buf, NULL, NULL) == NXE_UNREACHABLE);
    vault(disk, sizeof disk);
    state_text("refresh", good, sizeof good);
    assert(strcmp(disk, before) && !strcmp(disk, good) && state_int("refreshes") == 2);   // the newest survived
    // the "next process" has nothing in memory: it reads the file and goes on, with no dead token ever sent
    assert(nextendo_call("GET", "/api/oauth/userinfo", NULL, buf, sizeof buf, NULL, NULL) == NXE_OK);
    assert(state_int("refreshes") == 3 && state_int("dead_refresh_tries") == 0);
    {   // and the token from before the crash is dead: had it been the one on disk, the sign-in would be lost
        char form[1400];
        const char *pairs[] = {"grant_type", "refresh_token", "refresh_token", before, "client_id", NX_CLIENT_ID};
        assert(nextendo_form_encode(form, sizeof form, pairs, 3));
        snprintf(url, sizeof url, "%s/api/oauth/token", g_origin);
        PlatHttpRequest dead = {.method = "POST", .url = url, .body = form, .body_len = strlen(form),
                                .content_type = "application/x-www-form-urlencoded", .timeout_ms = 5000, .no_redirect = 1};
        assert(plat_http_ex(&dead, g_body, sizeof g_body).status == 400 && state_int("dead_refresh_tries") == 1);
    }

    // ---- the other process of the mod renewed it meanwhile (the start screen and the game share the file)
    {
        char form[1400], path[1000], key[64], id[17], name[48];
        vault(disk, sizeof disk);
        const char *pairs[] = {"grant_type", "refresh_token", "refresh_token", disk, "client_id", NX_CLIENT_ID};
        assert(nextendo_form_encode(form, sizeof form, pairs, 3));
        snprintf(url, sizeof url, "%s/api/oauth/token", g_origin);
        PlatHttpRequest other = {.method = "POST", .url = url, .body = form, .body_len = strlen(form),
                                 .content_type = "application/x-www-form-urlencoded", .timeout_ms = 5000, .no_redirect = 1};
        NxTokens *t = malloc(sizeof *t);
        assert(t && plat_http_ex(&other, g_body, sizeof g_body).status == 200 && nextendo_parse_tokens(g_body, NULL, t));
        int k = snprintf(key, sizeof key, "mkwmp nextendo vault %d", 1001);
        nx_sha256_hex(key, (size_t)k, id, 16);
        snprintf(name, sizeof name, "nextendo-%s.dat", id);
        assert(nextendo_data_path(path, sizeof path, name) && plat_secret_set(path, "mkwmp/nextendo/refresh-token/v1", t->refresh, strlen(t->refresh)));
        free(t);
        nextendo_auth_expire_access();   // this process still holds the token the other one used up
        assert(nextendo_call("GET", "/api/oauth/userinfo", NULL, buf, sizeof buf, NULL, NULL) == NXE_OK);
        assert(state_int("dead_refresh_tries") == 2);   // refused once, then the file's
        vault(disk, sizeof disk);
        state_text("refresh", good, sizeof good);
        assert(!strcmp(disk, good));
    }

    // ---- the session the game asks for
    nextendo_auth_session(session);
    assert(session->state == NX_READY && !strncmp(session->token, "nx2", 3) && session->pid == 1001 && !strcmp(session->username, "bia") &&
           !strcmp(session->friend_code, "SW-1111-2222-3333") && !strcmp(session->server_host, "nex.fake.test") &&
           !strcmp(session->nat_host, "nat.fake.test") && !strcmp(session->ca_file, "nextendo-ca.pem") && session->account_id == 0x3e9);
    assert(session->expires_at > 0 && nextendo_served());
    {
        char pem[400], path[1000];
        assert(plat_home_path(path, sizeof path, "nextendo-ca.pem"));
        long got = plat_read_file(path, pem, sizeof pem - 1);
        assert(got > 0);
        pem[got] = 0;
        EXPECT_TEXT(pem, "-----BEGIN CERTIFICATE-----\nMIIBfakeFAKEfake\n-----END CERTIFICATE-----\n");
    }
    int64_t nex = calls("/api/nex-token"), status = calls("/api/online-status");
    char first[NX_TOKEN_MAX];
    snprintf(first, sizeof first, "%s", session->token);
    nextendo_auth_session(session);   // asked again at each token load: the token in hand, the check within its minute
    assert(session->state == NX_READY && !strcmp(session->token, first) && calls("/api/nex-token") == nex && calls("/api/online-status") == status);
    nextendo_auth_hold(0);
    WAIT(presence_said() == 2);       // playing, once the game got its session
    assert(fake("GET", "/fake/state", NULL) == 200 && strstr(g_body, "\"app_id\": \"" NX_TITLE_ID "\""));
    // refused: told once, the game stays offline; "online somewhere else" is this game itself once it was served
    assert(fake("POST", "/fake/control", "{\"online\":{\"allow\":false,\"reason\":\"elsewhere\"}}") == 200);
    nextendo_auth_expire_game_token();
    nextendo_auth_session(session);
    assert(session->state == NX_READY && strcmp(session->token, first) && calls("/api/nex-token") == nex + 1);
    assert(fake("POST", "/fake/control", "{\"online\":{\"allow\":false,\"reason\":\"unverified\"}}") == 200);
    nextendo_auth_expire_game_token();
    int toasts = fake_ui_count(MKW_UI_TOAST);
    nextendo_auth_session(session);
    assert(session->state == NX_REFUSED && !strcmp(session->reason, "unverified") && !session->token[0] && strstr(session->message, "e-mail"));
    assert(view().standing == NX_STANDING_REFUSED && fake_ui_count(MKW_UI_TOAST) == toasts + 1);
    nextendo_auth_session(session);
    assert(session->state == NX_REFUSED && fake_ui_count(MKW_UI_TOAST) == toasts + 1);   // said once
    assert(fake("POST", "/fake/control", "{\"online\":{\"allow\":true,\"reason\":\"\"}}") == 200);
    nextendo_auth_expire_game_token();
    nextendo_auth_session(session);
    assert(session->state == NX_READY);
    nx_wipe(session, sizeof *session);
    free(session);

    // ---- managing the friends list
    assert(!nx_friends_add("12345") && (nx_friends_view(&fv), fv.note_error && strstr(fv.note, "twelve digits")));
    assert(!nx_friends_add("sw 1111 2222 3333") && (nx_friends_view(&fv), strstr(fv.note, "your own")));
    assert(nx_friends_add("5555 6666 7777"));
    WAIT((nx_friends_view(&fv), fv.list.n_sent == 1 && !fv.busy));
    assert(!strcmp(fv.note, "Friend request sent to Dani.") && !fv.note_error && fv.list.sent[0].pid == 1005);
    assert(nx_friends_add("SW-9999-9999-9999"));
    WAIT((nx_friends_view(&fv), !fv.busy && fv.note_error));
    EXPECT_TEXT(fv.note, "No player has this friend code.");
    assert(nx_friends_act(NX_VERB_ACCEPT, 1004));
    WAIT((nx_friends_view(&fv), fv.list.n_friends == 3 && fv.list.n_incoming == 0 && !fv.busy));
    EXPECT_TEXT(fv.note, "You and Zed are friends now.");
    assert(nx_friends_favorite(1002, 1));
    WAIT((nx_friends_view(&fv), fv.list.friends[0].favorite && !fv.busy));
    assert(nx_friends_act(NX_VERB_DECLINE, 1004));   // no such request any more
    WAIT((nx_friends_view(&fv), !fv.busy && fv.note_error));
    EXPECT_TEXT(fv.note, "That request is no longer there.");
    // news while the game runs: a friend starts playing, someone asks
    toasts = fake_ui_count(MKW_UI_TOAST);
    assert(fake("POST", "/fake/control", "{\"presence\":{\"1003\":2},\"request_from\":1006}") == 200);
    nx_friends_open();
    WAIT((nx_friends_view(&fv), fv.list.n_incoming == 1 && fv.list.friends[1].state == NX_STATE_PLAYING));
    assert(!strcmp(fv.list.friends[1].game, "MKW") && !strcmp(fv.list.friends[1].detail, "Online"));
    WAIT(fake_ui_count(MKW_UI_TOAST) >= toasts + 2 || fake_ui_count(MKW_UI_TOAST) == 4);   // at most 4 are shown at once
    fake_ui_dump(g_text, sizeof g_text);
    assert(strstr(g_text, "\"Rafa is playing MKW\" \"Nextendo Network\"\n") && strstr(g_text, "\"Kai wants to be your friend\""));

    // ---- blocked players: the page, a block, an unblock from the page
    assert(fake_ui_build(MKW_UI_PAGE, "blocked", 1, g_text, sizeof g_text) >= 3);
    WAIT((nx_friends_view(&fv), fv.n_blocked == 1));
    assert(fv.n_recent == 0);   // Dani was asked, Luna is a friend, Old is blocked
    assert(nx_friends_act(NX_VERB_BLOCK, 1002));
    WAIT((nx_friends_view(&fv), fv.n_blocked == 2 && fv.list.n_friends == 2 && !fv.busy));
    assert(fake_ui_build(MKW_UI_PAGE, "blocked", 0, g_text, sizeof g_text) == 6);
    EXPECT_TEXT(g_text,
                "text dim \"Blocked players are not your friends and cannot send you friend requests.\"\n"
                "list_begin blocked.list \"Nobody is blocked.\"\n"
                "list_item blocked.1007 \"Old\" \"SW-7777-8888-9999\" icon=avatar [Unblock]\n"
                "list_item blocked.1002 \"Luna\" \"SW-2222-3333-4444\" icon=avatar [Unblock]\n"
                "list_end\n"
                "text info \"Luna is blocked.\"\n");
    fake_ui_press_action("blocked.1007", 0);
    fake_ui_build(MKW_UI_PAGE, "blocked", 0, g_text, sizeof g_text);
    WAIT((nx_friends_view(&fv), fv.n_blocked == 1 && !fv.busy));
    EXPECT_TEXT(fv.note, "Old is no longer blocked.");
    assert(fake_ui_build(MKW_UI_PAGE, "blocked", 0, g_text, sizeof g_text) == 5 && !strstr(g_text, "blocked.1007"));

    // ---- pictures: asked only once something can draw them; without the sign-in; kept by hashes, within the limits
    assert(calls("/api/avatar") == 0);
    nx_avatars_enable(1);
    nx_friends_open();
    int count = 0;
    long long bytes = 0;
    // the player, the friends Rafa and Zed, Kai who asked, Dani who was asked, Old who was met: six are asked for.
    // 1001, 1006, 1005 and 1007 have a picture; Rafa's answer is not a picture and Zed has none. Never the blocked Luna.
    WAIT(calls("/api/avatar") == 6);
    WAIT((nx_avatars_held(&count, &bytes), count == 4));
    int64_t asked = calls("/api/avatar");
    assert(bytes == 4 * 1988 && asked == 6 && state_int("avatar_auth") == 0);
    char path[1000], other[1000];
    assert(nx_avatars_path(1001, path, sizeof path) && !nx_avatars_path(1003, other, sizeof other) && !nx_avatars_path(1004, other, sizeof other) &&
           !nx_avatars_path(1002, other, sizeof other));
    assert(strstr(path, "nextendo-avatars") && !strstr(path, "1001") && strstr(path, ".img") && file_holds(path, "\x89PNG"));
    nx_friends_open();
    plat_sleep_ms(400);
    assert(calls("/api/avatar") == asked);   // nothing is due: nothing is asked
    // the account's card: its picture is a texture (made once); a picture that does not decode leaves the letter disc
    int made0 = 0, made1 = 0;
    fake_ui_texture_calls(&made0, NULL, NULL);
    build_page();
    assert(strstr(g_text, "card nx.account \"bia\" \"Friend code SW-1111-2222-3333\" icon=avatar+texture ok\n"));
    uint32_t tex = avatar_texture(1001);
    assert(tex && avatar_texture(1001) == tex && avatar_textures_created() == 1);
    fake_ui_texture_calls(&made1, NULL, NULL);
    assert(made1 == made0 + 1);
    assert(avatar_texture(1006) == 0 && avatar_texture(1006) == 0 && avatar_texture(1003) == 0 && avatar_textures_created() == 1);
    fake_ui_texture_calls(&made1, NULL, NULL);
    assert(made1 == made0 + 1);   // the JPEG header of 1006 does not decode: nothing is uploaded
    nx_avatars_forget();                     // "the next process" reads the folder's index
    nx_avatars_held(&count, &bytes);
    assert(count == 4 && bytes == 4 * 1988 && nx_avatars_path(1001, other, sizeof other) && !strcmp(path, other));
    // someone chose another picture: theirs is asked again; with room for two only, the least recently wanted goes
    nx_avatars_set_limit(2 * 1988 + 100);
    assert(fake("POST", "/fake/control", "{\"avatar\":{\"1006\":\"icon-new\"}}") == 200);
    nx_friends_open();
    WAIT(calls("/api/avatar") == asked + 1);
    WAIT((nx_avatars_held(&count, &bytes), count == 2 && bytes == 2 * 1988));
    assert(nx_avatars_path(1006, other, sizeof other));
    nx_avatars_set_limit(0);

    // ---- Nextendo says to wait (429): its Retry-After is obeyed, the page says why the list does not come
    int64_t lists = calls("/api/friends");
    assert(fake("POST", "/fake/control", "{\"limit\":\"/api/friends\",\"retry_after\":120}") == 200);
    nx_friends_open();
    WAIT((nx_friends_view(&fv), fv.note_error && strstr(fv.note, "Too many requests")));
    assert(strstr(fv.note, "120 s") && fv.loaded && fv.list.n_friends == 2);   // what was known stays
    nx_friends_open();
    plat_sleep_ms(300);
    assert(calls("/api/friends") == lists + 1);   // nothing is asked before it is over

    // ---- the choice of network: MKWMP servers (friends see the player offline, nothing of the lists stays), and back
    fake_ui_value_int("srv.provider", 0);
    build_servers();
    WAIT(!view().mode && view().play_on == NX_PLAY_MKWMP && fake_ui_setting_is("play_on", "mkwmp"));
    WAIT(presence_said() == 0 && (nx_friends_view(&fv), !fv.on && !fv.loaded && fv.list.n_friends == 0));
    assert(view().linked);   // the account stays linked
    build_servers();
    assert(strstr(g_text, "row_choice srv.provider \"Provider\" 0 [MKWMP|Nextendo]\n") && !strstr(g_text, "nx.signout") &&
           !strstr(g_text, "Nextendo Network\"\n"));
    assert(fake_ui_build(MKW_UI_PAGE, "blocked", 1, g_text, sizeof g_text) == 1);
    fake_ui_value_int("srv.provider", 1);
    build_servers();
    WAIT(view().mode && fake_ui_setting_is("play_on", "nextendo"));
    WAIT((nx_friends_view(&fv), fv.loaded && fv.list.n_friends == 2));
    fake_ui_value_int("nx.show", 0);   // "Show me online to friends" off: offline is said
    build_page();
    WAIT(!view().show_online && fake_ui_setting_is("nx_show_online", "0") && presence_said() == 0);

    // ---- the sign-out: two presses; the file, the settings and the pictures go, the sign-in is revoked there
    vault(disk, sizeof disk);
    assert(disk[0]);
    fake_ui_press("nx.signout");
    build_page();
    build_page();
    assert(strstr(g_text, "button nx.signout \"Press again to unlink\" danger\n") && view().linked);
    fake_ui_press("nx.signout");
    build_page();
    WAIT(!view().linked);
    WAIT(calls("/api/oauth/revoke") == 1);
    assert(fake("GET", "/fake/state", NULL) == 200 && strstr(g_body, disk));   // the one that was good is the one revoked
    char gone[NX_REFRESH_MAX];
    vault(gone, sizeof gone);
    assert(!gone[0] && !fake_ui_setting_is("nx_pid", "1001") && !fake_ui_setting_is("nx_username", "bia") &&
           !fake_ui_setting_is("nx_friend_code", "SW-1111-2222-3333") && fake_ui_setting_is("play_on", "nextendo"));
    nx_avatars_held(&count, &bytes);
    assert(count == 0 && bytes == 0 && !nx_avatars_path(1001, other, sizeof other) && plat_read_file(path, other, sizeof other) < 0);
    nx_friends_view(&fv);
    assert(!fv.on && !fv.loaded && fv.list.n_friends == 0 && fv.n_blocked == 0);
    assert(build_page() == 6 && strstr(g_text, "button nx.signin") && strstr(g_text, "text info \"Unlinked.\"\n"));
    assert(nextendo_call("GET", "/api/oauth/userinfo", NULL, buf, sizeof buf, NULL, NULL) == NXE_SIGNED_OUT);
    nx_avatars_enable(0);

    // ---- Play or Quit: on_close stops the service's thread (and the core's) before it returns
    assert(fake_ui_close() == 1 && nextendo_service_threads() == 0 && online_core_threads() == 0 && fake_ui_count(MKW_UI_ANY) == 0);
    {
        int destroyed = 0;
        fake_ui_texture_calls(NULL, NULL, &destroyed);
        assert(destroyed >= 1);   // the picture's texture went with the core
    }
    assert(!view().loaded && !nextendo_sign_in());
    printf("end to end: sign-in (no browser, refused, done), rotation (also over a crash and another process), the game's session, "
           "friends, blocked, pictures, 429, the network choice, sign-out\n");
}

// The game's process: the account as the start screen left it, shown and not changed; and many starts and stops.
static void game_host(void) {
    // signed in again first, in a start screen
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    fake_ui_setting("play_on", "nextendo");
    fake_ui_setting("beholder", "http://127.0.0.1:9");
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    WAIT(view().loaded);
    int opens = plat_load(&g_opens);
    fake_ui_press("nx.signin");
    build_page();
    WAIT(view().linking && plat_load(&g_opens) == opens + 1);
    assert(browser_goes("json") == 200);
    WAIT(view().linked && view().standing == NX_STANDING_ALLOWED);
    assert(fake_ui_close() == 1 && nextendo_service_threads() == 0);
    int64_t tokens = calls("/api/oauth/token");

    // the game: the same settings (the fake keeps them over a close), the same file
    fake_ui_reset(MKW_UI_HOST_GAME, NULL);
    fake_ui_setting("nx_pid", "1001");
    fake_ui_setting("nx_username", "bia");
    fake_ui_setting("nx_friend_code", "SW-1111-2222-3333");
    fake_ui_setting("play_on", "nextendo");
    fake_ui_setting("beholder", "http://127.0.0.1:9");
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    WAIT(view().loaded);
    assert(view().in_game && view().linked && view().mode);
    // until the game went online it may change the network (a console has no start screen); then it is fixed
    assert(!online_core_setup_locked() && nextendo_set_play_on(NX_PLAY_NEXTENDO));
    online_core_mark_online();
    assert(!nextendo_sign_in() && !nextendo_sign_out() && !nextendo_set_play_on(NX_PLAY_MKWMP));   // fixed once online
    build_servers();
    assert(strstr(g_text, "disabled on\nrow_choice srv.provider \"Provider\" 1 [MKWMP|Nextendo]\ndisabled off\n"
                          "text dim \"Online play started with this setup: start the game again to change it."));
    build_page();
    assert(strstr(g_text, "button nx.signout \"Unlink\" danger\ndisabled off\n"
                          "text dim \"Online play started with this setup: start the game again to change it.\"\n"));
    NxSession *session = calloc(1, sizeof *session);
    assert(session);
    nextendo_auth_session(session);   // from the file: the sign-in of the start screen's process
    assert(session->state == NX_READY && calls("/api/oauth/token") == tokens + 1);
    free(session);
    WAIT(presence_said() == 2);
    assert(fake_ui_close() == 1 && nextendo_service_threads() == 0);
    WAIT(presence_said() == 0);   // the game ended: offline is said at once

    // not signed in, in the game: offered until the game went online, then shown only
    fake_ui_reset(MKW_UI_HOST_GAME, NULL);
    fake_ui_setting("play_on", "nextendo");
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    WAIT(view().loaded);
    build_page();
    assert(strstr(g_text, "button nx.signin \"Link Nextendo account\" primary\n") && !strstr(g_text, "disabled on\nbutton nx.signin"));
    online_core_mark_online();
    build_page();
    assert(strstr(g_text, "text warn \"Online play started with this setup: start the game again to change it.\"\ndisabled on\n"
                          "button nx.signin \"Link Nextendo account\" primary\n"));
    assert(fake_ui_close() == 1);
    for (int i = 0; i < 50; i++) {   // the start screen's process stays in memory on Windows: no thread may be left
        fake_ui_reset(i & 1 ? MKW_UI_HOST_GAME : MKW_UI_HOST_LAUNCHER, NULL);
        assert(mkwmp_ui_start(fake_ui_api(), "test") && nextendo_service_threads() == 1 && online_core_threads() == 1);
        if (i % 5 == 0) WAIT(view().loaded);
        assert(fake_ui_close() == 1 && nextendo_service_threads() == 0 && online_core_threads() == 0);
    }
    printf("hosts: the game shows the account and does not change it, its session comes from the file; 50 starts and stops leave no thread\n");
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    test_crypto();
    test_json();
    test_auth_pure();
    test_friends_pure();
    if (argc == 3) {
        snprintf(g_origin, sizeof g_origin, "%s", argv[1]);
        snprintf(g_dir, sizeof g_dir, "%s", argv[2]);
        assert(!strncmp(g_origin, "http://127.0.0.1:", 17));   // never a real service
        test_secret();
        sign_in_and_use();
        game_host();
    } else {
        printf("(no fake provider given: the protected file and the end-to-end flow are not tested)\n");
    }
    printf("test_nx_account: OK\n");
    return 0;
}
