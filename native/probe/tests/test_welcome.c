// The first-run welcome, the privacy page and the home card (work package M3 of docs/native-ui/PHASE3-MOD-ONLINE.md:
// ui/page_welcome.c, ui/page_privacy.c) against the fake "ui" extension (fake_ui.h), a fake seat server
// (tests/fake_seat.py) and a fake Nextendo provider (tests/fake_nextendo.py), both on 127.0.0.1. Runs on the host,
// Windows or Linux, with no runtime and no game, every file under a temporary folder:
//
//   python native/probe/build_plugin.py --test-ui        (starts both fakes and runs   test_welcome SEAT NEXTENDO FOLDER)
//
//   - first run on MKWMP servers, from "nothing" to "ready": the network, a server by its address, a gamertag whose
//     PIN is shown once, the policy read from the server (as a document), the consent, and the welcome step and the
//     home card following the state (the step DONE and the card hidden at the end);
//   - first run on Nextendo Network: the sign-in (waiting, cancelled, done) to "ready";
//   - the player who leaves: the step is never REQUIRED, nothing is changed, the card stays WARN;
//   - withdrawing the consent (the question, Cancel, the answer) takes the step back; so does a server that has no
//     consent from this player for its policy; a policy the server does not publish, a runtime without documents;
//   - a player who has set everything up before gets the step DONE and no card; the game's process only reads.
#undef NDEBUG
#include "fake_ui.h"

#include "../src/plat_net.h"   // before plat.h

#include "../src/online/account.h"
#include "../src/online/core.h"
#include "../src/online/nextendo_auth.h"
#include "../src/online/nx_avatars.h"
#include "../src/online/nx_json.h"
#include "../src/plat.h"
#include "../src/plat_http.h"
#include "../src/ui/page_privacy.h"
#include "../src/ui/page_welcome.h"
#include "../src/ui/ui.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEAD "http://127.0.0.1:9"   // nothing listens there: no beholder, no server

static char g_text[32768];
static char g_seat[128], g_nextendo[128], g_dir[600];

#define EXPECT_HAS(line)                                                                         \
    do {                                                                                         \
        if (!strstr(g_text, (line))) {                                                           \
            fprintf(stderr, "%s:%d: no line\n%s\nin\n%s\n", __FILE__, __LINE__, (line), g_text); \
            assert(!"the page does not say it");                                                 \
        }                                                                                        \
    } while (0)
#define EXPECT_NOT(line)                                                                         \
    do {                                                                                         \
        if (strstr(g_text, (line))) {                                                            \
            fprintf(stderr, "%s:%d: the line\n%s\nis in\n%s\n", __FILE__, __LINE__, (line), g_text); \
            assert(!"the page says too much");                                                   \
        }                                                                                        \
    } while (0)
#define WAIT(cond)                                                                     \
    do {                                                                               \
        int waited_ = 0;                                                               \
        while (!(cond) && waited_++ < 1500) plat_sleep_ms(10);                         \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "%s:%d: waited 15 s for %s\n%s\n", __FILE__, __LINE__, #cond, g_text); \
            assert(!"it never happened");                                              \
        }                                                                              \
    } while (0)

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

static OnlineSnapshot snap(void) {
    OnlineSnapshot s;
    online_core_snapshot(&s);
    return s;
}

static int setting_is(const char *key, const char *value) { return fake_ui_setting_is(key, value); }
static int setting_none(const char *key) {
    char v[8];
    return !fake_ui_api()->setting_get(fake_ui_api()->ctx, key, v, sizeof v);
}

static int welcome(int opened) { return fake_ui_build(MKW_UI_PAGE, "welcome", opened, g_text, sizeof g_text); }
static int privacy(int opened) { return fake_ui_build(MKW_UI_PAGE, "privacy", opened, g_text, sizeof g_text); }
static int options_privacy(int opened) {
    return fake_ui_build(MKW_UI_NAV_ITEM, "options/privacy", opened, g_text, sizeof g_text);
}
static void press(const char *id) {
    fake_ui_press(id);
    welcome(0);
}
static void type(const char *id, const char *text) {
    fake_ui_value_text(id, text);
    welcome(0);
}
static void server_config(const char *json) {
    char url[160], out[64];
    snprintf(url, sizeof url, "%s/test/v1/config", g_seat);
    assert(plat_http("POST", url, NULL, json, out, sizeof out, 5000).status == 204);
}

static uint32_t step_flags(void) {
    uint32_t flags = 0xFFFF;
    char page[64];
    assert(fake_ui_welcome("online", &flags, page, sizeof page) && !strcmp(page, "welcome"));
    return flags;
}
static int step_done(void) { return (step_flags() & MKW_UI_WELCOME_DONE) != 0; }
// The home card's line in the registrations' dump, "" when there is none.
static const char *card_line(void) {
    static char dump[16384], line[512];
    fake_ui_dump(dump, sizeof dump);
    const char *at = strstr(dump, "home online-setup ");
    if (!at) return "";
    snprintf(line, sizeof line, "%.*s", (int)strcspn(at, "\n"), at);
    return line;
}
static int card_hidden(void) { return strstr(card_line(), "flags=4") != NULL; }

// A fresh start screen: the settings of the player, then the UI (the core reads them on its worker).
static void start(uint32_t host, const char *network) {
    mkwmp_ui_stop();
    fake_ui_reset(host, in_dir("mod"));
    fake_ui_setting("beholder", DEAD);   // never the real announcer
    if (network) fake_ui_setting("play_on", network);
}
static void begin(void) {
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    for (uint64_t until = plat_ms() + 10000; plat_ms() < until && !snap().account_read; plat_sleep_ms(1)) {}
    assert(snap().account_read);
}

// ---- the Nextendo side of the test: the "browser"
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
static char g_body[65536];
static int get(const char *url) {
    PlatHttpRequest q = {.method = "GET", .url = url, .timeout_ms = 5000, .no_redirect = 1};
    return plat_http_ex(&q, g_body, sizeof g_body).status;
}
static int browser_goes(const char *how) {
    char url[1100], back[1100];
    snprintf(url, sizeof url, "%s&fake=%s", g_opened, how);
    assert(get(url) == 200 && nxj_str(nxj_get(nxj_value(g_body), "redirect"), back, sizeof back));
    assert(!strncmp(back, "http://127.0.0.1:", 17));
    return get(back);
}
static NxView view(void) {
    NxView v;
    nextendo_view(&v);
    return v;
}

// ---- the first run on an MKWMP server, to "ready"
static void test_mkwmp_first_run(void) {
    char doc[4096];
    start(MKW_UI_HOST_LAUNCHER, NULL);
    begin();

    // what the start screen finds: a step that holds nothing (not required), a WARN card, the pages
    assert(!(step_flags() & MKW_UI_WELCOME_REQUIRED) && !step_done());
    assert(fake_ui_has(MKW_UI_PAGE, "welcome") && fake_ui_has(MKW_UI_PAGE, "privacy") &&
           fake_ui_has(MKW_UI_NAV_ITEM, "options/privacy"));
    assert(!strcmp(card_line(),
                   "home online-setup card \"Set up online play\" \"Pick a network, register or sign in. Offline play works "
                   "without it.\" icon=globe page=welcome order=-10 tone=warn"));
    assert(fake_ui_count(MKW_UI_HOME_ITEM) >= 1);

    // the network: nothing chosen is MKWMP servers (the default provider); Nextendo is one press away, and back
    welcome(1);
    EXPECT_HAS("section \"Welcome to MKWRecompMP\"\n");
    EXPECT_HAS("section \"1. Where do you play online?\"\n");
    EXPECT_HAS("row_choice wl.network \"Play online on\" 0 [Infinity|Nextendo Network]\n");
    EXPECT_HAS("section \"2. Pick a server\"\n");
    assert(fake_ui_has(MKW_UI_NAV_ITEM, "options/privacy"));
    fake_ui_value_int("wl.network", 1);
    welcome(0);
    EXPECT_HAS("row_choice wl.network \"Play online on\" 1 [Infinity|Nextendo Network]\n");
    WAIT(setting_is("play_on", "nextendo"));
    welcome(0);
    EXPECT_HAS("section \"2. Your Nextendo account\"\n");
    assert(!fake_ui_has(MKW_UI_NAV_ITEM, "options/privacy"));   // Privacy is there only while MKWMP is the provider
    fake_ui_value_int("wl.network", 0);
    welcome(0);
    EXPECT_HAS("row_choice wl.network \"Play online on\" 0 [Infinity|Nextendo Network]\n");   // at once, before the settings say so
    WAIT(setting_is("play_on", "mkwmp"));
    welcome(0);
    assert(fake_ui_has(MKW_UI_NAV_ITEM, "options/privacy"));
    EXPECT_HAS("section \"2. Pick a server\"\n");
    EXPECT_NOT("Nextendo account");
    EXPECT_NOT("section \"3. Your gamertag\"\n");   // after the server

    // the server: the beholder is not there, so by its address
    WAIT((welcome(0), strstr(g_text, "list_begin wl.servers \"No server is listed. Type the address of one below.\"\n")));
    EXPECT_HAS("row_text wl.address \"Server address\" \"\" cap=256 flags=0 hint=\"https://...\"\n" FAKE_PASTE("wl.address.paste"));
    type("wl.address", g_seat);
    WAIT((welcome(0), strstr(g_text, "text ok \"An MKWRecompMP server answered.\"\n")));
    EXPECT_HAS("button wl.use_address \"Use This Server\" primary\n");
    press("wl.use_address");
    WAIT(!setting_none("server"));
    welcome(0);
    char host[64];
    snprintf(host, sizeof host, "%s", g_seat + 7);
    char want[512];
    snprintf(want, sizeof want, "card wl.server \"%s\" \"You play on %s. More servers are in Options > Servers.\" icon=globe ok\n", host, host);
    EXPECT_HAS(want);
    EXPECT_HAS("section \"3. Your gamertag\"\n");
    EXPECT_NOT("section \"4. Before you play online\"\n");   // the consent waits for the gamertag
    assert(!step_done());

    // the gamertag: a name that is no name, then a free one
    EXPECT_HAS("row_text wl.name \"Gamertag\" \"\" cap=17 flags=4 min=3 max=16 hint=\"your gamertag\"\n");
    EXPECT_HAS("button wl.register \"Register\" primary\n");
    type("wl.name", "a b");   // spaces go
    type("wl.name", "x!");
    press("wl.register");
    EXPECT_HAS("text error \"3 to 16 letters, digits, _ and -\"\n");
    assert(setting_none("pin_name") && setting_none("pin"));
    type("wl.name", "Nia_1");
    uint32_t seq = snap().acct.seq;
    press("wl.register");
    WAIT(snap().acct.seq != seq && !snap().acct.busy);
    welcome(0);
    assert(snap().acct.result == ACCOUNT_REGISTERED && snap().acct.pin_new);
    EXPECT_HAS("card wl.account \"Nia_1\"");
    EXPECT_HAS("text warn \"Write this PIN down. It is the only key to this gamertag on another device, and it is shown only now: the server keeps only a hash of it.\"\n");
    char pin[16] = "";
    assert(fake_ui_api()->setting_get(fake_ui_api()->ctx, "pin", pin, sizeof pin) && strlen(pin) == 6);
    snprintf(want, sizeof want, "row_action wl.pin \"PIN\" \"%s\"\n", pin);
    EXPECT_HAS(want);                                           // shown once, now
    EXPECT_HAS("button wl.pin_ok \"I Wrote It Down\" primary\n");
    EXPECT_NOT("section \"4. Before you play online\"\n");      // not before it was written down
    assert(!step_done());
    press("wl.pin_ok");
    welcome(0);
    assert(!snap().acct.pin_new);
    EXPECT_NOT(pin);                                            // gone from the page for good
    EXPECT_NOT("wl.pin_ok");

    // the consent: the text, the policy, the switch
    EXPECT_HAS("section \"4. Before you play online\"\n");
    EXPECT_HAS("text normal \"MKWRecompMP's online play, friends and voice chat are for adults: you must be 18 or older.\"\n");
    EXPECT_HAS("The server keeps your gamertag, a hash of your PIN, your friends and any report you file.");
    EXPECT_HAS("Voice chat works only in private rooms");
    EXPECT_HAS("On this device the mod keeps your last 5 races for 48 hours: the players you raced with. They are never sent to any server.");
    EXPECT_HAS("row_action wl.read \"Read the Privacy Policy\"\n");
    EXPECT_HAS("row_toggle wl.consent \"I'm 18 or older and I accept the privacy policy\" off\n");
    EXPECT_NOT("disabled on\n");
    EXPECT_NOT("card wl.ready");
    assert(!step_done() && !strcmp(card_line() + strlen(card_line()) - 9, "tone=warn"));
    fake_ui_press("wl.read");
    welcome(0);
    assert(fake_ui_opened() && !strcmp(fake_ui_opened(), "privacy"));

    // the privacy page: the server's policy as a document, the consent under it
    privacy(1);
    EXPECT_HAS("section \"Privacy Policy\"\n");
    WAIT((privacy(0), strstr(g_text, "document privacy\n")));
    snprintf(want, sizeof want, "text dim \"The policy of %s (", host);
    EXPECT_HAS(want);
    assert(fake_ui_document("privacy", doc, sizeof doc) > 20 && strstr(doc, "The fake server keeps a name and the hash of a PIN."));
    EXPECT_HAS("section \"Your Consent\"\n");
    EXPECT_HAS("card pv.status \"Not accepted\"");
    EXPECT_HAS("row_toggle pv.consent \"I'm 18 or older and I accept the privacy policy\" off\n");
    options_privacy(1);
    EXPECT_HAS("document privacy\n");   // the sidebar entry is the same page's build

    // accepted on the welcome: stored on the server, and the step and the card follow
    fake_ui_value_int("wl.consent", 1);
    seq = snap().acct.seq;
    welcome(0);
    WAIT(snap().acct.seq != seq && !snap().acct.busy);
    welcome(0);
    assert(snap().acct.result == ACCOUNT_CONSENT_STORED && snap().consent && setting_is("consent18", "1"));
    EXPECT_HAS("row_toggle wl.consent \"I'm 18 or older and I accept the privacy policy\" on\n");
    EXPECT_HAS("text ok \"Your consent is stored on the server.\"\n");
    EXPECT_HAS("section \"All set\"\n");
    EXPECT_HAS("card wl.ready \"You are ready to race online.\"");
    EXPECT_HAS("button wl.done \"Done\" primary\n");
    EXPECT_NOT("wl.later");
    WAIT(step_done());
    assert(!(step_flags() & MKW_UI_WELCOME_REQUIRED));
    WAIT(card_hidden());
    assert(mkwmp_welcome_ready());
    fake_ui_press("wl.done");
    welcome(0);
    assert(fake_ui_opened() && !strcmp(fake_ui_opened(), ""));   // the page closes: back to the home screen

    // withdrawn on the privacy page: a question first; Cancel keeps it, the answer withdraws, the step goes back
    privacy(1);
    EXPECT_HAS("card pv.status \"Accepted\"");
    EXPECT_HAS("row_toggle pv.consent \"I'm 18 or older and I accept the privacy policy\" on\n");
    fake_ui_value_int("pv.consent", 0);
    privacy(0);
    privacy(0);
    EXPECT_HAS("ask pv.withdraw \"Withdraw your consent?\" \"Friends, voice chat and seats on ");
    EXPECT_HAS("[Withdraw] danger\n");
    fake_ui_answer("pv.withdraw", -1);
    privacy(0);
    privacy(0);
    EXPECT_NOT("ask pv.withdraw");
    assert(snap().consent && setting_is("consent18", "1") && step_done());
    fake_ui_value_int("pv.consent", 0);
    privacy(0);
    privacy(0);
    seq = snap().acct.seq;
    fake_ui_answer("pv.withdraw", 0);
    privacy(0);
    WAIT(snap().acct.seq != seq && !snap().acct.busy);
    privacy(0);
    assert(snap().acct.result == ACCOUNT_CONSENT_WITHDRAWN && !snap().consent && setting_is("consent18", "0"));
    EXPECT_HAS("card pv.status \"Not accepted\"");
    EXPECT_HAS("text ok \"Your consent is withdrawn.\"\n");
    WAIT(!step_done());
    WAIT(!card_hidden());
    assert(!mkwmp_welcome_ready());
    assert(setting_is("pin_name", "Nia_1"));   // the profile stays
    welcome(1);
    EXPECT_HAS("row_toggle wl.consent \"I'm 18 or older and I accept the privacy policy\" off\n");   // back at the last step
    EXPECT_HAS("button wl.later \"Not Now\" normal\n");

    // the server's own answer wins: it has no consent from this player for the policy it has now
    fake_ui_value_int("wl.consent", 1);
    seq = snap().acct.seq;
    welcome(0);
    WAIT(snap().acct.seq != seq && !snap().acct.busy);
    WAIT(step_done());
    server_config("{\"text\":\"# Privacy\\n\\nA new policy.\\n\"}");
    seq = snap().acct.seq;
    assert(account_check());
    WAIT(snap().acct.seq != seq && !snap().acct.busy);
    assert(!snap().consent && !mkwmp_welcome_ready());
    WAIT(!step_done());
    WAIT(!card_hidden());
    server_config("{\"text\":\"# Privacy\\n\\nThe fake server keeps a name and the hash of a PIN.\\n\"}");
    printf("welcome: first run on an MKWRecompMP server to ready; privacy page; withdraw; the server's answer wins\n");
}

// ---- the first run on Nextendo Network
static void test_nextendo_first_run(void) {
    nextendo_auth_set_origin(g_nextendo);
    nextendo_auth_set_data_dir(in_dir("nx-data"));
    nextendo_auth_set_browser(no_browser);
    nx_avatars_enable(0);
    start(MKW_UI_HOST_LAUNCHER, "nextendo");
    begin();
    WAIT(view().loaded);
    assert(!step_done() && !(step_flags() & MKW_UI_WELCOME_REQUIRED));
    welcome(1);
    EXPECT_HAS("row_choice wl.network \"Play online on\" 1 [Infinity|Nextendo Network]\n");
    EXPECT_HAS("section \"2. Your Nextendo account\"\n");
    EXPECT_HAS("text normal \"Link your Nextendo account to race online on Nextendo Network.\"\n");
    EXPECT_HAS("MKWRecompMP's privacy policy does not apply there");
    EXPECT_HAS("button wl.nx_signin \"Link Nextendo account\" primary\n");
    EXPECT_HAS("row_action wl.nx_create \"Create a Nextendo Account\"\n");
    EXPECT_NOT("section \"2. Pick a server\"");
    EXPECT_NOT("wl.consent");   // MKWMP's consent is not asked for Nextendo
    EXPECT_HAS("button wl.later \"Not Now\" normal\n");

    // a sign-in where no browser opens: the address is on the page; cancelled
    press("wl.nx_signin");
    WAIT(view().linking && view().link_url[0]);
    welcome(0);
    EXPECT_HAS("busy \"Waiting for the browser\"\n");
    EXPECT_HAS("text normal \"No browser could be opened from here. Open this address in a browser on this device:\"\n");
    EXPECT_HAS("button wl.nx_cancel \"Cancel\" normal\n");
    EXPECT_NOT("wl.nx_signin");
    press("wl.nx_cancel");
    WAIT(!view().linking);
    welcome(0);
    EXPECT_HAS("button wl.nx_signin");
    assert(!step_done());

    // the real one
    nextendo_auth_set_browser(browser);
    int32_t opens = (int32_t)plat_load(&g_opens);
    press("wl.nx_signin");
    WAIT(view().linking && plat_load(&g_opens) == opens + 1 && view().browser_opened);
    welcome(0);
    EXPECT_HAS("text normal \"Finish linking on the page that opened in your browser.");
    assert(browser_goes("json") == 200);
    WAIT(view().linked && !view().linking);
    WAIT(step_done());
    WAIT(card_hidden());
    welcome(0);
    EXPECT_HAS("card wl.nx_account \"bia\" \"Friend code SW-1111-2222-3333\" icon=user");
    EXPECT_HAS("card wl.ready \"You are ready to race online.\"");
    EXPECT_HAS("button wl.done \"Done\" primary\n");
    EXPECT_NOT("wl.later");
    assert(mkwmp_welcome_ready() && setting_is("play_on", "nextendo") && setting_none("pin"));
    // back to MKWMP servers: nothing of it is set up, so the step goes back
    fake_ui_value_int("wl.network", 0);
    welcome(0);
    WAIT(setting_is("play_on", "mkwmp"));
    WAIT(!step_done());
    WAIT(!card_hidden());
    welcome(0);
    EXPECT_HAS("section \"2. Pick a server\"\n");
    printf("welcome: first run on Nextendo Network (no browser, cancelled, signed in), back to MKWRecompMP servers\n");
    nextendo_auth_set_browser(no_browser);
    mkwmp_ui_stop();
}

// ---- the player who does not set anything up
static void test_skip(void) {
    start(MKW_UI_HOST_LAUNCHER, NULL);
    begin();
    welcome(1);
    EXPECT_HAS("button wl.later \"Not Now\" normal\n");
    EXPECT_HAS("text dim \"Online play stays off until this is done. Offline play is never affected.\"\n");
    fake_ui_press("wl.later");
    welcome(0);
    assert(fake_ui_opened() && !strcmp(fake_ui_opened(), ""));
    assert(!step_done() && !(step_flags() & MKW_UI_WELCOME_REQUIRED) && !card_hidden());
    assert(strstr(card_line(), "tone=warn") && strstr(card_line(), "page=welcome"));
    // nothing was set, asked or saved
    assert(setting_none("server") && setting_none("pin") && setting_none("pin_name") && setting_none("consent18"));
    assert(snap().acct.seq == 0 && !snap().acct.busy);
    // the card opens the page again
    char page[64];
    assert(fake_ui_activate(MKW_UI_HOME_ITEM, "online-setup", page, sizeof page) && !strcmp(page, "welcome"));
    // Back out of a half-made choice: MKWMP servers picked, nothing else: still nothing required, nothing saved but the network
    fake_ui_value_int("wl.network", 0);
    welcome(0);
    WAIT(setting_is("play_on", "mkwmp"));
    assert(setting_none("server") && setting_none("pin") && !step_done());
    mkwmp_ui_stop();
    printf("welcome: leaving at any point keeps the step open, never required, the card WARN\n");
}

// ---- already set up; the game's process; a runtime without documents; a server without a policy
static void test_set_up_before(void) {
    {   // as the server has it
        char url[160], out[64];
        snprintf(url, sizeof url, "%s/test/v1/config", g_seat);
        assert(plat_http("POST", url, NULL, "{\"accept\":[\"Rafa\"]}", out, sizeof out, 5000).status == 204);
    }
    start(MKW_UI_HOST_LAUNCHER, "mkwmp");
    fake_ui_setting("server", g_seat);
    fake_ui_setting("pin_name", "Rafa");
    fake_ui_setting("pin", "222222");
    fake_ui_setting("consent18", "1");
    begin();
    assert(step_done() && card_hidden() && mkwmp_welcome_ready());
    mkwmp_ui_stop();

    // the game's process keeps the step and the card (the runtime shows neither there); once the game went online
    // the page says the setup is fixed (before, it sets up as the start screen's does)
    start(MKW_UI_HOST_GAME, "mkwmp");
    fake_ui_setting("server", g_seat);
    fake_ui_setting("pin_name", "Rafa");
    fake_ui_setting("pin", "222222");
    fake_ui_setting("consent18", "1");
    begin();
    assert(fake_ui_has(MKW_UI_PAGE, "welcome") && fake_ui_has(MKW_UI_PAGE, "privacy"));
    welcome(1);
    EXPECT_HAS("wl.network");
    online_core_mark_online();
    welcome(0);
    EXPECT_HAS("text dim \"Online play started with this setup: start the game again to change it.\"\n");
    EXPECT_NOT("wl.network");
    privacy(1);   // the privacy page is read there too; the consent cannot change while the game runs
    EXPECT_HAS("section \"Privacy Policy\"\n");
    WAIT((privacy(0), strstr(g_text, "document privacy\n")));
    EXPECT_HAS("row_toggle pv.consent \"I'm 18 or older and I accept the privacy policy\" on\n");
    {
        const char *at = strstr(g_text, "disabled on\nrow_toggle pv.consent");
        assert(at);
    }
    mkwmp_ui_stop();

    // a runtime without document_set: where to read the policy
    fake_ui_no_documents(1);
    start(MKW_UI_HOST_LAUNCHER, "mkwmp");
    fake_ui_setting("server", g_seat);
    begin();
    options_privacy(1);
    WAIT((options_privacy(0), strstr(g_text, "text dim \"This version of the game cannot show the policy here. Read it in your browser:\"\n")));
    char want[256];
    snprintf(want, sizeof want, "text normal \"%s/privacy\"\n", g_seat);
    EXPECT_HAS(want);
    EXPECT_NOT("document privacy");
    assert(fake_ui_document("privacy", NULL, 0) < 0);
    mkwmp_ui_stop();
    fake_ui_no_documents(0);

    // a server that publishes no policy of its own (and keeps no consent)
    server_config("{\"legacy\":true}");
    start(MKW_UI_HOST_LAUNCHER, "mkwmp");
    fake_ui_setting("server", g_seat);
    begin();
    options_privacy(1);
    char host[64];
    snprintf(host, sizeof host, "%s", g_seat + 7);
    snprintf(want, sizeof want, "text dim \"%s publishes no privacy policy of its own.\"\n", host);
    WAIT((options_privacy(0), strstr(g_text, want)));
    EXPECT_NOT("document privacy");
    EXPECT_HAS("card pv.status \"Not accepted\"");
    EXPECT_HAS("text warn \"Register a gamertag first: the server keeps your consent with your profile.\"\n");
    EXPECT_HAS("disabled on\nrow_toggle pv.consent");   // no profile: nothing to keep a consent with
    mkwmp_ui_stop();

    // a server that does not answer: said, with Try Again
    server_config("{\"legacy\":false}");
    start(MKW_UI_HOST_LAUNCHER, "mkwmp");
    fake_ui_setting("server", DEAD);
    begin();
    options_privacy(1);
    WAIT((options_privacy(0), strstr(g_text, "text error \"The policy of 127.0.0.1:9 could not be read now.\"\n")));
    EXPECT_HAS("row_action pv.retry \"Try Again\"\n");
    // no server at all
    mkwmp_ui_stop();
    start(MKW_UI_HOST_LAUNCHER, "mkwmp");
    begin();
    options_privacy(1);
    EXPECT_HAS("text warn \"Choose a server first (Options > Servers): the policy is the server's.\"\n");
    mkwmp_ui_stop();
    printf("welcome: set up before, the game's process, no documents, no policy, no answer, no server\n");
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 4 || strncmp(argv[1], "http://127.0.0.1:", 17) || strncmp(argv[2], "http://127.0.0.1:", 17)) {
        fprintf(stderr, "usage: test_welcome http://127.0.0.1:SEAT http://127.0.0.1:NEXTENDO FOLDER   "
                        "(tests/fake_seat.py and tests/fake_nextendo.py; build_plugin.py --test-ui starts them)\n");
        return 2;
    }
    snprintf(g_seat, sizeof g_seat, "%s", argv[1]);
    snprintf(g_nextendo, sizeof g_nextendo, "%s", argv[2]);
    snprintf(g_dir, sizeof g_dir, "%s", argv[3]);
    char home[800];
    snprintf(home, sizeof home, "%s", in_dir("home"));
    assert(plat_mkdirs(home) && plat_mkdirs(in_dir("mod")));
    plat_set_home(home);
    test_mkwmp_first_run();
    test_nextendo_first_run();
    test_skip();
    test_set_up_before();
    printf("test_welcome: OK\n");
    return 0;
}
