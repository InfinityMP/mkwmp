// "Previous Races" without a launcher (docs/native-ui/PHASE3-MOD-ONLINE.md, section 4.7, work package M6): who was in
// each of the player's last online races, by the id the server gave them, next to the name their game showed and
// every name that id showed in that online session. A port of the launcher's RaceHistory and RaceReport
// (Mkwmp.Core/RaceHistory.cs).
//
// THE USER'S RULE: ONLY THE LAST 5 RACES, EACH FOR 48 HOURS. One file, races/races.json in the mod's data folder (the
// launcher's own format, {"v":2,"races":[...]}), held to that rule when a race is written (races_record), at start
// (races_prune) and whenever it is read (races_read); a page that shows it reads again when the oldest race is due.
//
// LOCAL ONLY. Nothing of it is in a log line (counts only), a crash record or anything sent to a server
// (races_is_private): the player shares it by copying a report (races_report_text).
//
// The file is read and written by the caller's thread (the online core's worker, the roster's sender: never a build);
// a page's build copies what was last read (races_cached). Every function is safe from any thread.
#ifndef MKWMP_ONLINE_RACES_H
#define MKWMP_ONLINE_RACES_H

#include "lobby.h"

#include <stddef.h>
#include <stdint.h>

enum {
    RACES_MAX = 5,                           // the races kept: the newest ones
    RACES_PLAYERS_MAX = LOBBY_MEMBERS_MAX,   // players kept per race: a roster's own cap
    RACES_NAMES_MAX = LOBBY_NAMES_MAX,       // names kept per player of a race
    RACES_ID_CAP = 24,                       // "r" and up to 19 digits
    RACES_HISTORY_NAMES = 128,               // names of one id across the stored races
    RACES_FILE_MAX = 4 * 1024 * 1024,        // a larger file is not ours (the caps keep one far below)
};
#define RACES_KEEP_MS (48ll * 3600 * 1000)   // how long a race is kept after it started
#define RACES_AHEAD_MS (10ll * 60 * 1000)    // a race "in the future" by more than this is not one of ours
#define RACES_FOLDER "races"
#define RACES_FILE "races.json"

// A player of a previous race. name: what their game showed when the race started ("" when it showed none). names:
// every name seen under this id in that online session up to the race, oldest first.
typedef struct RacePlayer {
    char uid[LOBBY_UID_CAP];
    char name[LOBBY_NAME_CAP];
    int local;
    int n_names;
    LobbyName names[RACES_NAMES_MAX];
} RacePlayer;

// One race the player raced online (a match roster of the game). id names it on this device only.
typedef struct Race {
    char id[RACES_ID_CAP];
    int64_t time;                    // when it started; it is deleted RACES_KEEP_MS later
    int nextendo;
    char server[LOBBY_SERVER_CAP];
    char key[LOBBY_KEY_CAP];         // the referee's key of the match ("" when the game gave none)
    int n;
    RacePlayer players[RACES_PLAYERS_MAX];   // this console's player first
} Race;
int race_renamed(const Race *r);     // how many players used more than one name

typedef struct RaceList {
    uint32_t rev;                    // races_cached: counts the changes of what was last read
    int loaded;                      // races_cached: the file was read at least once
    int n;
    Race races[RACES_MAX];           // newest first
} RaceList;

// What a race did to the history: for the log (counts only).
typedef struct RaceOutcome {
    int saved;          // a race was written (or the same match updated)
    int players;
    int dropped;        // stored races that went: older than 48 hours, or beyond the last 5
    int save_failed;    // 1 the first time the file could not be written (then 0 until a write works again)
} RaceOutcome;
// A race started (a match roster, already applied to the current lobby): who is in lobby now is who raced. The same
// match said twice (its key, on the same network and server) is one race. Never fails loudly.
void races_record(const LobbyView *lobby, const char *key, RaceOutcome *out);

// The stored races, newest first, held to the rule now: a race that turned 48 hours old, or one beyond the last 5, is
// deleted from the file as it is read; a file that is not one is deleted. out may be NULL (only the copy races_cached
// gives is refreshed). *dropped (may be NULL): how many went. Returns how many are stored.
int races_read(RaceList *out, int *dropped);

// At start: the same rule, and the file brought over from the folder used before (races_set_folder's old) when the
// folder in use has none.
typedef struct RacePrune {
    int kept, dropped;
    int files;          // files moved or deleted
} RacePrune;
void races_prune(RacePrune *out);
// "Clear History": every stored race goes. The number deleted.
int races_clear(void);

// What was last read or written in this process, for a build (only the races and players that are there are
// written). rev counts its changes.
uint32_t races_rev(void);
void races_cached(RaceList *out);
// When the oldest race of that copy is due (Unix ms); 0 when there is none. Past it, read again.
int64_t races_next_due(void);
// One race copied over another: only its players and names in use.
void race_copy(Race *to, const Race *from);

// Everything kept about one id: every name across the stored races (oldest first) and those races, newest first.
typedef struct RaceName {
    char name[LOBBY_NAME_CAP];
    int64_t first, last;
} RaceName;
typedef struct RacePlayerHistory {
    char uid[LOBBY_UID_CAP];
    int local;
    int n_names, n_sightings;
    RaceName names[RACES_HISTORY_NAMES];
    struct { int race, player; } sightings[RACES_MAX];   // indexes into the list it was made from
} RacePlayerHistory;
// 0 when the id is in none of the races.
int races_player(const RaceList *races, const char *uid, RacePlayerHistory *out);

// The text a player copies to report someone (Previous Races > a player): the id, every name with its times, the
// races they were in, the network, the mod's version. Plain English, times in UTC. Returns the length.
size_t races_report_text(const RaceList *races, const RacePlayerHistory *player, const char *version, char *out, size_t cap);
// The same in one short line, for a details box of max_chars characters.
size_t races_report_brief(const RacePlayerHistory *player, int max_chars, char *out, size_t cap);

// A file in a "races" folder, or a file of the history wherever it lies: never copied into a report or a bundle.
int races_is_private(const char *path);

// ---- where the file is
// The folder in use and the one used before it ("" when there is none). Default: MKWMP_DATA_DIR/races when that is
// set; else <the runtime's folder for this mod's files of the player>/races when races_set_data_source's function
// gives one (mkw_ui.h MkwUiApi.data_dir), with <the user's data folder>/mkwmp/races as the one used before; else the
// latter alone. 1 when there is a folder.
int races_folder(char *dir, size_t cap, char *old, size_t old_cap);
// The runtime's folder for the mod's files (ui/ui.c mkwmp_ui_data_dir): fn fills out and returns 1, or returns 0.
void races_set_data_source(int (*fn)(char *out, size_t cap));

// ---- for tests
void races_set_folder(const char *dir, const char *old);   // NULL, NULL: the default
void races_set_clock(int64_t (*now_ms)(void));             // NULL: the lobby's (lobby_now_ms)
void races_forget(void);                                   // what was last read is forgotten (as a new process)

#endif
