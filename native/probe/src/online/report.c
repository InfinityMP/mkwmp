// Report Abuse: see report.h.
#include "report.h"

#include "../plat.h"
#include "core.h"
#include "friendsvc.h"
#include "lobby.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const kReportReasons[REPORT_REASONS] = {SEATAPI_REPORT_REASONS};

static PlatLock g_lock = PLAT_LOCK_INIT;
static ReportView g_view;
static char g_of[300 + SEATAPI_NAME_MAX + 2];   // the server and the name the view is of
static struct {
    char name[SEATAPI_NAME_MAX + 1], reason[16], kind[8];
    char details[4 * SEATAPI_REPORT_DETAILS_MAX + 1];
} g_job;   // what the queued action is about (g_lock)

static int ok_status(int status) { return status >= 200 && status < 300; }

ReportNote report_note_of(int action, const SeatApiResult *r) {
    if (ok_status(r->status)) return action == REPORT_SEND ? REPORT_SENT : action == REPORT_WITHDRAW ? REPORT_WITHDRAWN : REPORT_NOTE_NONE;
    static const struct { const char *code; ReportNote note; } kCodes[] = {
        {"RATE_LIMITED", REPORT_E_RATE_LIMITED},  {"REPORT_ACTIVE", REPORT_E_ACTIVE},     {"REPORT_UNKNOWN", REPORT_E_UNKNOWN},
        {"REPORT_SELF", REPORT_E_SELF},           {"REPORT_INVALID", REPORT_E_INVALID},   {"REPORT_NOT_FOUND", REPORT_E_NOT_FOUND},
        {"PRIVACY_REQUIRED", REPORT_E_PRIVACY},   {"PRESENCE_NOT_FOUND", REPORT_E_UNREACHABLE},
    };
    if (r->status == 429) return REPORT_E_RATE_LIMITED;
    for (size_t i = 0; i < sizeof kCodes / sizeof kCodes[0]; i++)
        if (!strcmp(r->code, kCodes[i].code)) return kCodes[i].note;
    if (r->status <= 0 || r->status >= 500 || r->status == 401) return REPORT_E_UNREACHABLE;
    return REPORT_E_REFUSED;
}

void report_view(ReportView *out) {
    plat_lock_shared(&g_lock);
    *out = g_view;
    plat_unlock_shared(&g_lock);
}

void report_note_clear(void) {
    plat_lock(&g_lock);
    if (g_view.note) g_view.note = 0, g_view.rev++;
    plat_unlock(&g_lock);
}

void report_reset(void) {
    plat_lock(&g_lock);
    uint32_t rev = g_view.rev + 1;
    memset(&g_view, 0, sizeof g_view);
    g_view.rev = rev;
    g_of[0] = 0;
    plat_unlock(&g_lock);
}

static void job(void *arg) {
    int action = (int)(uintptr_t)arg, has = 0, known = 0, kinds = -1;
    char base[300] = "", token[160] = "", of[sizeof g_of], name[SEATAPI_NAME_MAX + 1], reason[16], kind[8];
    static char details[sizeof g_job.details];   // the worker's
    OnlineSnapshot s;
    SeatApiReport report = {0};
    SeatApiResult r = {0};   // no sign-in yet: "can't reach the server right now"
    online_core_snapshot(&s);
    plat_lock_shared(&g_lock);
    memcpy(name, g_job.name, sizeof name), memcpy(reason, g_job.reason, sizeof reason), memcpy(kind, g_job.kind, sizeof kind);
    memcpy(details, g_job.details, sizeof details);
    int listed = g_view.kinds;
    plat_unlock_shared(&g_lock);
    if (friendsvc_presence(base, sizeof base, token, sizeof token)) {
        if (action == REPORT_GET) {
            SeatApiStatus status;
            if (seatapi_status(s.server, &status).status == 200) {   // the game server says the kinds
                kinds = status.report_kinds;
                free(status.lobby_ca);
            }
            r = seatapi_report_get(base, token, &report, &has);
            known = r.status == 200;
        } else if (action == REPORT_SEND) {
            const char *as = !strcmp(kind, "camera") ? (listed & SEATAPI_KIND_CAMERA ? kind : NULL)
                           : !strcmp(kind, "voice") ? (listed & SEATAPI_KIND_VOICE ? kind : NULL) : NULL;
            r = seatapi_report_file(base, token, name, reason, details, as, &report);
            known = has = ok_status(r.status);
        } else {
            r = seatapi_report_withdraw(base, token);
            known = ok_status(r.status) || !strcmp(r.code, "REPORT_NOT_FOUND");   // either way none waits
        }
        if (r.status == 401) friendsvc_presence_lapsed(token);
    }
    ReportNote note = report_note_of(action, &r);
    snprintf(of, sizeof of, "%s|%s", base, s.name);
    plat_lock(&g_lock);
    if (base[0] && strcmp(g_of, of)) {   // another account than the one last asked about: nothing of it is known
        g_view.loaded = g_view.has_open = 0;
        memcpy(g_of, of, sizeof of);
    }
    g_view.busy = 0;
    if (kinds >= 0) g_view.kinds = kinds;
    if (known) {
        g_view.loaded = 1, g_view.has_open = has;
        if (has) g_view.open = report;
    } else if (g_view.loaded != 1) {
        g_view.loaded = -1;
    }
    g_view.note = note, g_view.note_seconds = r.retry_after;
    snprintf(g_view.note_name, sizeof g_view.note_name, "%s", action == REPORT_SEND ? name : "");
    snprintf(g_view.note_detail, sizeof g_view.note_detail, "%s", r.message[0] ? r.message : r.code);
    g_view.rev++;
    plat_unlock(&g_lock);
    if (report_note_failed(note) && note != REPORT_E_UNREACHABLE)
        online_core_log("report: the server refused: %d %s", r.status, r.code);   // never who
    else if (action != REPORT_GET && !report_note_failed(note))
        online_core_log(action == REPORT_SEND ? "report: a report was sent to the server's host" : "report: the report was withdrawn");
    online_core_edit(NULL, NULL);   // the page shows it: built again
}

static int queue(int action, const char *name, const char *reason, const char *details, const char *kind) {
    plat_lock(&g_lock);
    int ok = !g_view.busy;
    if (ok) {
        memset(&g_job, 0, sizeof g_job);
        snprintf(g_job.name, sizeof g_job.name, "%s", name ? name : "");
        snprintf(g_job.reason, sizeof g_job.reason, "%s", reason ? reason : "");
        snprintf(g_job.kind, sizeof g_job.kind, "%s", kind ? kind : "");
        snprintf(g_job.details, sizeof g_job.details, "%s", details ? details : "");
        lobby_cut_chars(g_job.details, SEATAPI_REPORT_DETAILS_MAX);
        g_view.busy = action, g_view.rev++;
        if (action != REPORT_GET) g_view.note = 0;
    }
    plat_unlock(&g_lock);
    if (ok && !online_core_post(job, (void *)(uintptr_t)action)) {
        plat_lock(&g_lock);
        g_view.busy = 0, g_view.rev++;
        plat_unlock(&g_lock);
        ok = 0;
    }
    return ok;
}

int report_refresh(void) { return queue(REPORT_GET, NULL, NULL, NULL, NULL); }
int report_withdraw(void) { return queue(REPORT_WITHDRAW, NULL, NULL, NULL, NULL); }

int report_send(const char *name, const char *reason, const char *details, const char *kind) {
    int known = 0;
    for (int i = 0; i < REPORT_REASONS; i++) known |= reason && !strcmp(reason, kReportReasons[i]);
    if (!known || !seatapi_name_ok(name ? name : "")) return 0;
    return queue(REPORT_SEND, name, reason, details, kind);
}
