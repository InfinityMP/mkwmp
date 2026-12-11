// Options > Profile: the player's MKWMP name and its PIN on the server in use (work package M1 of
// docs/native-ui/PHASE3-MOD-ONLINE.md). The launcher's ProfileForm.cs as descriptors: with no account, a name field
// and Register, or the name's PIN and Use; with one, a card, the PIN (dots until asked for), a check of the sign-in,
// and the ways out (another gamertag, sign out here, delete on the server).
//
// The build only copies the core's snapshot, formats text and keeps the form (the UI thread's own); what the player
// asks for is queued in online/account.c, whose worker does the rest and changes the snapshot.
//
// mkw_ui.h version 1 as vendored has no name character set for a text row (gap G3: the name is checked after entry
// and the rule shown in tone ERROR) and no question (gap G6: Delete and Sign Out change the page into the question,
// with the DANGER button and Cancel).
//
// Every string of the page is in kEn below, by id; T() gives the text in the menu language (strings.h).
#include "page_profile.h"

#include "../online/account.h"
#include "../online/core.h"
#include "../online/nextendo_auth.h"
#include "../online/servers.h"
#include "../online/voicedev.h"
#include "page_nextendo.h"

#include <stdio.h>
#include <string.h>

// ---- strings
enum {
    S_NONE,
    S_NAV, S_SECTION, S_READING, S_BUSY, S_IN_GAME,
    S_CARD_ON, S_CARD_UNCHECKED, S_KEEP_PIN,
    S_PIN, S_PIN_SHOW, S_PIN_HIDE, S_PIN_NEW, S_PIN_OK,
    S_CHECK, S_CHECK_DESC, S_CHECKED, S_UNCHECKED,
    S_CHANGE, S_CHANGE_DESC, S_SIGN_OUT, S_DELETE_SECTION, S_DELETE, S_DELETE_CAPTION,
    S_DELETE_TITLE, S_DELETE_BODY, S_DELETE_YES, S_SIGN_OUT_TITLE, S_SIGN_OUT_BODY, S_SIGN_OUT_YES, S_CANCEL,
    S_NAME, S_NAME_HINT, S_PIN_HINT, S_REGISTER, S_USE, S_HAVE_PIN, S_NO_PIN, S_HAVE_PIN_DESC, S_TAKEN_HINT,
    S_KEEP, S_KEEP_CAPTION, S_REGISTER_TO_PLAY, S_REGISTER_ON, S_CHOOSE_SERVER,
    // how an action ended
    S_REGISTERED, S_SIGNED_IN, S_RESTORED, S_PIN_KEPT, S_DELETED, S_SIGNED_OUT, S_CONSENT_STORED, S_CONSENT_HERE,
    S_CONSENT_WITHDRAWN,
    S_E_NAME_RULE, S_E_PIN_RULE, S_E_NO_SERVER, S_E_NO_ACCOUNT, S_E_IN_GAME, S_E_BUSY, S_E_NAME_TAKEN,
    S_E_NAME_RESERVED, S_E_EXPIRED_TAKEN, S_E_PIN_WRONG, S_E_NOT_REGISTERED, S_E_BANNED, S_E_RATE_LIMITED,
    S_E_NAME_IN_USE, S_E_PRIVACY_REQUIRED, S_E_PRIVACY_VERSION, S_E_SIGNED_OUT, S_E_UNREACHABLE, S_E_BAD_ANSWER,
    S_E_SERVER, S_E_REFUSED, S_E_NOT_SAVED, S_E_PIN_NOT_SAVED, S_E_CONSENT_NOT_STORED,
    S_COUNT
};

static const char *const kEn[S_COUNT] = {
    [S_NONE] = "",
    [S_NAV] = K("profile.nav", "Profile"),
    [S_SECTION] = K("profile.section", "Profile"),
    [S_READING] = K("profile.reading", "Reading your profile..."),
    [S_BUSY] = K("profile.busy", "Asking the server..."),
    [S_IN_GAME] = K("profile.in_game", "Your profile cannot be changed while the game runs: the game signed in with it when it started."),
    [S_CARD_ON] = K("profile.card_on", "Registered on {server}"),
    [S_CARD_UNCHECKED] = K("profile.card_unchecked", "On {server}. The PIN has not been checked with the server yet."),
    [S_KEEP_PIN] = K("profile.keep_pin", "Your PIN: keep it to use this gamertag on another device."),
    [S_PIN] = K("profile.pin", "PIN"),
    [S_PIN_SHOW] = K("profile.pin_show", "Show PIN"),
    [S_PIN_HIDE] = K("profile.pin_hide", "Hide PIN"),
    [S_PIN_NEW] = K("profile.pin_new", "Write it down. It is the only key to this gamertag on another device, and the server keeps only a hash of it."),
    [S_PIN_OK] = K("profile.pin_ok", "I Wrote It Down"),
    [S_CHECK] = K("profile.check", "Check Sign-In"),
    [S_CHECK_DESC] = K("profile.check_desc", "Asks the server whether this gamertag and its PIN still hold. A profile the server removed after a "
                     "month unused is registered again with your PIN."),
    [S_CHECKED] = K("profile.checked", "The server took this PIN"),
    [S_UNCHECKED] = K("profile.unchecked", "Not checked yet"),
    [S_CHANGE] = K("profile.change", "Use Another Gamertag"),
    [S_CHANGE_DESC] = K("profile.change_desc", "A PIN belongs to one gamertag. Write this one down first: registering another gamertag replaces it "
                      "on this device."),
    [S_SIGN_OUT] = K("profile.sign_out", "Sign Out on This Device"),
    [S_DELETE_SECTION] = K("profile.delete_section", "Delete"),
    [S_DELETE] = K("profile.delete", "Delete My Profile on This Server"),
    [S_DELETE_CAPTION] = K("profile.delete_caption", "Removes the gamertag and its PIN from this server. Anyone can then register it."),
    [S_DELETE_TITLE] = K("profile.delete_title", "Delete your profile from server?"),
    [S_DELETE_BODY] = K("profile.delete_body", "\"{name}\" and its PIN will be removed from {server}. Anyone can then register this gamertag there."),
    [S_DELETE_YES] = K("profile.delete_yes", "Delete"),
    [S_SIGN_OUT_TITLE] = K("profile.sign_out_title", "Sign out on this device?"),
    [S_SIGN_OUT_BODY] = K("profile.sign_out_body", "\"{name}\" and its PIN will be forgotten on this device. The profile stays on {server}: only its "
                        "PIN brings it back, so write the PIN down first."),
    [S_SIGN_OUT_YES] = K("profile.sign_out_yes", "Sign Out"),
    [S_CANCEL] = K("profile.cancel", "Cancel"),
    [S_NAME] = K("profile.name", "Gamertag"),
    [S_NAME_HINT] = K("profile.name_hint", "your gamertag"),
    [S_PIN_HINT] = K("profile.pin_hint", "PIN (6 digits)"),
    [S_REGISTER] = K("profile.register", "Register"),
    [S_USE] = K("profile.use", "Use"),
    [S_HAVE_PIN] = K("profile.have_pin", "I already have a PIN for this gamertag"),
    [S_NO_PIN] = K("profile.no_pin", "I have no PIN yet"),
    [S_HAVE_PIN_DESC] = K("profile.have_pin_desc", "A gamertag you registered before, here or on another device, comes back with its PIN."),
    [S_TAKEN_HINT] = K("profile.taken_hint", "Not yours? Type another name above."),
    [S_KEEP] = K("profile.keep", "Keep My Gamertag"),
    [S_KEEP_CAPTION] = K("profile.keep_caption", "Nothing changes until you press Register or Use."),
    [S_REGISTER_TO_PLAY] = K("profile.register_to_play", "Register a gamertag to play. You'll get a 6-digit PIN."),
    [S_REGISTER_ON] = K("profile.register_on", "It will be registered on {server}."),
    [S_CHOOSE_SERVER] = K("profile.choose_server", "Choose a server first (Options > Servers)."),

    [S_REGISTERED] = K("profile.registered", "{name} is registered on {server}. This is its PIN."),
    [S_SIGNED_IN] = K("profile.signed_in", "Signed in as {name}."),
    [S_RESTORED] = K("profile.restored", "{name} had expired on the server: it is registered again with your PIN."),
    [S_PIN_KEPT] = K("profile.pin_kept", "The server could not be asked right now. The PIN is kept and tried the next time you go online."),
    [S_DELETED] = K("profile.deleted", "Profile deleted. Pick a gamertag to create a new one."),
    [S_SIGNED_OUT] = K("profile.signed_out", "Signed out on this device. The profile is still on the server."),
    [S_CONSENT_STORED] = K("profile.consent_stored", "Your consent is stored on the server."),
    [S_CONSENT_HERE] = K("profile.consent_here", "Your consent is kept on this device."),
    [S_CONSENT_WITHDRAWN] = K("profile.consent_withdrawn", "Your consent is withdrawn."),
    [S_E_NAME_RULE] = K("profile.e_name_rule", "3-16 letters, digits, - or _ (no spaces)"),
    [S_E_PIN_RULE] = K("profile.e_pin_rule", "A PIN has 6 digits."),
    [S_E_NO_SERVER] = K("profile.e_no_server", "Choose a server first (Options > Servers)."),
    [S_E_NO_ACCOUNT] = K("profile.e_no_account", "Register your gamertag, or enter its 6-digit PIN"),
    [S_E_IN_GAME] = K("profile.e_in_game", "Close the game to change your profile."),
    [S_E_BUSY] = K("profile.e_busy", "Wait for the server's answer."),
    [S_E_NAME_TAKEN] = K("profile.e_name_taken", "That gamertag is registered. If it's yours, enter its PIN."),
    [S_E_NAME_RESERVED] = K("profile.e_name_reserved", "That gamertag is set aside on this server. If it is yours, enter its PIN."),
    [S_E_EXPIRED_TAKEN] = K("profile.e_expired_taken", "{name} expired on the server and someone else registered it: pick another gamertag"),
    [S_E_PIN_WRONG] = K("profile.e_pin_wrong", "Wrong PIN for this gamertag"),
    [S_E_NOT_REGISTERED] = K("profile.e_not_registered", "Register this gamertag first"),
    [S_E_BANNED] = K("profile.e_banned", "This server does not let this gamertag or this connection in (banned)."),
    [S_E_RATE_LIMITED] = K("profile.e_rate_limited", "Too many tries. Wait {n} min, then try again."),
    [S_E_NAME_IN_USE] = K("profile.e_name_in_use", "This gamertag is online from somewhere else right now."),
    [S_E_PRIVACY_REQUIRED] = K("profile.e_privacy_required", "Confirm you're 18 or older and accept the privacy policy (Options > Privacy)"),
    [S_E_PRIVACY_VERSION] = K("profile.e_privacy_version", "The privacy policy changed: read it again before you accept."),
    [S_E_SIGNED_OUT] = K("profile.e_signed_out", "The sign-in lapsed: try again."),
    [S_E_UNREACHABLE] = K("profile.e_unreachable", "Server unreachable: retry"),
    [S_E_BAD_ANSWER] = K("profile.e_bad_answer", "The answer was not an MKWRecompMP server's: check the server (Options > Servers)."),
    [S_E_SERVER] = K("profile.e_server", "The server is in trouble right now: try again later."),
    [S_E_REFUSED] = K("profile.e_refused", "The server refused: {detail}"),
    [S_E_NOT_SAVED] = K("profile.e_not_saved", "The settings could not be written: nothing was saved."),
    [S_E_PIN_NOT_SAVED] = K("profile.e_pin_not_saved", "{name} is registered, but the settings could not be written: write this PIN down now."),
    [S_E_CONSENT_NOT_STORED] = K("profile.e_consent_not_stored", "The server could not store your answer: try again."),
};

static const char *T(int id) { return id > 0 && id < S_COUNT && kEn[id] ? mkwmp_str(kEn[id]) : ""; }

static int result_string(int result, int op) {
    switch (result) {
    case ACCOUNT_REGISTERED: return S_REGISTERED;
    case ACCOUNT_SIGNED_IN: return S_SIGNED_IN;
    case ACCOUNT_RESTORED: return S_RESTORED;
    case ACCOUNT_PIN_KEPT: return S_PIN_KEPT;
    case ACCOUNT_DELETED: return S_DELETED;
    case ACCOUNT_SIGNED_OUT: return S_SIGNED_OUT;
    case ACCOUNT_CONSENT_STORED: return S_CONSENT_STORED;
    case ACCOUNT_CONSENT_HERE: return S_CONSENT_HERE;
    case ACCOUNT_CONSENT_WITHDRAWN: return S_CONSENT_WITHDRAWN;
    case ACCOUNT_E_NAME_INVALID: return S_E_NAME_RULE;
    case ACCOUNT_E_PIN_INVALID: return S_E_PIN_RULE;
    case ACCOUNT_E_NO_SERVER: return S_E_NO_SERVER;
    case ACCOUNT_E_NO_ACCOUNT: return S_E_NO_ACCOUNT;
    case ACCOUNT_E_IN_GAME: return S_E_IN_GAME;
    case ACCOUNT_E_BUSY: return S_E_BUSY;
    case ACCOUNT_E_NAME_TAKEN: return S_E_NAME_TAKEN;
    case ACCOUNT_E_NAME_RESERVED: return S_E_NAME_RESERVED;
    case ACCOUNT_E_EXPIRED_TAKEN: return S_E_EXPIRED_TAKEN;
    case ACCOUNT_E_PIN_WRONG: return S_E_PIN_WRONG;
    case ACCOUNT_E_NOT_REGISTERED: return S_E_NOT_REGISTERED;
    case ACCOUNT_E_BANNED: return S_E_BANNED;
    case ACCOUNT_E_RATE_LIMITED: return S_E_RATE_LIMITED;
    case ACCOUNT_E_NAME_IN_USE: return S_E_NAME_IN_USE;
    case ACCOUNT_E_PRIVACY_REQUIRED: return S_E_PRIVACY_REQUIRED;
    case ACCOUNT_E_PRIVACY_VERSION: return S_E_PRIVACY_VERSION;
    case ACCOUNT_E_SIGNED_OUT: return S_E_SIGNED_OUT;
    case ACCOUNT_E_UNREACHABLE: return S_E_UNREACHABLE;
    case ACCOUNT_E_BAD_ANSWER: return S_E_BAD_ANSWER;
    case ACCOUNT_E_SERVER: return S_E_SERVER;
    case ACCOUNT_E_REFUSED: return S_E_REFUSED;
    case ACCOUNT_E_NOT_SAVED: return op == ACCOUNT_OP_REGISTER ? S_E_PIN_NOT_SAVED : S_E_NOT_SAVED;
    case ACCOUNT_E_CONSENT_NOT_STORED: return S_E_CONSENT_NOT_STORED;
    default: return S_NONE;   // ACCOUNT_NONE, ACCOUNT_SERVER_SET: the page says nothing
    }
}

const char *page_profile_result_text(int result, int op) { return T(result_string(result, op)); }

// tmpl with {name}, {server}, {n} and {detail} filled in (the launcher's catalogs use the same braces).
static void fill(char *out, size_t cap, const char *tmpl, const char *name, const char *server, int n, const char *detail) {
    size_t k = 0;
    if (!cap) return;
    while (*tmpl && k + 1 < cap) {
        const char *with = NULL;
        char num[16];
        size_t skip = 0;
        if (!strncmp(tmpl, "{name}", 6)) with = name ? name : "", skip = 6;
        else if (!strncmp(tmpl, "{server}", 8)) with = server ? server : "", skip = 8;
        else if (!strncmp(tmpl, "{detail}", 8)) with = detail ? detail : "", skip = 8;
        else if (!strncmp(tmpl, "{n}", 3)) snprintf(num, sizeof num, "%d", n), with = num, skip = 3;
        if (!with) {
            out[k++] = *tmpl++;
            continue;
        }
        for (; *with && k + 1 < cap; with++)
            out[k++] = (unsigned char)*with >= 0x20 ? *with : ' ';   // one line: a server's words may hold anything
        tmpl += skip;
    }
    out[k] = 0;
}

void page_profile_result_line(int result, int op, const char *name, const char *server, int retry_after,
                              const char *detail, char *out, size_t cap) {
    int minutes = retry_after > 0 ? (retry_after + 59) / 60 : 1;
    fill(out, cap, page_profile_result_text(result, op), name, server, minutes, detail && *detail ? detail : "-");
}

static uint32_t result_tone(int result) {
    if (account_failed(result)) return result == ACCOUNT_E_NAME_TAKEN || result == ACCOUNT_E_NAME_RESERVED ? MKW_UI_TONE_WARN : MKW_UI_TONE_ERROR;
    if (result == ACCOUNT_PIN_KEPT) return MKW_UI_TONE_WARN;
    if (result == ACCOUNT_DELETED || result == ACCOUNT_SIGNED_OUT) return MKW_UI_TONE_INFO;
    return MKW_UI_TONE_OK;
}

// ---- the form (the UI thread's)
enum { CONFIRM_NONE, CONFIRM_DELETE, CONFIRM_SIGN_OUT };

static struct {
    char player[128];                   // the runtime's player the form belongs to
    char name[SEATAPI_NAME_MAX + 1];    // the gamertag being typed
    char pin[SEATAPI_PIN_LEN + 1];      // the PIN being typed
    int have_pin;                       // "I already have a PIN for this gamertag"
    int editing;                        // "Use Another Gamertag": the entry form over an account that still exists
    int confirm;                        // CONFIRM_*
    int local;                          // a message of the form's own (S_*), 0: none
    uint32_t seen;                      // acct.seq whose effects the form has taken
    uint32_t quiet;                     // acct.seq whose message is no longer shown (+1; 0: none)
    int began;                          // the form saw a build since the core started
} F;

static void form_clear(void) {
    memset(F.name, 0, sizeof F.name);
    memset(F.pin, 0, sizeof F.pin);
    F.have_pin = F.editing = F.confirm = F.local = 0;
}

static int same_name(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a, y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (x != y) return 0;
    }
    return *a == *b;
}

static void line(const MkwUiBuilder *b, uint32_t tone, int id, const char *name, const char *server) {
    char text[400];
    fill(text, sizeof text, T(id), name, server, 0, "");
    b->text(b, tone, text);
}

void mkwmp_account_where(const struct OnlineSnapshot *s, char *out, size_t cap) {
    char base[300];
    seatapi_untag(s->accounts, base, sizeof base);
    if (s->identity_name[0]) snprintf(out, cap, "%s", s->identity_name);
    else account_server_host(base[0] ? base : s->server, out, cap);
}

// An action was asked for: its message replaces whatever the page said; 0 queued means another one runs.
static void sent(int queued) { F.local = queued ? 0 : S_E_BUSY; }

void page_profile_build(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    // the provider decides the content: the Nextendo account, or the gamertag and PIN of the MKWMP servers
    if (nextendo_provider() == NX_PLAY_NEXTENDO) {
        mkwmp_nextendo_content(b);
        return;
    }
    OnlineSnapshot s;
    online_core_snapshot(&s);
    const OnlineAccount *a = &s.acct;
    const char *player = b->profile_name ? b->profile_name : "";
    int in_game = mkwmp_setup_locked(b);   // the game went online with it: fixed this run

    // Another player (the start screen's Profiles page), or the page shown anew: an empty form, and what the last
    // action said is old news. Another player's settings are another account: read again, and no PIN on screen.
    if (strncmp(F.player, player, sizeof F.player - 1) || !F.began) {
        if (F.began) {
            online_core_reload();
            account_pin_seen();
        }
        snprintf(F.player, sizeof F.player, "%s", player);
        form_clear();
        F.began = 1, F.seen = a->seq, F.quiet = a->seq + 1;
    } else if (b->opened) {
        form_clear();
        F.seen = a->seq, F.quiet = a->seq + 1;
    }
    if (a->seq != F.seen) {   // an action ended since the last build (or the core started again: nothing is hushed)
        if (a->seq < F.seen) F.quiet = 0;
        F.seen = a->seq;
        F.confirm = 0, F.local = 0;
        if (!account_failed(a->result)) form_clear();
    }

    char host[200], text[400];
    mkwmp_account_where(&s, host, sizeof host);
    int has_account = seatapi_name_ok(s.name) && s.has_pin;
    int busy = a->busy != 0;
    int said = a->seq && F.quiet != a->seq + 1 && result_string(a->result, a->op);

    b->section(b, T(S_SECTION));
    if (!s.account_read) {
        b->busy(b, T(S_READING));
        return;
    }
    if (in_game) b->text(b, MKW_UI_TONE_DIM, mkwmp_setup_locked_text());

    if (has_account && !F.editing) {
        fill(text, sizeof text, T(a->checked ? S_CARD_ON : S_CARD_UNCHECKED), s.name, host, 0, "");
        MkwUiIcon icon = ui_icon("user");
        b->card(b, "profile.card", s.name, text, &icon, a->checked ? MKW_UI_TONE_OK : MKW_UI_TONE_NORMAL);
        // exactly one message line
        if (F.local) b->text(b, MKW_UI_TONE_ERROR, T(F.local));
        else if (said) {
            page_profile_result_line(a->result, a->op, a->about, host, a->retry_after, a->detail, text, sizeof text);
            b->text(b, result_tone(a->result), text);
        } else b->text(b, MKW_UI_TONE_DIM, T(S_KEEP_PIN));
        if (busy) b->busy(b, T(S_BUSY));
        if (a->pin_new) b->text(b, MKW_UI_TONE_WARN, T(S_PIN_NEW));

        b->disabled(b, busy);
        char pin[SEATAPI_PIN_LEN + 1];
        int shown = account_pin(pin);
        if (b->row_action(b, "profile.pin", T(S_PIN), shown ? pin : "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2",
                          T(shown ? S_PIN_HIDE : S_PIN_SHOW)))
            account_show_pin(!shown);
        memset(pin, 0, sizeof pin);
        if (a->pin_new && b->button(b, "profile.pin_ok", T(S_PIN_OK), MKW_UI_BUTTON_PRIMARY)) account_pin_seen();
        if (b->row_action(b, "profile.check", T(S_CHECK), T(a->checked ? S_CHECKED : S_UNCHECKED), T(S_CHECK_DESC)))
            sent(account_check());

        b->disabled(b, busy || in_game);
        if (F.confirm == CONFIRM_DELETE || F.confirm == CONFIRM_SIGN_OUT) {
            int del = F.confirm == CONFIRM_DELETE;
            b->section(b, T(del ? S_DELETE_TITLE : S_SIGN_OUT_TITLE));
            line(b, MKW_UI_TONE_WARN, del ? S_DELETE_BODY : S_SIGN_OUT_BODY, s.name, host);
            if (b->button(b, del ? "profile.delete_yes" : "profile.sign_out_yes", T(del ? S_DELETE_YES : S_SIGN_OUT_YES),
                          MKW_UI_BUTTON_DANGER)) {
                int posted = del ? account_delete() : account_sign_out();
                if (del && posted) voicedev_mutes_forget();
                sent(posted);
                F.confirm = CONFIRM_NONE;
            }
            if (b->button(b, "profile.cancel", T(S_CANCEL), MKW_UI_BUTTON_NORMAL)) F.confirm = CONFIRM_NONE;
        } else {
            if (b->row_action(b, "profile.change", T(S_CHANGE), NULL, T(S_CHANGE_DESC))) {
                form_clear();
                F.editing = 1;
                F.quiet = a->seq + 1;   // the entry form starts with its own words
            }
            if (b->button(b, "profile.sign_out", T(S_SIGN_OUT), MKW_UI_BUTTON_NORMAL)) F.confirm = CONFIRM_SIGN_OUT;
            b->section(b, T(S_DELETE_SECTION));
            b->text(b, MKW_UI_TONE_DIM, T(S_DELETE_CAPTION));
            if (b->button(b, "profile.delete", T(S_DELETE), MKW_UI_BUTTON_DANGER)) F.confirm = CONFIRM_DELETE;
        }
        b->disabled(b, 0);
        return;
    }

    // ---- no account yet, or another gamertag over the one there is
    // the server said the typed name is someone's: if it is the player's, its PIN goes here
    int taken = said && (a->result == ACCOUNT_E_NAME_TAKEN || a->result == ACCOUNT_E_NAME_RESERVED) && F.name[0] &&
                same_name(a->about, F.name);
    if (F.local) b->text(b, MKW_UI_TONE_ERROR, T(F.local));
    else if (said) {
        page_profile_result_line(a->result, a->op, a->about, host, a->retry_after, a->detail, text, sizeof text);
        b->text(b, result_tone(a->result), text);
    } else if (!s.server[0]) b->text(b, MKW_UI_TONE_WARN, T(S_CHOOSE_SERVER));
    else b->text(b, MKW_UI_TONE_NORMAL, T(S_REGISTER_TO_PLAY));
    if (s.server[0]) line(b, MKW_UI_TONE_DIM, S_REGISTER_ON, "", host);
    if (busy) b->busy(b, T(S_BUSY));

    b->disabled(b, busy || in_game);
    char typed[SEATAPI_NAME_MAX + 1];
    snprintf(typed, sizeof typed, "%s", F.name);
    if (b->row_text(b, "profile.name", T(S_NAME), T(S_NAME_HINT), typed, (int)sizeof typed, 0)) {
        size_t k = 0;   // no spaces (ProfileForm.Name); the cap keeps it at 16
        for (size_t i = 0; typed[i] && k < SEATAPI_NAME_MAX; i++)
            if (typed[i] != ' ' && typed[i] != '\t') F.name[k++] = typed[i];
        F.name[k] = 0;
        memset(F.pin, 0, sizeof F.pin);   // a PIN belongs to one name
        F.quiet = a->seq + 1;             // what was said was about the name before
        F.local = F.name[0] && !seatapi_name_ok(F.name) ? S_E_NAME_RULE : 0;
        taken = 0;
    }
    int pin_entry = taken || F.have_pin;
    if (pin_entry) {
        char digits[SEATAPI_PIN_LEN + 1];
        snprintf(digits, sizeof digits, "%s", F.pin);
        int typed_pin = b->row_text(b, "profile.pin_entry", T(S_PIN), T(S_PIN_HINT), digits, (int)sizeof digits,
                                    MKW_INPUT_PASSWORD | MKW_INPUT_DIGITS);
        char pasted[64] = "";
        if (ui_paste(b, "profile.pin_paste", pasted, (int)sizeof pasted)) {   // the digits of what was copied
            size_t k = 0;
            for (size_t i = 0; pasted[i] && k < SEATAPI_PIN_LEN; i++)
                if (pasted[i] >= '0' && pasted[i] <= '9') digits[k++] = pasted[i];
            digits[k] = 0;
        }
        if (typed_pin || pasted[0]) {
            size_t k = 0;
            for (size_t i = 0; digits[i] && k < SEATAPI_PIN_LEN; i++)
                if (digits[i] >= '0' && digits[i] <= '9') F.pin[k++] = digits[i];
            F.pin[k] = 0;
            if (F.local == S_E_PIN_RULE) F.local = 0;
        }
        memset(digits, 0, sizeof digits);
        memset(pasted, 0, sizeof pasted);
        if (b->button(b, "profile.use", T(S_USE), MKW_UI_BUTTON_PRIMARY)) {
            if (!seatapi_name_ok(F.name)) F.local = S_E_NAME_RULE;
            else if (!seatapi_pin_ok(F.pin)) F.local = S_E_PIN_RULE;
            else {
                sent(account_use_pin(F.name, F.pin));
                memset(F.pin, 0, sizeof F.pin);
            }
        }
    } else if (b->button(b, "profile.register", T(S_REGISTER), MKW_UI_BUTTON_PRIMARY)) {
        if (!seatapi_name_ok(F.name)) F.local = S_E_NAME_RULE;
        else sent(account_register(F.name));
    }
    if (taken) b->text(b, MKW_UI_TONE_DIM, T(S_TAKEN_HINT));
    else if (b->row_action(b, "profile.have_pin", T(F.have_pin ? S_NO_PIN : S_HAVE_PIN), NULL, T(S_HAVE_PIN_DESC))) {
        F.have_pin = !F.have_pin;
        memset(F.pin, 0, sizeof F.pin);
    }
    if (has_account) {   // F.editing: the account is still there
        b->text(b, MKW_UI_TONE_DIM, T(S_KEEP_CAPTION));
        if (b->button(b, "profile.keep", T(S_KEEP), MKW_UI_BUTTON_NORMAL)) form_clear();
    }
    b->disabled(b, 0);
}

int page_profile_register(int order) {
    // the account's two seams with the server list: the PIN follows the server the player picks there, and the list
    // knows the servers the player has a profile on (the core runs by now: ui.c starts it before the pages)
    servers_on_selected = account_server_selected;
    account_sync();
    return ui_nav((MkwUiNavItem){.page = "options", .id = "profile", UI_LABEL(kEn[S_NAV]), .icon = ui_icon("user"),
                                 .order = order, .build = page_profile_build});
}
