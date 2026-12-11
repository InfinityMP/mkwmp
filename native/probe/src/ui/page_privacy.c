// The privacy policy and the consent: see page_privacy.h. A port of the launcher's PrivacyViewModel, PrivacyPolicyPanel
// and the consent page of its welcome (Launcher.Privacy.cs for the rules).
//
// The policy is the server's own: the mod has none of its own, and a server that publishes none (404) gets a note
// saying so. It is read on the online core's worker (a blocking GET), kept in memory (at most 256 KiB, the extension's
// limit), and handed to the runtime with MkwUiApi.document_set from the build, on the UI thread. A runtime without
// document_set shows where to read it instead. The consent itself is account_set_consent's (online/account.c): the
// server's answer wins over the local flag.
//
// Every string of the page is in kEn below, by id; T() gives the text in the menu language (strings.h).
#include "page_privacy.h"

#include "../online/account.h"
#include "../online/nextendo_auth.h"
#include "../plat.h"
#include "page_profile.h"
#include "page_servers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    S_NONE,
    S_NAV, S_SECTION, S_FROM, S_VERSION, S_LOADING, S_NO_SERVER, S_NO_POLICY, S_UNREACHABLE, S_RETRY, S_CUT,
    S_NO_DOCUMENT, S_OPEN, S_OTHER_NETWORK,
    S_CONSENT_SECTION, S_P1, S_P2, S_P3, S_P4, S_READ, S_READ_DESC, S_SWITCH, S_ACCEPTED, S_NOT_ACCEPTED, S_CAPTION_ON,
    S_CAPTION_OFF, S_NO_PROFILE, S_WITHDRAW_TITLE, S_WITHDRAW_BODY, S_WITHDRAW_YES, S_BUSY,
    S_COUNT
};

static const char *const kEn[S_COUNT] = {
    [S_NONE] = "",
    [S_NAV] = K("privacy.nav", "Privacy"),
    [S_SECTION] = K("privacy.section", "Privacy Policy"),
    [S_FROM] = K("privacy.from", "The policy of {host}"),
    [S_VERSION] = K("privacy.version", "version {version}"),
    [S_LOADING] = K("privacy.loading", "Reading the policy of {host}..."),
    [S_NO_SERVER] = K("privacy.no_server", "Choose a server first (Options > Servers): the policy is the server's."),
    [S_NO_POLICY] = K("privacy.no_policy", "{host} publishes no privacy policy of its own."),
    [S_UNREACHABLE] = K("privacy.unreachable", "The policy of {host} could not be read now."),
    [S_RETRY] = K("privacy.retry", "Try Again"),
    [S_CUT] = K("privacy.cut", "The policy is longer than this page can show. Read it in your browser: {host}/privacy"),
    [S_NO_DOCUMENT] = K("privacy.no_document", "This version of the game cannot show the policy here. Read it in your browser:"),
    [S_OPEN] = K("privacy.open", "Open in the Browser"),
    [S_OTHER_NETWORK] = K("privacy.other_network", "This is the policy of MKWRecompMP servers. On Nextendo Network, Nextendo's own terms apply."),
    [S_CONSENT_SECTION] = K("privacy.consent_section", "Your Consent"),
    [S_P1] = K("privacy.p1", "MKWRecompMP's online play, friends and voice chat are for adults: you must be 18 or older."),
    [S_P2] = K("privacy.p2", "The server keeps your gamertag, a hash of your PIN, your friends and any report you file. Unused gamertags "
             "are deleted after a month; you can delete yours any time (Options > Profile)."),
    [S_P3] = K("privacy.p3", "Voice chat works only in private rooms, relayed live to the players in your room; a camera you turn on is "
             "shown only to mutual friends there. Neither is ever recorded."),
    [S_P4] = K("privacy.p4", "On this device the mod keeps your last 5 races for 48 hours: the players you raced with. They are never sent "
             "to any server."),
    [S_READ] = K("privacy.read", "Read the Privacy Policy"),
    [S_READ_DESC] = K("privacy.read_desc", "The policy of your server, in full."),
    [S_SWITCH] = K("privacy.switch", "I'm 18 or older and I accept the privacy policy"),
    [S_ACCEPTED] = K("privacy.accepted", "Accepted"),
    [S_NOT_ACCEPTED] = K("privacy.not_accepted", "Not accepted"),
    [S_CAPTION_ON] = K("privacy.caption_on", "Kept by this server with your profile. Turn it off to withdraw: friends, voice and seats then stop "
                     "until you accept again."),
    [S_CAPTION_OFF] = K("privacy.caption_off", "This server has no consent from you for its current privacy policy. Friends, voice and a seat wait "
                      "for it."),
    [S_NO_PROFILE] = K("privacy.no_profile", "Register a gamertag first: the server keeps your consent with your profile."),
    [S_WITHDRAW_TITLE] = K("privacy.withdraw_title", "Withdraw your consent?"),
    [S_WITHDRAW_BODY] = K("privacy.withdraw_body", "Friends, voice chat and seats on {host} stop until you accept the privacy policy again. Your "
                        "profile stays."),
    [S_WITHDRAW_YES] = K("privacy.withdraw_yes", "Withdraw"),
    [S_BUSY] = K("privacy.busy", "Asking the server..."),
};

static const char *T(int id) { return id > 0 && id < S_COUNT && kEn[id] ? mkwmp_str(kEn[id]) : ""; }

// tmpl with {host} and {version} filled in.
static void fill(char *out, size_t cap, const char *tmpl, const char *host, const char *version) {
    size_t k = 0;
    if (!cap) return;
    while (*tmpl && k + 1 < cap) {
        const char *with = NULL;
        size_t skip = 0;
        if (!strncmp(tmpl, "{host}", 6)) with = host ? host : "", skip = 6;
        else if (!strncmp(tmpl, "{version}", 9)) with = version ? version : "", skip = 9;
        if (!with) {
            out[k++] = *tmpl++;
            continue;
        }
        for (; *with && k + 1 < cap; with++) out[k++] = (unsigned char)*with >= 0x20 ? *with : ' ';
        tmpl += skip;
    }
    out[k] = 0;
}

// ---- the policy read from the server
enum { POLICY_NONE, POLICY_LOADING, POLICY_READY, POLICY_NONE_PUBLISHED, POLICY_UNREACHABLE };
enum { POLICY_MAX = 256 * 1024 };   // MkwUiApi.document_set's limit

static struct {
    PlatLock lock;
    int state;
    char base[300];                          // the accounts address the text is (being) read from
    char version[SEATAPI_PRIVACY_VERSION_MAX + 1];
    char *text;                              // POLICY_MAX + 1 bytes, once
    size_t len;
    int truncated;
    int doc_set;                             // the runtime holds the text (UI thread)
} P = {.lock = PLAT_LOCK_INIT};

static void job_fetch(void *arg) {
    (void)arg;
    char base[300];
    plat_lock(&P.lock);
    snprintf(base, sizeof base, "%s", P.base);
    char *text = P.text;
    plat_unlock(&P.lock);
    SeatApiPrivacy info;
    memset(&info, 0, sizeof info);
    SeatApiResult r = seatapi_privacy_get(base, text, POLICY_MAX + 1, &info);
    plat_lock(&P.lock);
    if (strcmp(base, P.base)) P.state = POLICY_NONE;   // another server was chosen meanwhile: read it anew
    else if (r.status == 200) {
        P.len = strlen(text), P.truncated = info.truncated;
        snprintf(P.version, sizeof P.version, "%s", info.version);
        P.state = POLICY_READY;
    } else if (r.status == 404) P.state = POLICY_NONE_PUBLISHED, P.len = 0;
    else P.state = POLICY_UNREACHABLE, P.len = 0;
    plat_unlock(&P.lock);
    ui_invalidate();
}

static int has_documents(const MkwUiBuilder *b) {
    const MkwUiApi *ui = ui_api();
    return ui && MKW_UI_HAS(ui, MkwUiApi, document_set) && ui->document_set && MKW_UI_HAS(b, MkwUiBuilder, document) &&
           b->document;
}

static void drop_document(void) {
    const MkwUiApi *ui = ui_api();
    if (P.doc_set && ui && MKW_UI_HAS(ui, MkwUiApi, document_set) && ui->document_set)
        ui->document_set(ui->ctx, "privacy", NULL, 0);
    P.doc_set = 0;
}

// Starts a read of the server's policy when the one held is not that server's (or there is none). The UI thread.
static void policy_want(const char *server, int retry) {
    plat_lock(&P.lock);
    int same = !strcmp(P.base, server);
    int start = (!same || P.state == POLICY_NONE || (retry && P.state == POLICY_UNREACHABLE)) && P.state != POLICY_LOADING;
    if (!same && P.state == POLICY_LOADING) P.state = POLICY_NONE;   // the running read will see the other server and stop
    if (start) {
        if (!P.text) P.text = malloc(POLICY_MAX + 1);
        if (!P.text) P.state = POLICY_UNREACHABLE;
        else {
            snprintf(P.base, sizeof P.base, "%s", server);
            P.state = POLICY_LOADING, P.len = 0, P.version[0] = 0, P.truncated = 0;
        }
    }
    int loading = start && P.state == POLICY_LOADING;
    plat_unlock(&P.lock);
    if (start) drop_document();
    if (loading && !online_core_post(job_fetch, NULL)) {
        plat_lock(&P.lock);
        P.state = POLICY_UNREACHABLE;
        plat_unlock(&P.lock);
    }
}

int page_privacy_policy_state(char *version, size_t cap, size_t *len) {
    plat_lock(&P.lock);
    int state = P.state;
    if (version && cap) snprintf(version, cap, "%s", P.version);
    if (len) *len = P.len;
    plat_unlock(&P.lock);
    return state;
}

// ---- the consent
int page_privacy_accepted(const OnlineSnapshot *s) {
    if (!s->consent) return 0;
    return !(s->acct.privacy_known && s->acct.privacy_enforced && !s->acct.privacy_accepted);
}

static struct {   // the UI thread's
    int withdraw;       // the question is up
    uint32_t quiet;     // acct.seq whose message is not shown (+1)
    int began;
} C;

static const char *version_shown(const char *server) {
    static char v[SEATAPI_PRIVACY_VERSION_MAX + 1];
    plat_lock(&P.lock);
    int ours = P.state == POLICY_READY && !strcmp(P.base, server) && P.version[0];
    if (ours) snprintf(v, sizeof v, "%s", P.version);
    plat_unlock(&P.lock);
    return ours ? v : NULL;   // NULL: the server's current one
}

void page_privacy_consent_rows(const MkwUiBuilder *b, const OnlineSnapshot *s, const char *prefix, int with_text,
                               int with_read) {
    char id[80], host[200], text[400];
    const OnlineAccount *a = &s->acct;
    mkwmp_account_where(s, host, sizeof host);
    if (with_text) {
        b->text(b, MKW_UI_TONE_NORMAL, T(S_P1));
        b->text(b, MKW_UI_TONE_NORMAL, T(S_P2));
        b->text(b, MKW_UI_TONE_NORMAL, T(S_P3));
        b->text(b, MKW_UI_TONE_NORMAL, T(S_P4));
    }
    if (with_read) {
        snprintf(id, sizeof id, "%s.read", prefix);
        if (b->row_action(b, id, T(S_READ), NULL, T(S_READ_DESC))) ui_open("privacy");
    }
    int has_account = seatapi_name_ok(s->name) && s->has_pin && s->server[0];
    int busy = a->busy != 0;
    int accepted = page_privacy_accepted(s);
    int in_game = mkwmp_setup_locked(b);   // the game went online with it: fixed this run

    // how the last consent action ended (exactly one line under the switch)
    int said = a->op == ACCOUNT_OP_CONSENT && a->seq && C.quiet != a->seq + 1;
    if (busy) b->busy(b, T(S_BUSY));
    else if (said) {
        page_profile_result_line(a->result, a->op, a->about, host, a->retry_after, a->detail, text, sizeof text);
        if (text[0]) b->text(b, account_failed(a->result) ? MKW_UI_TONE_ERROR : MKW_UI_TONE_OK, text);
    }
    if (!has_account) b->text(b, MKW_UI_TONE_WARN, T(S_NO_PROFILE));

    // (in a game that went online it can still be given: a new policy, or a seat refused for it, waits for that)
    b->disabled(b, busy || !has_account || (in_game && accepted));
    int on = accepted;
    snprintf(id, sizeof id, "%s.consent", prefix);
    if (b->row_toggle(b, id, T(S_SWITCH), T(accepted ? S_CAPTION_ON : S_CAPTION_OFF), &on)) {
        if (on) account_set_consent(1, version_shown(s->accounts));
        else if (MKW_UI_HAS(b, MkwUiBuilder, ask) && b->ask) C.withdraw = 1;
        else account_set_consent(0, NULL);   // no question on this runtime: the switch is the answer
    }
    b->disabled(b, 0);

    if (C.withdraw) {
        static const char *const answers[] = {"Withdraw"};
        fill(text, sizeof text, T(S_WITHDRAW_BODY), host, "");
        snprintf(id, sizeof id, "%s.withdraw", prefix);
        int r = MKW_UI_HAS(b, MkwUiBuilder, ask) && b->ask
                    ? b->ask(b, id, T(S_WITHDRAW_TITLE), text, answers, 1, MKW_UI_BUTTON_DANGER)
                    : -1;
        if (r) {
            C.withdraw = 0;
            if (r == 1) account_set_consent(0, NULL);
        }
    }
}

// ---- the page
void page_privacy_build(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    OnlineSnapshot s;
    online_core_snapshot(&s);
    char host[200], text[600], version[SEATAPI_PRIVACY_VERSION_MAX + 1];
    if (b->opened || !C.began) {
        C.began = 1, C.withdraw = 0;
        C.quiet = s.acct.seq + 1;   // what an earlier action said is old news
    }
    char at[300];   // the policy is the one of whoever keeps the account
    seatapi_untag(s.accounts, at, sizeof at);
    mkwmp_account_where(&s, host, sizeof host);

    b->section(b, T(S_SECTION));
    NxView nx;
    nextendo_view(&nx);
    if (nx.loaded && nx.mode) b->text(b, MKW_UI_TONE_DIM, T(S_OTHER_NETWORK));
    if (!s.account_read) {
        b->busy(b, T(S_BUSY));
        return;
    }
    if (!s.server[0]) {
        b->text(b, MKW_UI_TONE_WARN, T(S_NO_SERVER));
    } else {
        policy_want(s.accounts, 0);
        size_t len = 0;
        int state = page_privacy_policy_state(version, sizeof version, &len);
        switch (state) {
        case POLICY_LOADING:
        case POLICY_NONE:
            fill(text, sizeof text, T(S_LOADING), host, "");
            b->busy(b, text);
            break;
        case POLICY_NONE_PUBLISHED:
            fill(text, sizeof text, T(S_NO_POLICY), host, "");
            b->text(b, MKW_UI_TONE_DIM, text);
            break;
        case POLICY_UNREACHABLE:
            fill(text, sizeof text, T(S_UNREACHABLE), host, "");
            b->text(b, MKW_UI_TONE_ERROR, text);
            if (b->row_action(b, "pv.retry", T(S_RETRY), NULL, NULL)) policy_want(s.accounts, 1);
            break;
        default: {   // POLICY_READY
            fill(text, sizeof text, T(S_FROM), host, "");
            if (strlen(version) >= 12) {
                char v[40], rest[300];
                snprintf(v, sizeof v, "%.12s", version);
                fill(rest, sizeof rest, T(S_VERSION), "", v);
                size_t n = strlen(text);
                snprintf(text + n, sizeof text - n, " (%s)", rest);
            }
            b->text(b, MKW_UI_TONE_DIM, text);
            const MkwUiApi *ui = ui_api();
            if (has_documents(b)) {
                if (!P.doc_set) {
                    plat_lock(&P.lock);
                    P.doc_set = ui->document_set(ui->ctx, "privacy", P.text, P.len);
                    plat_unlock(&P.lock);
                }
                b->document(b, "privacy");
                if (P.truncated) {   // cut at the extension's limit
                    fill(text, sizeof text, T(S_CUT), at, "");
                    b->text(b, MKW_UI_TONE_WARN, text);
                }
            } else {
                b->text(b, MKW_UI_TONE_DIM, T(S_NO_DOCUMENT));
                snprintf(text, sizeof text, "%s/privacy", at);
                b->text(b, MKW_UI_TONE_NORMAL, text);
                if (ui && MKW_UI_HAS(ui, MkwUiApi, open_url) && ui->open_url &&
                    b->row_action(b, "pv.open", T(S_OPEN), NULL, NULL))
                    ui->open_url(ui->ctx, text);
            }
            break;
        }
        }
    }

    b->section(b, T(S_CONSENT_SECTION));
    MkwUiIcon icon = ui_icon("shield");
    int accepted = page_privacy_accepted(&s);
    b->card(b, "pv.status", T(accepted ? S_ACCEPTED : S_NOT_ACCEPTED), s.server[0] ? host : "", &icon,
            accepted ? MKW_UI_TONE_OK : MKW_UI_TONE_WARN);
    page_privacy_consent_rows(b, &s, "pv", 0, 0);
}

static int g_nav_order = 30, g_nav_on;   // the sidebar entry: where it goes, and whether it is registered

int mkwmp_page_privacy_register(int order) {
    plat_lock(&P.lock);
    P.state = POLICY_NONE, P.base[0] = 0, P.version[0] = 0, P.len = 0, P.doc_set = 0;   // the runtime dropped its copy
    plat_unlock(&P.lock);
    C.withdraw = 0, C.began = 0;
    int ok = ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "privacy", UI_TITLE(kEn[S_SECTION]),
                                 .build = page_privacy_build});
    g_nav_order = order, g_nav_on = 0;
    mkwmp_servers_set_provider_hook(mkwmp_privacy_nav_sync);
    mkwmp_privacy_nav_sync();   // the entry is there while MKWMP servers are the provider
    return ok;
}

void mkwmp_privacy_nav_sync(void) {
    int want = nextendo_provider() == NX_PLAY_MKWMP;
    if (want == g_nav_on) return;
    if (want) {
        if (!ui_nav((MkwUiNavItem){.page = "options", .id = "privacy", UI_LABEL(kEn[S_NAV]), .icon = ui_icon("shield"),
                                   .order = g_nav_order, .build = page_privacy_build}))
            return;
    } else {
        ui_remove(MKW_UI_NAV_ITEM, "options/privacy");
    }
    g_nav_on = want;
}
