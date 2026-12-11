// The page "report" (Report Abuse): see page_lobby.h. A player reported to the host of the MKWMP server in use: who,
// one of six reasons, optional details (500 characters; a text row holds 255 bytes, so two rows). One report waits
// for review at a time: while one does, the page shows it and offers to withdraw it. Current Lobby and Previous Races
// open it with the name and, as the details, the player's id and the names they used; the player reads it, chooses the
// reason, and sends it or not. On Nextendo Network there is no such report: a player's page copies one for its staff.
#include "page_lobby.h"
#include "page_profile.h"

#include "../online/account.h"
#include "../online/core.h"
#include "../online/nextendo_auth.h"
#include "../online/report.h"

#include <stdio.h>
#include <string.h>

enum { DETAILS_ROW = 256 };   // MkwUiBuilder.row_text's largest buffer

// English, one table for the page (the menu language comes from strings.h).
static const struct {
    const char *title, *nextendo, *gate, *checking, *cant_check, *retry, *open_title, *waiting, *one, *withdraw, *to, *name,
        *name_hint, *what, *about, *details, *details_hint, *more, *more_hint, *send, *caption, *name_rule, *self, *asking;
    const char *reason[REPORT_REASONS], *kind[2];
    const char *note[3];      // REPORT_SENT, REPORT_WITHDRAWN by ReportNote
    const char *error[9];     // from REPORT_E_FIRST
} kReportEn = {
    .title = K("report.title", "Report Abuse"),
    .nextendo = K("report.nextendo", "On Nextendo Network a report goes to Nextendo's staff: open a player in Current Lobby or Previous Races and "
                "use Copy Report."),
    .gate = K("report.gate", "Register your gamertag and accept the server's privacy policy to report a player (Mods > MKWRecompMP > Options > Profile)."),
    .checking = K("report.checking", "Checking..."),
    .cant_check = K("report.cant_check", "Can't check right now."),
    .retry = K("report.retry", "Try Again"),
    .open_title = K("report.open_title", "A report is waiting"),
    .waiting = K("report.waiting", "Your report about %s (%s) is waiting for the host's review."),
    .one = K("report.one", "You can have one report waiting at a time."),
    .withdraw = K("report.withdraw", "Withdraw"),
    .to = K("report.to", "The report goes to the host of %s."),
    .name = K("report.name", "Player"),
    .name_hint = K("report.name_hint", "Their gamertag"),
    .what = K("report.what", "What Happened"),
    .about = K("report.about", "About"),
    .details = K("report.details", "Details"),
    .details_hint = K("report.details_hint", "Optional: when, in which lobby, what was said"),
    .more = K("report.more", "More Details"),
    .more_hint = K("report.more_hint", "Optional: up to 500 characters in all"),
    .send = K("report.send", "Send Report"),
    .caption = K("report.caption", "The server's host reviews reports. Filing false reports can get you blocked."),
    .name_rule = K("report.name_rule", "A gamertag is 3-16 letters, digits, - or _ (no spaces)."),
    .self = K("report.self", "That is your own gamertag."),
    .asking = K("report.asking", "Asking the server..."),
    .reason = {K("report.reason.0", "Harassment or bullying"), K("report.reason.1", "Hate speech or slurs"), K("report.reason.2", "Sexual content"), K("report.reason.3", "Threats or doxxing"), K("report.reason.4", "Loud noise, music or spam"),
               K("report.reason.5", "Something else")},
    .kind = {K("report.kind.0", "Voice chat"), K("report.kind.1", "Camera")},
    .note = {"", K("report.note.1", "Report about %s sent. The server's host will review it."), K("report.note.2", "Report withdrawn.")},
    .error = {K("report.error.0", "Can't reach the server right now."), K("report.error.1", "You already have a report waiting."), K("report.error.2", "Nobody has that gamertag on this server."),
              K("report.error.3", "You cannot report yourself."), K("report.error.4", "The server did not take this report. Check the gamertag."), K("report.error.5", "There is no report to withdraw."),
              K("report.error.6", "Too many reports today. Wait %d min, then try again."),
              K("report.error.7", "Accept the server's privacy policy first (Mods > MKWRecompMP > Options > Privacy)."), K("report.error.8", "The server refused: %s")},
};
MKWMP_STR_TABLE(kReport, kReportEn)
#define kReport (*kReport_get_())

enum { LOCAL_NONE, LOCAL_NAME_RULE, LOCAL_SELF };
static struct {
    char name[SEATAPI_NAME_MAX + 1];
    int reason, kind, local;
    char details[DETAILS_ROW], more[DETAILS_ROW];
    int filled;   // opened with a name and details: the next "opened" build keeps them
} P;   // the runtime's UI thread

// text over the two rows, cut between characters.
static void details_split(const char *text) {
    size_t n = strlen(text), at = n < DETAILS_ROW ? n : DETAILS_ROW - 1;
    while (at > 0 && at < n && ((unsigned char)text[at] & 0xc0) == 0x80) at--;
    memcpy(P.details, text, at);
    P.details[at] = 0;
    snprintf(P.more, sizeof P.more, "%s", text + at);
    lobby_cut_chars(P.more, 0x7fffffff);
}

void mkwmp_page_report_open(const char *name, const char *details) {
    memset(&P, 0, sizeof P);
    if (name && seatapi_name_ok(name)) snprintf(P.name, sizeof P.name, "%s", name);
    if (details) {
        char cut[4 * SEATAPI_REPORT_DETAILS_MAX + 1];
        snprintf(cut, sizeof cut, "%s", details);
        lobby_cut_chars(cut, SEATAPI_REPORT_DETAILS_MAX);
        details_split(cut);
    }
    P.filled = 1;
    report_note_clear();
    ui_open("report");
}

static const char *reason_label(const char *code) {
    for (int i = 0; i < REPORT_REASONS; i++)
        if (!strcmp(kReportReasons[i], code)) return kReport.reason[i];
    return code;
}

static void note_text(const ReportView *v, char *out, size_t cap) {
    out[0] = 0;
    if (v->note == REPORT_SENT) snprintf(out, cap, kReport.note[1], v->note_name);
    else if (v->note == REPORT_WITHDRAWN) snprintf(out, cap, "%s", kReport.note[2]);
    else if (v->note == REPORT_E_RATE_LIMITED) snprintf(out, cap, kReport.error[v->note - REPORT_E_FIRST], (v->note_seconds + 59) / 60 > 0 ? (v->note_seconds + 59) / 60 : 1);
    else if (v->note == REPORT_E_REFUSED) snprintf(out, cap, kReport.error[v->note - REPORT_E_FIRST], v->note_detail);
    else if (v->note >= REPORT_E_FIRST && v->note < REPORT_E_REFUSED) snprintf(out, cap, "%s", kReport.error[v->note - REPORT_E_FIRST]);
}

static void build_report(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    NxView nx;
    OnlineSnapshot s;
    ReportView v;
    char line[400], note[400], host[300];
    nextendo_view(&nx);
    online_core_snapshot(&s);
    b->section(b, kReport.title);
    if (!nx.loaded || !s.account_read) {
        b->busy(b, kReport.checking);
        return;
    }
    if (nx.play_on != NX_PLAY_MKWMP) {
        b->text(b, MKW_UI_TONE_NORMAL, kReport.nextendo);
        return;
    }
    if (!s.server[0] || !s.name[0] || !s.has_pin || !s.consent) {   // registered and the policy accepted: the server may be asked
        b->text(b, MKW_UI_TONE_WARN, kReport.gate);
        return;
    }
    if (b->opened) {
        if (!P.filled) memset(&P, 0, sizeof P), report_note_clear();
        P.filled = 0;
        report_refresh();
    }
    report_view(&v);
    note_text(&v, note, sizeof note);
    if (v.loaded != 1) {
        if (v.busy || !v.loaded) b->busy(b, kReport.checking);
        else {
            b->text(b, MKW_UI_TONE_ERROR, note[0] ? note : kReport.cant_check);
            if (b->button(b, "rp.retry", kReport.retry, MKW_UI_BUTTON_NORMAL)) report_refresh();
        }
        return;
    }
    if (v.has_open) {   // one waits: shown, and it can be taken back
        MkwUiIcon icon = ui_icon("shield");
        char text[300];
        snprintf(text, sizeof text, kReport.waiting, v.open.reported, reason_label(v.open.reason));
        b->card(b, "rp.open", kReport.open_title, text, &icon, MKW_UI_TONE_INFO);
        b->text(b, MKW_UI_TONE_DIM, kReport.one);
        if (v.busy) b->disabled(b, 1);
        if (b->button(b, "rp.withdraw", kReport.withdraw, MKW_UI_BUTTON_DANGER) && !v.busy) report_withdraw();
        if (v.busy) b->disabled(b, 0);
        if (v.busy) b->busy(b, kReport.asking);
        else if (note[0]) b->text(b, report_note_failed(v.note) ? MKW_UI_TONE_ERROR : MKW_UI_TONE_OK, note);
        return;
    }
    mkwmp_account_where(&s, host, sizeof host);   // reports are filed where the accounts are
    snprintf(line, sizeof line, kReport.to, host);
    b->text(b, MKW_UI_TONE_DIM, line);
    if (b->row_text(b, "rp.name", kReport.name, kReport.name_hint, P.name, sizeof P.name, 0)) {
        size_t k = 0;
        for (size_t i = 0; P.name[i]; i++)
            if (P.name[i] != ' ' && P.name[i] != '\t') P.name[k++] = P.name[i];   // a gamertag has no spaces
        P.name[k] = 0;
        P.local = LOCAL_NONE;
    }
    if (P.reason < 0 || P.reason >= REPORT_REASONS) P.reason = 0;
    b->row_choice(b, "rp.reason", kReport.what, NULL, kReport.reason, REPORT_REASONS, &P.reason);
    int camera = (v.kinds & SEATAPI_KIND_CAMERA) != 0, voice = (v.kinds & SEATAPI_KIND_VOICE) != 0;
    if (camera && voice) {   // the server tells the two apart: which one it was
        if (P.kind < 0 || P.kind > 1) P.kind = 0;
        b->row_choice(b, "rp.kind", kReport.about, NULL, kReport.kind, 2, &P.kind);
    }
    b->row_text(b, "rp.details", kReport.details, kReport.details_hint, P.details, sizeof P.details, 0);
    b->row_text(b, "rp.more", kReport.more, kReport.more_hint, P.more, sizeof P.more, 0);
    if (v.busy) b->disabled(b, 1);
    if (b->button(b, "rp.send", kReport.send, MKW_UI_BUTTON_PRIMARY) && !v.busy) {
        char details[2 * DETAILS_ROW + 2];
        snprintf(details, sizeof details, "%s%s%s", P.details, P.details[0] && P.more[0] ? " " : "", P.more);
        if (!seatapi_name_ok(P.name)) P.local = LOCAL_NAME_RULE, report_note_clear();
        else if (lobby_ci_equal(P.name, s.name)) P.local = LOCAL_SELF, report_note_clear();
        else {
            const char *kind = camera && voice ? (P.kind == 1 ? "camera" : "voice") : camera ? "camera" : voice ? "voice" : NULL;
            P.local = LOCAL_NONE;
            if (report_send(P.name, kReportReasons[P.reason], details, kind)) {   // the form is empty again
                int reason = P.reason;
                memset(&P, 0, sizeof P);
                P.reason = reason;
            }
        }
        ui_invalidate();
    }
    if (v.busy) b->disabled(b, 0);
    // exactly one message line
    if (v.busy) b->busy(b, kReport.asking);
    else if (P.local == LOCAL_NAME_RULE) b->text(b, MKW_UI_TONE_ERROR, kReport.name_rule);
    else if (P.local == LOCAL_SELF) b->text(b, MKW_UI_TONE_ERROR, kReport.self);
    else if (note[0]) b->text(b, report_note_failed(v.note) ? MKW_UI_TONE_ERROR : MKW_UI_TONE_OK, note);
    else b->text(b, MKW_UI_TONE_DIM, kReport.caption);
}

int mkwmp_page_report_register(void) {
    memset(&P, 0, sizeof P);
    report_reset();
    return ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "report", UI_TITLE(kReportEn.title), .build = build_report});
}
