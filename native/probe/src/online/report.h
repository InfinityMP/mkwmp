// Report Abuse without a launcher (docs/native-ui/PHASE3-MOD-ONLINE.md, section 4.7, work package M6): a player
// reported to the host of the MKWMP server in use (who, one of six reasons, optional details of at most 500
// characters), the one report that waits for review, and taking it back. A port of the launcher's report calls
// (Launcher.Profile.cs RefreshReportAsync, SendReportAsync, WithdrawReportAsync) over seatapi_report_*.
//
// The presence is the friends service's (friendsvc_presence): the report routes take the same bearer, and a second
// sign-in would be a second presence of the profile. Each action runs on the online core's worker, one at a time; a
// build only copies report_view and queues what the player asked for. Nothing is stored on this device.
#ifndef MKWMP_ONLINE_REPORT_H
#define MKWMP_ONLINE_REPORT_H

#include "../seatapi.h"

#include <stddef.h>
#include <stdint.h>

enum { REPORT_REASONS = 6 };
extern const char *const kReportReasons[REPORT_REASONS];   // the server's codes, in the order the page lists them

// What the page says in its one message line: how the last action ended.
typedef enum ReportNote {
    REPORT_NOTE_NONE,
    REPORT_SENT,                // "Report about {name} sent. The server's host will review it."
    REPORT_WITHDRAWN,

    REPORT_E_FIRST = 32,
    REPORT_E_UNREACHABLE = REPORT_E_FIRST,   // no answer, a server in trouble, or no sign-in yet
    REPORT_E_ACTIVE,            // REPORT_ACTIVE: one report waits already
    REPORT_E_UNKNOWN,           // REPORT_UNKNOWN: nobody has that name on this server
    REPORT_E_SELF,              // REPORT_SELF
    REPORT_E_INVALID,           // REPORT_INVALID, or a name / reason the mod itself does not take
    REPORT_E_NOT_FOUND,         // REPORT_NOT_FOUND: there was nothing to withdraw
    REPORT_E_RATE_LIMITED,      // 429: note_seconds
    REPORT_E_PRIVACY,           // PRIVACY_REQUIRED
    REPORT_E_REFUSED,           // another refusal: note_detail has the server's own words
} ReportNote;
static inline int report_note_failed(int note) { return note >= REPORT_E_FIRST; }

enum { REPORT_GET = 1, REPORT_SEND, REPORT_WITHDRAW };
// The note an answer means. Pure.
ReportNote report_note_of(int action, const SeatApiResult *r);

typedef struct ReportView {
    uint32_t rev;               // counts the changes
    int loaded;                 // 0: not asked yet; 1: the server said whether a report waits; -1: it could not be asked
    int busy;                   // REPORT_* queued or running; 0: none
    int has_open;               // a report waits for review
    SeatApiReport open;
    int kinds;                  // SEATAPI_KIND_* the server takes a `kind` for (0: an older server, none is sent)
    int note;                   // ReportNote
    int note_seconds;           // REPORT_E_RATE_LIMITED
    char note_name[SEATAPI_NAME_MAX + 1];
    char note_detail[200];      // REPORT_E_REFUSED
} ReportView;

void report_view(ReportView *out);   // any thread; waits for nothing but a copy
// Each: 1 queued on the core's worker; 0 when another action runs, the core does not, or (send) the name or the
// reason is not one the server takes. How it ended is the view's note.
int report_refresh(void);            // asks the server for this profile's open report (and the kinds it takes)
// details may be NULL or "": cut at 500 characters. kind: "voice", "camera" or NULL; sent only when the server's
// status lists it.
int report_send(const char *name, const char *reason, const char *details, const char *kind);
int report_withdraw(void);
void report_note_clear(void);
// What is known is forgotten (another account, a test).
void report_reset(void);

#endif
