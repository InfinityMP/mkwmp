// The first-run welcome and the home card: see page_welcome.h. The launcher's setup flow (welcome, consent, name) as one
// scrolling page of descriptors: each step is shown once the one before it is done, and the page ends in "ready".
//
// A build only copies the core's snapshot and the servers' and Nextendo's views, formats text and keeps the form (the UI
// thread's own); what the player asks for is queued in online/account.c, online/servers.c and online/nextendo_auth.c,
// whose threads do the rest and change their views, which builds the page again.
//
// Every string of the page is in kEn below, by id; T() gives the text in the menu language (strings.h).
#include "page_welcome.h"

#include "../online/account.h"
#include "../online/core.h"
#include "../online/nextendo_auth.h"
#include "../online/servers.h"
#include "../plat.h"
#include "page_privacy.h"
#include "page_profile.h"

#include <stdio.h>
#include <string.h>

enum {
    S_NONE,
    S_TITLE, S_INTRO, S_READING, S_BUSY,
    S_NET_SECTION, S_NET_ROW, S_NET_DESC, S_NET_NEXTENDO, S_NET_MKWMP, S_IN_GAME,
    S_SRV_SECTION, S_SRV_CARD, S_SRV_CARD_TEXT, S_SRV_CHANGE, S_SRV_PICK, S_SRV_NONE, S_SRV_LOADING, S_SRV_USE, S_SRV_KEEP,
    S_SRV_ADDRESS, S_SRV_ADDRESS_HINT, S_SRV_ADDRESS_USE, S_SRV_ADDRESS_OK, S_SRV_ADDRESS_CHECKING, S_SRV_ADDRESS_BAD,
    S_SRV_MORE, S_SRV_FAILED,
    S_NAME_SECTION, S_NAME, S_NAME_HINT, S_NAME_RULE, S_PIN_RULE, S_WAIT, S_PIN, S_PIN_HINT, S_REGISTER, S_USE_PIN, S_HAVE_PIN, S_NO_PIN,
    S_HAVE_PIN_DESC, S_TAKEN_HINT, S_REGISTER_TEXT, S_PIN_NEW, S_PIN_SHOWN, S_PIN_OK, S_ACCOUNT_CARD, S_PIN_FIRST,
    S_CONSENT_SECTION,
    S_NX_SECTION, S_NX_TEXT, S_NX_PRIVACY, S_NX_SIGN_IN, S_NX_CREATE, S_NX_WAITING, S_NX_OPENED, S_NX_NO_BROWSER,
    S_NX_CANCEL, S_NX_CARD, S_NX_CODE, S_NX_CHECKING, S_NX_ALLOWED, S_NX_NO_BROWSER_PAGE,
    S_READY_SECTION, S_READY_CARD, S_READY_TEXT, S_DONE, S_LATER, S_LATER_TEXT,
    S_CARD_TITLE, S_CARD_TEXT,
    S_COUNT
};

static const char *const kEn[S_COUNT] = {
    [S_NONE] = "",
    [S_TITLE] = K("welcome.title", "Welcome to MKWRecompMP"),
    [S_INTRO] = K("welcome.intro", "MKWRecompMP takes you online: friends, voice chat and races with other players. Playing offline works without "
                "any of this, and you can come back to it from the home screen."),
    [S_READING] = K("welcome.reading", "Reading your settings..."),
    [S_BUSY] = K("welcome.busy", "Asking the server..."),
    [S_NET_SECTION] = K("welcome.net_section", "1. Where do you play online?"),
    [S_NET_ROW] = K("welcome.net_row", "Play online on"),
    [S_NET_DESC] = K("welcome.net_desc", "Nextendo Network uses your Nextendo account. Infinity servers are community servers with a gamertag and a PIN."),
    [S_NET_NEXTENDO] = "Nextendo Network",
    [S_NET_MKWMP] = "Infinity",
    [S_IN_GAME] = K("welcome.in_game", "Online play is set up from the start screen: the game cannot change it while it runs."),
    [S_SRV_SECTION] = K("welcome.srv_section", "2. Pick a server"),
    [S_SRV_CARD] = K("welcome.srv_card", "Server"),
    [S_SRV_CARD_TEXT] = K("welcome.srv_card_text", "You play on {server}. More servers are in Options > Servers."),
    [S_SRV_CHANGE] = K("welcome.srv_change", "Choose Another Server"),
    [S_SRV_PICK] = K("welcome.srv_pick", "Choose the server you want to play on."),
    [S_SRV_NONE] = K("welcome.srv_none", "No server is listed. Type the address of one below."),
    [S_SRV_LOADING] = K("welcome.srv_loading", "Looking for servers..."),
    [S_SRV_USE] = K("welcome.srv_use", "Use"),
    [S_SRV_KEEP] = K("welcome.srv_keep", "Keep This Server"),
    [S_SRV_ADDRESS] = K("welcome.srv_address", "Server address"),
    [S_SRV_ADDRESS_HINT] = "https://...",
    [S_SRV_ADDRESS_USE] = K("welcome.srv_address_use", "Use This Server"),
    [S_SRV_ADDRESS_OK] = K("welcome.srv_address_ok", "An MKWRecompMP server answered."),
    [S_SRV_ADDRESS_CHECKING] = K("welcome.srv_address_checking", "Asking..."),
    [S_SRV_ADDRESS_BAD] = K("welcome.srv_address_bad", "No MKWRecompMP server answered at this address."),
    [S_SRV_MORE] = K("welcome.srv_more", "More servers, their latency and the ones you hid: Options > Servers."),
    [S_SRV_FAILED] = K("welcome.srv_failed", "The list of servers could not be read."),
    [S_NAME_SECTION] = K("welcome.name_section", "3. Your gamertag"),
    [S_NAME] = K("welcome.name", "Gamertag"),
    [S_NAME_HINT] = K("welcome.name_hint", "your gamertag"),
    [S_NAME_RULE] = K("welcome.name_rule", "3 to 16 letters, digits, _ and -"),
    [S_PIN_RULE] = K("welcome.pin_rule", "A PIN has 6 digits."),
    [S_WAIT] = K("welcome.wait", "Wait for the server's answer."),
    [S_PIN] = K("welcome.pin", "PIN"),
    [S_PIN_HINT] = K("welcome.pin_hint", "PIN (6 digits)"),
    [S_REGISTER] = K("welcome.register", "Register"),
    [S_USE_PIN] = K("welcome.use_pin", "Use"),
    [S_HAVE_PIN] = K("welcome.have_pin", "I already have a PIN for this gamertag"),
    [S_NO_PIN] = K("welcome.no_pin", "I have no PIN yet"),
    [S_HAVE_PIN_DESC] = K("welcome.have_pin_desc", "A gamertag you registered before, here or on another device, comes back with its PIN."),
    [S_TAKEN_HINT] = K("welcome.taken_hint", "Not yours? Type another name above."),
    [S_REGISTER_TEXT] = K("welcome.register_text", "Register a gamertag to play. You will get a 6-digit PIN. It will be registered on {server}."),
    [S_PIN_NEW] = K("welcome.pin_new", "Write this PIN down. It is the only key to this gamertag on another device, and it is shown only now: "
                  "the server keeps only a hash of it."),
    [S_PIN_SHOWN] = K("welcome.pin_shown", "PIN"),
    [S_PIN_OK] = K("welcome.pin_ok", "I Wrote It Down"),
    [S_ACCOUNT_CARD] = K("welcome.account_card", "Registered on {server}"),
    [S_PIN_FIRST] = K("welcome.pin_first", "Write the PIN down first."),
    [S_CONSENT_SECTION] = K("welcome.consent_section", "4. Before you play online"),
    [S_NX_SECTION] = K("welcome.nx_section", "2. Your Nextendo account"),
    [S_NX_TEXT] = K("welcome.nx_text", "Link your Nextendo account to race online on Nextendo Network."),
    [S_NX_PRIVACY] = K("welcome.nx_privacy", "Linking opens nextendo.network in your browser and stays on this device. Nothing of it is sent to "
                     "MKWRecompMP servers, and MKWRecompMP's privacy policy does not apply there: Nextendo's own terms do."),
    [S_NX_SIGN_IN] = K("welcome.nx_sign_in", "Link Nextendo account"),
    [S_NX_CREATE] = K("welcome.nx_create", "Create a Nextendo Account"),
    [S_NX_WAITING] = K("welcome.nx_waiting", "Waiting for the browser"),
    [S_NX_OPENED] = K("welcome.nx_opened", "Finish linking on the page that opened in your browser. If no page opened, open this address in a browser on "
                    "this device:"),
    [S_NX_NO_BROWSER] = K("welcome.nx_no_browser", "No browser could be opened from here. Open this address in a browser on this device:"),
    [S_NX_CANCEL] = K("welcome.nx_cancel", "Cancel"),
    [S_NX_CARD] = K("welcome.nx_card", "Friend code {code}"),
    [S_NX_CODE] = K("welcome.nx_code", "Linked Nextendo account"),
    [S_NX_CHECKING] = K("welcome.nx_checking", "Asking Nextendo Network..."),
    [S_NX_ALLOWED] = K("welcome.nx_allowed", "This account can go online."),
    [S_NX_NO_BROWSER_PAGE] = K("welcome.nx_no_browser_page", "No browser could be opened from here. The page is nextendo.network/register.html"),
    [S_READY_SECTION] = K("welcome.ready_section", "All set"),
    [S_READY_CARD] = K("welcome.ready_card", "You are ready to race online."),
    [S_READY_TEXT] = K("welcome.ready_text", "Your online setup is done. Play, and open Online Play from the home screen."),
    [S_DONE] = K("welcome.done", "Done"),
    [S_LATER] = K("welcome.later", "Not Now"),
    [S_LATER_TEXT] = K("welcome.later_text", "Online play stays off until this is done. Offline play is never affected."),
    [S_CARD_TITLE] = K("welcome.card_title", "Set up online play"),
    [S_CARD_TEXT] = K("welcome.card_text", "Pick a network, register or sign in. Offline play works without it."),
};

static const char *T(int id) { return id > 0 && id < S_COUNT && kEn[id] ? mkwmp_str(kEn[id]) : ""; }

static void fill(char *out, size_t cap, const char *tmpl, const char *server, const char *code) {
    size_t k = 0;
    if (!cap) return;
    while (*tmpl && k + 1 < cap) {
        const char *with = NULL;
        size_t skip = 0;
        if (!strncmp(tmpl, "{server}", 8)) with = server ? server : "", skip = 8;
        else if (!strncmp(tmpl, "{code}", 6)) with = code ? code : "", skip = 6;
        if (!with) {
            out[k++] = *tmpl++;
            continue;
        }
        for (; *with && k + 1 < cap; with++) out[k++] = (unsigned char)*with >= 0x20 ? *with : ' ';
        tmpl += skip;
    }
    out[k] = 0;
}

// ---- is online play set up
static int setting(const char *key, char *out, size_t cap) {
    if (!online_core_setting_get(key, out, cap)) out[0] = 0;
    return out[0] != 0;
}

static int network_from_settings(void) {
    char play_on[16], server[256], pin[16];
    setting("play_on", play_on, sizeof play_on);
    setting("server", server, sizeof server);
    setting("pin", pin, sizeof pin);
    return nextendo_play_on(play_on, server, pin);
}

int mkwmp_welcome_ready(void) {
    char play_on[16], server[256], pin[16], name[64], pid[24], consent[8];
    setting("play_on", play_on, sizeof play_on);
    setting("server", server, sizeof server);
    setting("pin", pin, sizeof pin);
    setting("pin_name", name, sizeof name);
    setting("nx_pid", pid, sizeof pid);
    setting("consent18", consent, sizeof consent);
    if (nextendo_play_on(play_on, server, pin) == NX_PLAY_NEXTENDO) return nextendo_mode_of(play_on, pid, server, pin);
    if (!server[0] || !seatapi_name_ok(name) || !seatapi_pin_ok(pin) || strcmp(consent, "1")) return 0;
    OnlineSnapshot s;
    online_core_snapshot(&s);
    // the server's answer at the last sign-in wins over the local flag
    return !(s.acct.privacy_known && s.acct.privacy_enforced && !s.acct.privacy_accepted);
}

static PlatLock g_lock = PLAT_LOCK_INIT;
static int g_last = -1;   // what the step and the card were last set to; -1: not yet
static int g_home_order;

void mkwmp_welcome_refresh(void) {
    const MkwUiApi *ui = ui_api();
    if (!ui) return;
    int ready = mkwmp_welcome_ready();
    plat_lock(&g_lock);
    if (g_last != ready) {
        g_last = ready;
        if (MKW_UI_HAS(ui, MkwUiApi, welcome) && ui->welcome) {
            MkwUiWelcome w = {.size = sizeof w, .flags = ready ? MKW_UI_WELCOME_DONE : 0, .id = "online", .page = "welcome",
                              .order = 10};
            ui->welcome(ui->ctx, &w);
        }
        ui_home((MkwUiHomeItem){.kind = MKW_UI_HOME_CARD, .id = "online-setup", UI_TITLE(kEn[S_CARD_TITLE]),
                                UI_SUBTITLE(kEn[S_CARD_TEXT]), .icon = ui_icon("globe"), .order = g_home_order,
                                .flags = ready ? MKW_UI_HIDDEN : 0, .tone = MKW_UI_TONE_WARN, .page = "welcome"});
        ui_invalidate();
    }
    plat_unlock(&g_lock);
}

// ---- the form (the UI thread's)
static struct {
    char player[128];
    char name[SEATAPI_NAME_MAX + 1];
    char pin[SEATAPI_PIN_LEN + 1];
    char address[256];
    int have_pin;
    int pick;            // the server list is open although a server is chosen
    int refreshed;       // the list was asked for since it came on screen
    int local;           // a message of the form's own (S_*), 0: none
    int net_pending;     // the network the player picked until the settings say so (-1: none)
    uint32_t quiet;      // acct.seq whose message is no longer shown (+1)
    int began;
    char said[200];      // what a Nextendo row answered
} W = {.net_pending = -1};

static void form_clear(void) {
    memset(W.name, 0, sizeof W.name);
    memset(W.pin, 0, sizeof W.pin);
    memset(W.address, 0, sizeof W.address);
    W.have_pin = W.pick = W.local = W.refreshed = 0;
    W.said[0] = 0;
}

static int same_name(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a, y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (x != y) return 0;
    }
    return *a == *b;
}

static int has_row_text2(const MkwUiBuilder *b) { return MKW_UI_HAS(b, MkwUiBuilder, row_text2) && b->row_text2; }

// ---- the steps
static void step_server(const MkwUiBuilder *b, const OnlineSnapshot *s, int *ok) {
    static ServersView V;   // the UI thread only (100 rows)
    char line[400], host[200];
    account_server_host(s->server, host, sizeof host);
    b->section(b, T(S_SRV_SECTION));
    if (s->server[0] && !W.pick) {
        MkwUiIcon icon = ui_icon("globe");
        fill(line, sizeof line, T(S_SRV_CARD_TEXT), host, "");
        b->card(b, "wl.server", host, line, &icon, MKW_UI_TONE_OK);
        if (b->row_action(b, "wl.server_change", T(S_SRV_CHANGE), NULL, NULL)) W.pick = 1, W.refreshed = 0;
        *ok = 1;
        return;
    }
    if (!W.refreshed) W.refreshed = 1, servers_refresh();   // once each time the list comes on screen
    else servers_poll();
    servers_view(&V, 5);
    b->text(b, MKW_UI_TONE_NORMAL, T(S_SRV_PICK));
    if (V.state == SERVERS_FAILED && !V.nrows) b->text(b, MKW_UI_TONE_WARN, T(S_SRV_FAILED));
    if (V.busy) b->busy(b, T(S_SRV_LOADING));
    b->list_begin(b, "wl.servers", V.state == SERVERS_LOADING ? T(S_SRV_LOADING) : T(S_SRV_NONE));
    static const char *const actions[] = {"Use"};
    for (int i = 0; i < V.nrows; i++) {
        const ServerRow *r = &V.rows[i];
        char detail[120];
        if (V.closest && r->latency_ms >= 0) snprintf(detail, sizeof detail, "%d ms, %d/%d", r->latency_ms, r->seated, r->capacity);
        else snprintf(detail, sizeof detail, "%d/%d", r->seated, r->capacity);
        int pressed = b->list_item(b, r->id, r->name, detail, NULL, 0, actions, 1);
        if (pressed == 1 || pressed == 2) {
            if (servers_use(r->id) == SERVERS_OK) W.pick = 0;
        }
    }
    b->list_end(b);
    b->text(b, MKW_UI_TONE_DIM, T(S_SRV_MORE));
    // an address of a server that is not listed
    if (b->row_text(b, "wl.address", T(S_SRV_ADDRESS), T(S_SRV_ADDRESS_HINT), W.address, (int)sizeof W.address, 0) |
        ui_paste(b, "wl.address.paste", W.address, (int)sizeof W.address)) {
        servers_check(W.address);
        servers_view(&V, 5);
    }
    if (V.typed_state != SERVERS_TYPED_NONE) {
        uint32_t tone = V.typed_state == SERVERS_TYPED_OK ? MKW_UI_TONE_OK
                        : V.typed_state == SERVERS_TYPED_CHECKING ? MKW_UI_TONE_DIM : MKW_UI_TONE_WARN;
        b->text(b, tone, T(V.typed_state == SERVERS_TYPED_OK ? S_SRV_ADDRESS_OK
                           : V.typed_state == SERVERS_TYPED_CHECKING ? S_SRV_ADDRESS_CHECKING : S_SRV_ADDRESS_BAD));
        if (V.typed_state == SERVERS_TYPED_OK && b->button(b, "wl.use_address", T(S_SRV_ADDRESS_USE), MKW_UI_BUTTON_PRIMARY) &&
            servers_use_address(V.typed) == SERVERS_OK) {
            W.address[0] = 0, W.pick = 0;
            servers_check("");
        }
    }
    if (s->server[0] && b->button(b, "wl.server_keep", T(S_SRV_KEEP), MKW_UI_BUTTON_NORMAL)) W.pick = 0;
    *ok = 0;
}

static void step_name(const MkwUiBuilder *b, const OnlineSnapshot *s, int *ok) {
    const OnlineAccount *a = &s->acct;
    char text[400], host[200];
    mkwmp_account_where(s, host, sizeof host);
    int has_account = seatapi_name_ok(s->name) && s->has_pin;
    int busy = a->busy != 0;
    int in_game = mkwmp_setup_locked(b);   // the game went online with it: fixed this run
    b->section(b, T(S_NAME_SECTION));
    if (!s->account_read) {
        b->busy(b, T(S_READING));
        *ok = 0;
        return;
    }
    int said = a->seq && W.quiet != a->seq + 1 && a->op != ACCOUNT_OP_CONSENT;
    if (has_account) {
        MkwUiIcon icon = ui_icon("user");
        fill(text, sizeof text, T(S_ACCOUNT_CARD), host, "");
        b->card(b, "wl.account", s->name, text, &icon, MKW_UI_TONE_OK);
        if (a->pin_new) {
            char pin[SEATAPI_PIN_LEN + 1];
            b->text(b, MKW_UI_TONE_WARN, T(S_PIN_NEW));
            if (account_pin(pin)) b->row_action(b, "wl.pin", T(S_PIN_SHOWN), pin, NULL);
            memset(pin, 0, sizeof pin);
            if (b->button(b, "wl.pin_ok", T(S_PIN_OK), MKW_UI_BUTTON_PRIMARY)) account_pin_seen();
            *ok = 0;
        } else *ok = 1;
        return;
    }
    *ok = 0;
    int taken = said && (a->result == ACCOUNT_E_NAME_TAKEN || a->result == ACCOUNT_E_NAME_RESERVED) && W.name[0] &&
                same_name(a->about, W.name);
    if (W.local) b->text(b, MKW_UI_TONE_ERROR, T(W.local));
    else if (said && a->result != ACCOUNT_NONE) {
        page_profile_result_line(a->result, a->op, a->about, host, a->retry_after, a->detail, text, sizeof text);
        if (text[0])
            b->text(b, account_failed(a->result) ? (taken ? MKW_UI_TONE_WARN : MKW_UI_TONE_ERROR) : MKW_UI_TONE_OK, text);
    } else {
        fill(text, sizeof text, T(S_REGISTER_TEXT), host, "");
        b->text(b, MKW_UI_TONE_NORMAL, text);
    }
    if (busy) b->busy(b, T(S_BUSY));
    b->disabled(b, busy || in_game);
    char typed[SEATAPI_NAME_MAX + 1];
    snprintf(typed, sizeof typed, "%s", W.name);
    int changed;
    if (has_row_text2(b)) {
        MkwUiTextRule rule = {.size = sizeof rule, .flags = MKW_INPUT_NAME, .min_chars = 3, .max_chars = SEATAPI_NAME_MAX,
                              .rule = T(S_NAME_RULE)};
        changed = b->row_text2(b, "wl.name", T(S_NAME), T(S_NAME_HINT), typed, (int)sizeof typed, &rule);
    } else changed = b->row_text(b, "wl.name", T(S_NAME), T(S_NAME_HINT), typed, (int)sizeof typed, 0);
    if (changed) {
        size_t k = 0;   // no spaces; the cap keeps it at 16
        for (size_t i = 0; typed[i] && k < SEATAPI_NAME_MAX; i++)
            if (typed[i] != ' ' && typed[i] != '\t') W.name[k++] = typed[i];
        W.name[k] = 0;
        memset(W.pin, 0, sizeof W.pin);   // a PIN belongs to one name
        W.quiet = a->seq + 1;
        W.local = W.name[0] && !seatapi_name_ok(W.name) ? S_NAME_RULE : 0;
        taken = 0;
    }
    if (taken || W.have_pin) {
        char digits[SEATAPI_PIN_LEN + 1];
        snprintf(digits, sizeof digits, "%s", W.pin);
        int typed_pin = b->row_text(b, "wl.pin_entry", T(S_PIN), T(S_PIN_HINT), digits, (int)sizeof digits,
                                    MKW_INPUT_PASSWORD | MKW_INPUT_DIGITS);
        char pasted[64] = "";
        if (ui_paste(b, "wl.pin_paste", pasted, (int)sizeof pasted)) {   // the digits of what was copied
            size_t k = 0;
            for (size_t i = 0; pasted[i] && k < SEATAPI_PIN_LEN; i++)
                if (pasted[i] >= '0' && pasted[i] <= '9') digits[k++] = pasted[i];
            digits[k] = 0;
        }
        if (typed_pin || pasted[0]) {
            size_t k = 0;
            for (size_t i = 0; digits[i] && k < SEATAPI_PIN_LEN; i++)
                if (digits[i] >= '0' && digits[i] <= '9') W.pin[k++] = digits[i];
            W.pin[k] = 0;
        }
        memset(digits, 0, sizeof digits);
        memset(pasted, 0, sizeof pasted);
        if (b->button(b, "wl.use", T(S_USE_PIN), MKW_UI_BUTTON_PRIMARY)) {
            if (!seatapi_name_ok(W.name)) W.local = S_NAME_RULE;
            else if (!seatapi_pin_ok(W.pin)) W.local = S_PIN_RULE;
            else {
                W.local = account_use_pin(W.name, W.pin) ? 0 : S_WAIT;
                memset(W.pin, 0, sizeof W.pin);
            }
        }
    } else if (b->button(b, "wl.register", T(S_REGISTER), MKW_UI_BUTTON_PRIMARY)) {
        if (!seatapi_name_ok(W.name)) W.local = S_NAME_RULE;
        else W.local = account_register(W.name) ? 0 : S_WAIT;
    }
    if (taken) b->text(b, MKW_UI_TONE_DIM, T(S_TAKEN_HINT));
    else if (b->row_action(b, "wl.have_pin", T(W.have_pin ? S_NO_PIN : S_HAVE_PIN), NULL, T(S_HAVE_PIN_DESC))) {
        W.have_pin = !W.have_pin;
        memset(W.pin, 0, sizeof W.pin);
    }
    b->disabled(b, 0);
}

static void step_nextendo(const MkwUiBuilder *b, const NxView *v, int *ok) {
    char line[300];
    b->section(b, T(S_NX_SECTION));
    *ok = 0;
    if (!v->loaded) {
        b->busy(b, T(S_READING));
        return;
    }
    if (v->linking) {
        b->busy(b, T(S_NX_WAITING));
        b->text(b, MKW_UI_TONE_NORMAL, T(v->browser_opened ? S_NX_OPENED : S_NX_NO_BROWSER));
        b->text(b, MKW_UI_TONE_DIM, v->link_url);
        if (b->button(b, "wl.nx_cancel", T(S_NX_CANCEL), MKW_UI_BUTTON_NORMAL)) nextendo_sign_in_cancel();
        return;
    }
    if (!v->linked) {
        b->text(b, MKW_UI_TONE_NORMAL, T(S_NX_TEXT));
        b->text(b, MKW_UI_TONE_DIM, T(S_NX_PRIVACY));
        if (v->note[0]) b->text(b, v->note_error ? MKW_UI_TONE_ERROR : MKW_UI_TONE_INFO, v->note);
        if (W.said[0]) b->text(b, MKW_UI_TONE_WARN, W.said);
        b->disabled(b, mkwmp_setup_locked(b));
        if (b->button(b, "wl.nx_signin", T(S_NX_SIGN_IN), MKW_UI_BUTTON_PRIMARY)) {
            W.said[0] = 0;
            nextendo_sign_in();
        }
        if (b->row_action(b, "wl.nx_create", T(S_NX_CREATE), NULL, NULL) && !nextendo_open_register())
            snprintf(W.said, sizeof W.said, "%s", T(S_NX_NO_BROWSER_PAGE));
        b->disabled(b, 0);
        return;
    }
    MkwUiIcon icon = ui_icon("user");
    if (v->friend_code[0]) fill(line, sizeof line, T(S_NX_CARD), "", v->friend_code);
    else snprintf(line, sizeof line, "%s", T(S_NX_CODE));
    uint32_t tone = v->standing == NX_STANDING_ALLOWED ? MKW_UI_TONE_OK
                    : v->standing == NX_STANDING_PROBLEM ? MKW_UI_TONE_ERROR
                    : v->standing == NX_STANDING_REFUSED ? MKW_UI_TONE_WARN : MKW_UI_TONE_NORMAL;
    b->card(b, "wl.nx_account", v->username, line, &icon, tone);
    if (v->checking) b->busy(b, T(S_NX_CHECKING));
    else if (v->standing == NX_STANDING_ALLOWED) b->text(b, MKW_UI_TONE_OK, T(S_NX_ALLOWED));
    else if (v->standing != NX_STANDING_NONE && v->standing_text[0]) b->text(b, tone, v->standing_text);
    *ok = 1;
}

void page_welcome_build(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    OnlineSnapshot s;
    online_core_snapshot(&s);
    NxView nx;
    nextendo_view(&nx);
    const char *player = b->profile_name ? b->profile_name : "";
    if (strncmp(W.player, player, sizeof W.player - 1) || !W.began) {   // the page anew, or another player
        if (W.began) {
            online_core_reload();
            account_pin_seen();
        }
        snprintf(W.player, sizeof W.player, "%s", player);
        form_clear();
        W.began = 1, W.net_pending = -1, W.quiet = s.acct.seq + 1;
    } else if (b->opened) {
        form_clear();
        W.net_pending = -1, W.quiet = s.acct.seq + 1;
    }
    mkwmp_welcome_refresh();   // the step and the card follow what the page is about to show
    mkwmp_privacy_nav_sync();  // the network may have been chosen here: Privacy follows it

    b->section(b, T(S_TITLE));
    b->text(b, MKW_UI_TONE_NORMAL, T(S_INTRO));
    if (mkwmp_setup_locked(b)) {   // the game went online with this setup (before, the game sets it up here)
        b->text(b, MKW_UI_TONE_DIM, mkwmp_setup_locked_text());
        return;
    }
    if (!s.account_read) {
        b->busy(b, T(S_READING));
        return;
    }

    // 1. the network
    b->section(b, T(S_NET_SECTION));
    int network = network_from_settings();
    if (W.net_pending >= 0) {
        if (W.net_pending == network) W.net_pending = -1;
        else network = W.net_pending;
    }
    const char *const names[2] = {T(S_NET_MKWMP), T(S_NET_NEXTENDO)};   // MKWMP first: the one the mod is for
    int index = network == NX_PLAY_NEXTENDO ? 1 : 0;
    if (b->row_choice(b, "wl.network", T(S_NET_ROW), T(S_NET_DESC), names, 2, &index)) {
        int pick = index == 1 ? NX_PLAY_NEXTENDO : NX_PLAY_MKWMP;
        if (!nextendo_set_play_on(pick)) online_core_setting_set("play_on", pick == NX_PLAY_MKWMP ? "mkwmp" : "nextendo");
        W.net_pending = pick, network = pick;
        form_clear();
    }

    int ok = 0;
    if (network == NX_PLAY_MKWMP) {
        int server_ok = 0, name_ok = 0;
        step_server(b, &s, &server_ok);
        if (server_ok) step_name(b, &s, &name_ok);
        if (server_ok && name_ok) {
            b->section(b, T(S_CONSENT_SECTION));
            page_privacy_consent_rows(b, &s, "wl", 1, 1);
            ok = page_privacy_accepted(&s);
        }
    } else {
        step_nextendo(b, &nx, &ok);
    }

    // the end: ready, or leave for now
    ok = ok && mkwmp_welcome_ready();
    if (ok) {
        b->section(b, T(S_READY_SECTION));
        MkwUiIcon icon = ui_icon("check");
        b->card(b, "wl.ready", T(S_READY_CARD), T(S_READY_TEXT), &icon, MKW_UI_TONE_OK);
        if (b->button(b, "wl.done", T(S_DONE), MKW_UI_BUTTON_PRIMARY)) ui_open(NULL);
    } else {
        b->spacer(b, 8);
        b->text(b, MKW_UI_TONE_DIM, T(S_LATER_TEXT));
        if (b->button(b, "wl.later", T(S_LATER), MKW_UI_BUTTON_NORMAL)) ui_open(NULL);
    }
}

int mkwmp_page_welcome_register(int home_order) {
    g_home_order = home_order;
    const MkwUiApi *ui = ui_api();
    if (!ui) return 0;   // (in the game the runtime keeps the step and the card and shows neither)
    plat_lock(&g_lock);
    g_last = -1;   // the runtime dropped what was registered before
    plat_unlock(&g_lock);
    W.began = 0, W.net_pending = -1;
    int ok = ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "welcome", UI_TITLE(kEn[S_TITLE]),
                                 .build = page_welcome_build});
    online_core_on_change(mkwmp_welcome_refresh);
    mkwmp_welcome_refresh();
    return ok;
}
