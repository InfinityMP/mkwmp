// The current lobby without a launcher (docs/native-ui/PHASE3-MOD-ONLINE.md, section 4.7, work package M6): who is in
// the game's online lobby now, and for this online session (from the first roster to "left", the game's end or
// another network) the names each id used, so a player who renames mid-session is still the same player. A port of
// the launcher's CurrentLobby, LobbyReport and LocalApi.Shown (Mkwmp.Core/Lobby.cs, Net/LocalApi.cs).
//
// IN MEMORY ONLY. Nothing of it is written to disk, logged (but counts) or sent anywhere; the player shares it by
// copying a report (lobby_report_text). A race that starts is kept apart, by online/races.h (the last 5, 48 hours).
//
// No runtime header, no game, no UI: rosterhook.c's and achook.c's sender threads feed it in native mode (through
// ui/page_lobby.c), the tests feed it directly. Every function is safe from any thread.
#ifndef MKWMP_ONLINE_LOBBY_H
#define MKWMP_ONLINE_LOBBY_H

#include <stddef.h>
#include <stdint.h>

enum {
    LOBBY_MEMBERS_MAX = 32,     // members of one roster
    LOBBY_UID_CAP = 1025,       // an id: at most 1024 bytes
    LOBBY_NAME_CAP = 65,        // a name: at most 64 bytes
    LOBBY_KEY_CAP = 129,        // a match key: at most 128 bytes
    LOBBY_SERVER_CAP = 257,
    LOBBY_DETAIL_CAP = 161,     // a flag's detail (anticheat.h AC_DETAIL)
    LOBBY_PLAYERS_MAX = 256,    // ids remembered in one online session; the ones after are shown without older names
    LOBBY_NAMES_MAX = 64,       // names kept per id
    LOBBY_FLAGS_MAX = 32,       // flags kept per id
    LOBBY_RENAMES_MAX = 8,      // renames one roster tells in full (the count goes on)
    LOBBY_ITEM_LIGHTNING = 6,   // game::ItemSlotType 6
};

// A name a member's game showed, with when it was first seen in this online session (Unix milliseconds).
typedef struct LobbyName {
    char name[LOBBY_NAME_CAP];
    int64_t first;
} LobbyName;

// One flag of the mod's cheat checks: the rule ("I3", "S1"...), HIGH or LOW, the facts counted, the English detail.
typedef struct LobbyFlag {
    char rule[4];
    int high, item, count, limit, seconds;
    double speed, bound;
    char detail[LOBBY_DETAIL_CAP];
    int64_t at;
} LobbyFlag;

// A player of the lobby. id: a short handle for this online session ("p3"). uid: the id the server gave them (it
// stays when they rename). name: what their own game shows now ("" when it shows none).
typedef struct LobbyMember {
    char id[12];
    char uid[LOBBY_UID_CAP];
    char name[LOBBY_NAME_CAP];
    int local;                  // a player of this console
    int n_names, n_flags;
    LobbyName names[LOBBY_NAMES_MAX];   // oldest first
    LobbyFlag flags[LOBBY_FLAGS_MAX];   // oldest first
} LobbyMember;
static inline int lobby_renamed(const LobbyMember *m) { return m->n_names > 1; }
int lobby_flagged(const LobbyMember *m);                 // a HIGH flag
int lobby_flags_shown(const LobbyMember *m, int debug);  // the HIGH ones, and with debug the LOW ones too

typedef struct LobbyView {
    uint32_t rev;               // counts the changes
    int in_lobby;               // the game told a roster and has not left online since
    int nextendo;               // on Nextendo Network (else on an MKWMP server)
    char server[LOBBY_SERVER_CAP];   // "nextendo.network" / "mkw.example.net"; "" when not known
    int n;
    LobbyMember members[LOBBY_MEMBERS_MAX];   // this console's player first, then the others in the game's order
} LobbyView;

enum { LOBBY_EV_CHANGE, LOBBY_EV_MATCH, LOBBY_EV_LEFT };
typedef struct LobbyRow {
    const char *uid, *name;     // as the game has them: any bytes
    int local;
} LobbyRow;
// What a roster did: for the log (counts only) and the pages.
typedef struct LobbyOutcome {
    int changed, started, ended, match, members;
    int dropped;                // rows without a usable id
    int n_renames;              // players (not this console's) whose game now shows another name under the same id
    struct { char before[LOBBY_NAME_CAP], now[LOBBY_NAME_CAP]; } renames[LOBBY_RENAMES_MAX];
} LobbyOutcome;

// One roster from the game. LEFT has no rows. A row without an id, with control characters in it or with one over
// 1024 bytes is dropped; a name loses what could not be shown (lobby_shown) and is cut to 64 bytes; rows after the
// 32nd are ignored. out may be NULL.
void lobby_apply(int event, const LobbyRow *rows, int n, int nextendo, const char *server, LobbyOutcome *out);
// The game ended, or the player left online: the lobby and every name of the session are forgotten. 1 when there
// was one.
int lobby_end(void);

uint32_t lobby_rev(void);
// The lobby now, copied (only the members that are there are written: some 13 KB each).
void lobby_view(LobbyView *out);
// The member with that handle; 0 when they are not in the lobby (any more).
int lobby_member(const char *id, LobbyMember *out);

// A flag of the cheat checks for the member with that uid: kept with them for this online session, once per rule,
// level and race. 1 with *out (may be NULL) the member as they are now; 0 when it was not taken (nobody of the lobby
// has that id, it is this console's player, the rule is not a letter I / S / T and a digit, or that rule already
// flagged them in that race).
typedef struct LobbyFlagIn {
    const char *uid, *rule, *detail, *race;
    int high, item, count, limit, seconds;
    double speed, bound;
} LobbyFlagIn;
int lobby_flag(const LobbyFlagIn *flag, LobbyMember *out);

// ---- text
// A text another player's game wrote, as it may be kept and shown: no control characters, no line breaks, none of
// the marks that turn the reading direction around, bytes that are no UTF-8 as '?', at most cap - 1 bytes cut between
// characters, no blanks at its ends. Returns the length.
size_t lobby_shown(const char *text, char *out, size_t cap);
// 1 when uid is one the server could have given: 1 to 1024 bytes of UTF-8, no control character, not only blanks.
int lobby_uid_ok(const char *uid);
int lobby_ci_equal(const char *a, const char *b);        // ASCII case ignored

// Times are Unix milliseconds, UTC.
int64_t lobby_now_ms(void);                              // the clock in use
void lobby_time_text(int64_t ms, char out[28]);          // "2026-11-27 12:00:00 UTC"
void lobby_time_iso(int64_t ms, char out[28]);           // "2026-11-27T12:00:00.000Z"
// "2026-11-27T12:00:00[.fff][Z|+hh:mm]" (a blank for the T, no zone: UTC). 1 parsed.
int lobby_time_parse(const char *text, int64_t *ms);

// "Nextendo Network (nextendo.network)" / "MKWRecompMP server mkw.example.net": a report's own wording.
void lobby_network_text(int nextendo, const char *server, char *out, size_t cap);
// The text a player copies to report someone of their lobby: the id, every name seen under it in this online session
// with when it was first seen, the HIGH flags, the network, the mod's version. Plain English (whoever reviews it reads
// it), times in UTC. Made only when the player asks, and goes nowhere but the clipboard. Returns the length (cut at
// cap - 1).
size_t lobby_report_text(const LobbyView *lobby, const LobbyMember *player, const char *version, int64_t now, char *out,
                         size_t cap);
// The same in one short line, for a details box of max_chars characters: the id, then the names, then the HIGH flags.
size_t lobby_report_brief(const LobbyMember *player, int max_chars, char *out, size_t cap);
// out cut to at most max_chars characters (UTF-8, never inside one). Returns the length in bytes.
size_t lobby_cut_chars(char *out, int max_chars);

// ---- for tests
void lobby_set_clock(int64_t (*now_ms)(void));           // NULL: the system's
int lobby_known(void);                                   // ids remembered in this online session

#endif
