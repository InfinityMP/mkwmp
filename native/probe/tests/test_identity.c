// The mod's own code against real servers: an Identity Provider and an MKWMP server that trusts it, and an MKWMP server
// that keeps its own accounts (tests/test_identity.py starts them on 127.0.0.1 and builds this).
//   - a gamertag registered on the trusting server is the Identity Provider's; the game takes its seat with an identity
//     token; the heartbeat; friends see "playing" and where; the seat given back;
//   - a wrong PIN is the player's to fix; an Identity Provider that does not answer is not;
//   - the server with its own accounts: the same code, its own gamertags, a seat by name and PIN;
//   - the account of each comes back with the server;
//   - a released mod (name and PIN to the game server itself) still gets a seat, with the same gamertag.
// Usage: test_identity <trusting server> <its Identity Provider> <server with its own accounts> <empty folder>
#undef NDEBUG
#include "fake_ui.h"

#include "../src/config.h"
#include "../src/online/friendsvc.h"
#include "../src/plat.h"
#include "../src/seat.h"
#include "../src/seatd.h"
#include "../src/ui/page_profile.h"
#include "../src/ui/ui.h"
#include "account.h"
#include "core.h"
#include "seatapi.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_buf[16384];

#define WAIT(cond)                                                                        \
    do {                                                                                  \
        uint64_t until_ = plat_ms() + 20000;                                              \
        while (!(cond)) {                                                                 \
            if (plat_ms() > until_) {                                                     \
                fprintf(stderr, "%s:%d: waited for %s\n", __FILE__, __LINE__, #cond);     \
                assert(!"it did not happen");                                             \
            }                                                                             \
            plat_sleep_ms(10);                                                            \
        }                                                                                 \
    } while (0)

static OnlineSnapshot snap(void) {
    OnlineSnapshot s;
    online_core_snapshot(&s);
    return s;
}
static int done(int queued) {
    assert(queued);
    WAIT(!snap().acct.busy);
    return snap().acct.result;
}
static const FriendsvcView *friends(void) {
    static FriendsvcView v;
    friendsvc_view(&v);
    return &v;
}
static void saved_pin(char out[16]) {
    out[0] = 0;
    fake_ui_api()->setting_get(fake_ui_api()->ctx, "pin", out, 16);
}
static SeatReply seat(void) {
    const char *body = "";
    SeatReply r;
    int status = seatd_request("POST", "/local/v1/seat", NULL, g_buf, sizeof g_buf, &body);
    seat_parse(status, body, &r);
    return r;
}
// What the game's process starts seatd with (backend_plugin.c), from the account the core read.
static SeatdConfig game_config(const char *pin) {
    OnlineSnapshot s = snap();
    SeatdConfig c = {0};
    snprintf(c.server, sizeof c.server, "%s", s.server);
    snprintf(c.accounts, sizeof c.accounts, "%s", s.accounts);
    snprintf(c.name, sizeof c.name, "%s", s.name);
    snprintf(c.pin, sizeof c.pin, "%s", pin);
    return c;
}
static const char *state_of(const char *name) {
    const FriendsvcView *v = friends();
    for (int i = 0; i < v->list.nfriends; i++)
        if (!strcmp(v->list.friends[i].name, name)) return v->list.friends[i].state;
    return "";
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    assert(argc == 5);
    const char *server = argv[1], *idp = argv[2], *own = argv[3];
    plat_set_home(argv[4]);
    char accounts[300], where[300], pin[16], bia_pin[SEATAPI_PIN_LEN + 1];
    assert(seatapi_accounts_base(server, idp, accounts, sizeof accounts) && seatapi_is_identity(accounts));

    // the game server says whose accounts it takes
    SeatApiStatus st;
    assert(seatapi_status(server, &st).status == 200 && !strcmp(st.identity, idp));
    free(st.lobby_ca);

    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    fake_ui_setting("play_on", "mkwmp");
    friendsvc_set_pace(20, 100);
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    WAIT(snap().account_read);
    assert(done(account_set_server(server, idp)) == ACCOUNT_SERVER_SET);
    WAIT(!strcmp(snap().accounts, accounts));
    mkwmp_account_where(&(OnlineSnapshot){0}, where, sizeof where);
    OnlineSnapshot s = snap();
    mkwmp_account_where(&s, where, sizeof where);
    printf("the account is kept at: %s\n", where);
    assert(where[0] && !strchr(where, '#'));

    // ---- registered at the Identity Provider
    assert(done(account_register("Ana_1")) == ACCOUNT_REGISTERED);
    saved_pin(pin);
    assert(seatapi_pin_ok(pin));
    SeatApiProfile p;
    assert(seatapi_profile_get(accounts, "Ana_1", &p).status == 200 && p.registered);
    assert(seatapi_profile_get(own, "Ana_1", &p).status == 200 && !p.registered);
    assert(done(account_set_consent(1, "")) == ACCOUNT_CONSENT_STORED);
    printf("registered and consented at the Identity Provider, nowhere else\n");

    // ---- a friend, who watches
    char token[160];
    SeatApiPresence bp;
    assert(seatapi_register(accounts, "Bia_1", bia_pin).status == 201);
    assert(seatapi_sign_in(accounts, "Bia_1", bia_pin, &bp).status / 100 == 2);
    snprintf(token, sizeof token, "%s", bp.token);
    assert(seatapi_privacy_put(accounts, token, 1, bp.privacy_version).status == 204);
    assert(seatapi_friend_request(accounts, token, "Ana_1").status / 100 == 2);
    friendsvc_wake();
    WAIT(friends()->state == FRIENDSVC_ON && friends()->list.nincoming == 1);
    assert(friendsvc_act(FRIENDS_ACCEPT, "Bia_1"));
    WAIT(friends()->list.nfriends == 1 && !strcmp(state_of("Bia_1"), "online"));
    printf("friends through the Identity Provider\n");

    // ---- the seat, with an identity token
    mkwmp_config_use_direct("Ana_1");
    SeatdConfig c = game_config("000000");
    if (!strcmp(pin, "000000")) snprintf(c.pin, sizeof c.pin, "111111");
    seatd_start(&c);
    SeatReply r = seat();
    assert(r.state == SEAT_REFUSED);
    printf("wrong PIN: refused (%s)\n", r.message);
    seatd_stop();
    c = game_config(pin);
    seatd_start(&c);
    r = seat();
    if (r.state != SEAT_SEATED) fprintf(stderr, "state %d: %s\n", r.state, r.message);
    assert(r.state == SEAT_SEATED && r.ticket[0] && strlen(r.ticket) < 512 && r.lobby[0]);
    char ticket[sizeof r.ticket];
    snprintf(ticket, sizeof ticket, "%s", r.ticket);
    r = seat();
    assert(r.state == SEAT_SEATED && !strcmp(r.ticket, ticket));
    assert(seatapi_status(server, &st).status == 200 && st.seated == 1);
    free(st.lobby_ca);
    printf("seated with an identity token (ticket of %zu bytes); the heartbeat keeps the seat\n", strlen(ticket));
    friendsvc_playing(1);
    static SeatApiFriends f;
    WAIT(seatapi_friends(accounts, token, &f).status == 200 && f.nfriends == 1 && !strcmp(f.friends[0].state, "playing"));
    friendsvc_playing(0);
    WAIT(seatapi_friends(accounts, token, &f).status == 200 && f.nfriends == 1 && !strcmp(f.friends[0].state, "online"));
    printf("a friend sees her play, and stop\n");
    seatd_stop();
    assert(seatapi_status(server, &st).status == 200 && st.seated == 0);
    free(st.lobby_ca);

    // ---- an Identity Provider that does not answer
    snprintf(c.accounts, sizeof c.accounts, "http://127.0.0.1:9#identity");
    seatd_start(&c);
    r = seat();
    assert(r.state != SEAT_SEATED && r.state != SEAT_REFUSED);
    printf("no answer from the Identity Provider: not refused, tried again later (state %d)\n", r.state);
    seatd_stop();

    // ---- a released mod: the name and the PIN to the game server
    SeatApiView v;
    char old_pin[SEATAPI_PIN_LEN + 1];
    assert(seatapi_join(server, "Ana_1", pin, &v).status == 201 && !strcmp(v.state, "seated") && v.ticket[0]);
    assert(seatapi_leave(server, v.session_id, v.session_key).status / 100 == 2);
    assert(seatapi_register(server, "Old_1", old_pin).status == 201);
    assert(seatapi_profile_get(accounts, "Old_1", &p).status == 200 && p.registered);
    assert(seatapi_sign_in(server, "Old_1", old_pin, &bp).status / 100 == 2);
    assert(seatapi_friends(server, bp.token, &f).status == 200);
    printf("a released mod: registers, signs in, lists friends and takes a seat through the game server\n");

    // ---- a server with its own accounts
    assert(done(account_set_server(own, "")) == ACCOUNT_SERVER_SET);
    WAIT(!seatapi_is_identity(snap().accounts) && !snap().has_pin);
    assert(done(account_register("Ana_1")) == ACCOUNT_REGISTERED);
    char own_pin[16];
    saved_pin(own_pin);
    assert(done(account_set_consent(1, "")) == ACCOUNT_CONSENT_STORED);
    WAIT(snap().has_pin && !strcmp(snap().name, "Ana_1"));
    c = game_config(own_pin);
    seatd_start(&c);
    r = seat();
    if (r.state != SEAT_SEATED) fprintf(stderr, "state %d: %s\n", r.state, r.message);
    assert(r.state == SEAT_SEATED);
    seatd_stop();
    printf("a server with its own accounts: its own Ana_1, seated by name and PIN\n");

    // ---- and back: nothing is asked again
    assert(done(account_set_server(server, idp)) == ACCOUNT_SERVER_SET);
    char back[16];
    saved_pin(back);
    assert(!strcmp(back, pin));
    assert(done(account_check()) == ACCOUNT_SIGNED_IN);
    printf("back on the first server: its account is there, signed in\n");

    assert(fake_ui_close() == 1);

    // ---- the settings a released mod (1.9.3) left, with this one installed over it: the server is chosen, its Identity
    // Provider was never told. Found out without the player, and the account goes along.
    char slot[17], key[64];
    assert(account_server_key(server, slot));
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    fake_ui_setting("play_on", "mkwmp");
    fake_ui_setting("server", server);
    fake_ui_setting("pin_name", "Ana_1");
    fake_ui_setting("pin", pin);
    fake_ui_setting("consent18", "1");
    fake_ui_setting("acct.list", slot);
    snprintf(key, sizeof key, "acct.%s.server", slot), fake_ui_setting(key, server);
    snprintf(key, sizeof key, "acct.%s.name", slot), fake_ui_setting(key, "Ana_1");
    snprintf(key, sizeof key, "acct.%s.pin", slot), fake_ui_setting(key, pin);
    snprintf(key, sizeof key, "acct.%s.consent", slot), fake_ui_setting(key, "1");
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    WAIT(!strcmp(snap().accounts, accounts));
    WAIT(snap().has_pin && snap().consent && !strcmp(snap().name, "Ana_1"));
    WAIT(friends()->state == FRIENDSVC_ON && friends()->list.nfriends == 1);
    c = game_config(pin);
    seatd_start(&c);
    r = seat();
    assert(r.state == SEAT_SEATED);
    seatd_stop();
    printf("updated from 1.9.3: the account is the Identity Provider's, nothing asked\n");
    assert(fake_ui_close() == 1);
    printf("test_identity: OK\n");
    return 0;
}
