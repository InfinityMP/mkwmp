// Current Lobby, Previous Races, a player and Report Abuse in the native UI (docs/native-ui/PHASE3-MOD-ONLINE.md,
// section 4.7, work package M6), over online/lobby.h, online/races.h and online/report.h:
//
//   online/lobby   Online > Current Lobby: the players of the game's lobby right now (this console's first), each
//                  with what is known of them ("You", "Suspicious behavior", "Used 3 names"); a player opens "player"
//   player         one player, by their Player ID: the names seen under it, what the cheat checks flagged, Report to
//                  the Server's Host (an MKWMP server), Copy Report (the clipboard); of the lobby, or of the saved races
//   online/races   Online > Previous Races: the last 5 races of the last 48 hours; a race opens "race"; Clear History
//   race           one saved race: when, where, its players; a player opens "player"
//   report         Report Abuse: the reason (six), details (500 characters), Send; the report that waits, Withdraw
//
// The hooks' side: in native mode rosterhook.c and achook.c hand their rosters and flags to mkwmp_lobby_roster and
// mkwmp_lobby_flag (roster_set_sink, ac_set_sink) instead of posting them to a launcher. A match roster is a race
// kept; a rename and a flag are said at once by a toast of the runtime's. The log gets counts, never an id or a name.
//
// Of mkw_ui.h's additions within version 1 these pages use the two that change what the player can do, each behind
// MKW_UI_HAS: data_dir (where races.json goes; ui/page_races.c) and clipboard_set (Copy Report; without it the mod asks
// the system, Windows only). Still the first version's ways: Clear History asks for a second press (no ask), and the
// details are two text rows of 255 bytes (no row_text2).
#ifndef MKWMP_UI_PAGE_LOBBY_H
#define MKWMP_UI_PAGE_LOBBY_H

#include "../achook.h"
#include "../online/races.h"
#include "../rosterhook.h"
#include "ui.h"

// Registers the entries "lobby" and "races" of the page "online" (in the placeholders' places: the same ids) and the
// pages "player", "race" and "report", and queues the start's pruning of the saved races on the core's worker. 1 when
// the runtime took them all.
int mkwmp_page_lobby_register(int lobby_order, int races_order);

// rosterhook.c's and achook.c's sinks in native mode (their worker threads; also what the tests call).
void mkwmp_lobby_roster(int event, const char *key, const Roster *r);
void mkwmp_lobby_flag(const AcFlagOut *flag);

// ---- between the three files (the runtime's UI thread unless said)
int mkwmp_page_races_register(int order);                         // ui/page_races.c
int mkwmp_page_report_register(void);                             // ui/page_report.c
void mkwmp_page_player_open_member(const char *handle);           // a member of the current lobby ("p3")
// The picture (a texture for MKW_UI_ICON_AVATAR) of a player of a lobby or of a saved race on Nextendo Network: the
// player's own, or a friend's, one who asked or was asked, or one met, found by the id on the game's servers (uid).
// 0 on an MKWMP server, for anyone else, or while the picture is not there: the letter disc is drawn then.
uint32_t mkwmp_player_picture(int nextendo, const char *uid, int local);
void mkwmp_page_player_open_race(const char *uid);                // a player of the saved races
void mkwmp_page_race_open(const char *race_id);
// Report Abuse with the name and the details filled in (NULL: empty): the player reads it, chooses the reason, and
// sends it or not.
void mkwmp_page_report_open(const char *name, const char *details);
// The saved races as last read, copied again only when they changed; the build that calls it with opened set, or
// past the oldest race's 48 hours, queues a fresh read.
const RaceList *mkwmp_races_shown(int opened);
// Report Abuse of the MKWMP server in use can name this player: someone else, met on that very server, by a player
// who may report there, under a name that server can know (a gamertag). On Nextendo Network, never.
int mkwmp_can_report_to_host(int nextendo, const char *server, const char *name, int local);
// 1: Report Abuse can be shown at all (PLAY goes to an MKWMP server).
int mkwmp_report_offered(void);
// The cheat checks' LOW flags are shown too (MKWMP_TRACE_EDGES=1, the launcher's Debug mode).
int mkwmp_lobby_debug(void);
// What a flag means, in plain words.
void mkwmp_cheat_line(const LobbyFlag *flag, char *out, size_t cap);

#endif
