// The current lobby, Previous Races and Report Abuse in the native UI (work package M6 of
// docs/native-ui/PHASE3-MOD-ONLINE.md): online/lobby.c, online/races.c, online/report.c and their pages
// (ui/page_lobby.c, ui/page_races.c, ui/page_report.c) against the fake "ui" extension (fake_ui.h) and a fake seat
// server on 127.0.0.1 (tests/fake_seat.py: its address is the first argument, an empty folder the second).
//
//   python native/probe/build_plugin.py --test-ui        (also part of --test on Linux)
//
//   - the lobby: a port of the launcher's CurrentLobby tests (who is in it now, a rename within the session, "left",
//     another network, the caps of a roster, the cheat checks' flags once per rule and race, the report's text);
//   - the saved races: a port of the launcher's RaceHistory tests with an injected clock (a race per match, only the
//     last 5, gone at 48 hours on write, at start and on read, a file that is not one, what is wrong in a file, a
//     file the launcher wrote (v2), a file that cannot be written, the folder used before);
//   - the pages: Online > Current Lobby, a player, Online > Previous Races, a race, Report Abuse (send, the one that
//     waits, withdraw, the server's refusals), fed as rosterhook.c and achook.c feed them in native mode.
// Nothing here talks to a real server, and every file is under the folder given.
#undef NDEBUG
#include "../src/plat_http.h"
#include "fake_ui.h"

#include "../src/online/core.h"
#include "../src/online/friendsvc.h"
#include "../src/online/lobby.h"
#include "../src/online/nextendo_auth.h"
#include "../src/online/races.h"
#include "../src/online/report.h"
#include "../src/plat.h"
#include "../src/ui/page_lobby.h"
#include "../src/ui/ui.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif
#define MIN 60000ll
#define HOUR (60 * MIN)
#define DOT " \xC2\xB7 "

static const char Ana[] = "0a1b2c3d-1111-5222-8333-444455556666";
static const char Cheat[] = "9f8e7d6c-aaaa-5bbb-8ccc-ddddeeeeffff";
static const char Rin[] = "77777777-2222-5333-8444-555566667777";

static char g_text[65536], g_root[600];
static const char *g_server;
static int64_t g_now;
static int64_t test_clock(void) { return g_now; }

static LobbyView LV;
static LobbyMember M;
static RaceList RL;
static RacePlayerHistory H;

#define HAS(needle)                                                                                    \
    do {                                                                                               \
        if (!strstr(g_text, (needle))) {                                                               \
            fprintf(stderr, "%s:%d: no\n%s\nin\n%s\n", __FILE__, __LINE__, (needle), g_text);           \
            assert(!"the text is not there");                                                          \
        }                                                                                              \
    } while (0)
#define EXPECT_TEXT(got, want)                                                                 \
    do {                                                                                       \
        if (strcmp((got), (want))) {                                                           \
            fprintf(stderr, "%s:%d: got\n%s\nwanted\n%s\n", __FILE__, __LINE__, (got), (want)); \
            assert(!"the text differs");                                                       \
        }                                                                                      \
    } while (0)
#define WAIT(cond)                                                                                       \
    do {                                                                                                 \
        uint64_t until_ = plat_ms() + 20000;                                                             \
        while (!(cond)) {                                                                                \
            if (plat_ms() > until_) {                                                                    \
                fprintf(stderr, "%s:%d: waited for %s\n%s\n", __FILE__, __LINE__, #cond, g_text);        \
                assert(!"waited too long");                                                              \
            }                                                                                            \
            plat_sleep_ms(2);                                                                            \
        }                                                                                                \
    } while (0)

#define APPLY(event, net, ...) \
    apply_((event), net, (LobbyRow[]){__VA_ARGS__}, (int)(sizeof((LobbyRow[]){__VA_ARGS__}) / sizeof(LobbyRow)))
static LobbyOutcome apply_(int event, int nextendo, const char *server, const LobbyRow *rows, int n) {
    LobbyOutcome o;
    lobby_apply(event, rows, n, nextendo, server, &o);
    return o;
}
#define NX 1, "nextendo.network"
#define MK 0, "mkw.example.net"
#define MK_CASE 0, "MKW.example.NET"
static LobbyOutcome left(int nextendo, const char *server) { return apply_(LOBBY_EV_LEFT, nextendo, server, NULL, 0); }
static const LobbyMember *member(const char *id) { return lobby_member(id, &M) ? &M : NULL; }

// ---- text, ids, times
static void test_text(void) {
    char out[80];
    int64_t t;
    assert(lobby_shown("  Ana \t", out, sizeof out) == 3 && !strcmp(out, "Ana"));
    assert(lobby_shown("A\xE2\x80\xAE" "B\nC\x7f", out, sizeof out) == 3 && !strcmp(out, "ABC"));   // U+202E, a line break, DEL
    assert(lobby_shown("a\xff" "b", out, sizeof out) == 3 && !strcmp(out, "a?b"));               // not UTF-8
    assert(lobby_shown("\xC3\xA9\xC3\xA9\xC3\xA9", out, 6) == 4 && !strcmp(out, "\xC3\xA9\xC3\xA9"));   // cut between characters
    assert(lobby_shown(NULL, out, sizeof out) == 0 && !out[0]);
    assert(lobby_uid_ok(Ana) && !lobby_uid_ok("") && !lobby_uid_ok("   ") && !lobby_uid_ok("a\nb") && !lobby_uid_ok("a\xff"));
    static char big[1100];
    memset(big, 'x', 1024);
    assert(lobby_uid_ok(big));
    big[1024] = 'x';
    assert(!lobby_uid_ok(big));
    assert(lobby_ci_equal("MKW.Example.net", "mkw.example.NET") && !lobby_ci_equal("a", "ab"));

    assert(lobby_time_parse("2026-11-27T12:00:00Z", &t) && t == 1795780800000ll);
    lobby_time_text(t, out);
    assert(!strcmp(out, "2026-11-27 12:00:00 UTC"));
    lobby_time_iso(t + 7, out);
    assert(!strcmp(out, "2026-11-27T12:00:00.007Z"));
    int64_t u;
    assert(lobby_time_parse("2026-11-27T12:00:00.0070000+00:00", &u) && u == t + 7);   // as the launcher's tests stamp
    assert(lobby_time_parse("2026-11-27T14:30:00+02:30", &u) && u == t);
    assert(lobby_time_parse("2026-11-27 12:00", &u) && u == t);
    assert(lobby_time_parse("2024-02-29T00:00:00Z", &u) && !lobby_time_parse("2026-02-29T00:00:00Z", &u));
    assert(!lobby_time_parse("x", &u) && !lobby_time_parse("", &u) && !lobby_time_parse("2026-13-01T00:00:00Z", &u) &&
           !lobby_time_parse("2026-11-27T12:00:00Zjunk", &u));
    snprintf(out, sizeof out, "a\xC3\xA9" "b");
    assert(lobby_cut_chars(out, 2) == 3 && !strcmp(out, "a\xC3\xA9"));
    printf("text: what is shown of a name, an id's rule, times in UTC\n");
}

// ---- the lobby (the launcher's LobbyAndInGameTests)
static void test_lobby(void) {
    lobby_end();
    assert(!left(NX).changed);                          // nothing to leave
    assert(!apply_(LOBBY_EV_CHANGE, NX, NULL, 0).changed);   // nobody with an id: no lobby yet
    lobby_view(&LV);
    assert(!LV.in_lobby && LV.n == 0);

    int64_t started = g_now;
    LobbyOutcome first = APPLY(LOBBY_EV_CHANGE, NX, {Ana, "Ana", 1}, {Cheat, "Turbo", 0});
    assert(first.changed && first.started && !first.ended && !first.match && first.members == 2);
    lobby_view(&LV);
    assert(LV.in_lobby && LV.nextendo && !strcmp(LV.server, "nextendo.network") && LV.n == 2);
    assert(!strcmp(LV.members[0].id, "p1") && !strcmp(LV.members[0].uid, Ana) && !strcmp(LV.members[0].name, "Ana") &&
           LV.members[0].local && !lobby_renamed(&LV.members[0]));
    assert(!strcmp(LV.members[1].id, "p2") && !strcmp(LV.members[1].uid, Cheat) && !strcmp(LV.members[1].name, "Turbo") &&
           !LV.members[1].local && !lobby_renamed(&LV.members[1]));

    // the same roster again changes nothing; a match is said, and Rin joins
    uint32_t rev = lobby_rev();
    assert(!APPLY(LOBBY_EV_CHANGE, NX, {Ana, "Ana", 1}, {Cheat, "Turbo", 0}).changed && lobby_rev() == rev);
    g_now += 3 * MIN;
    LobbyOutcome match = APPLY(LOBBY_EV_MATCH, NX, {Ana, "Ana", 1}, {Cheat, "Turbo", 0}, {Rin, "Rin", 0});
    assert(match.changed && !match.started && match.match && match.members == 3 && match.n_renames == 0 && lobby_rev() == rev + 1);

    // the same Player ID under another name: flagged, with both names, oldest first, and when each was first seen
    g_now += 5 * MIN;
    LobbyOutcome renamed = APPLY(LOBBY_EV_CHANGE, NX, {Ana, "Ana", 1}, {Cheat, "xX_Drift_Xx", 0}, {Rin, "Rin", 0});
    assert(renamed.changed && renamed.n_renames == 1 && !strcmp(renamed.renames[0].before, "Turbo") &&
           !strcmp(renamed.renames[0].now, "xX_Drift_Xx"));
    const LobbyMember *cheat = member("p2");
    assert(cheat && !strcmp(cheat->uid, Cheat) && !strcmp(cheat->name, "xX_Drift_Xx") && lobby_renamed(cheat) && cheat->n_names == 2);
    assert(!strcmp(cheat->names[0].name, "Turbo") && cheat->names[0].first == started &&
           !strcmp(cheat->names[1].name, "xX_Drift_Xx") && cheat->names[1].first == started + 8 * MIN);
    assert(!lobby_renamed(member("p1")) && !lobby_renamed(member("p3")));

    // they leave the lobby: gone from it. They come back under a third name: the same handle, still flagged
    APPLY(LOBBY_EV_CHANGE, NX, {Ana, "Ana", 1}, {Rin, "Rin", 0});
    assert(!member("p2"));
    lobby_view(&LV);
    assert(LV.n == 2);
    LobbyOutcome back = APPLY(LOBBY_EV_CHANGE, NX, {Ana, "Ana", 1}, {Rin, "Rin", 0}, {Cheat, "NotTurbo", 0});
    assert(back.n_renames == 1 && !strcmp(back.renames[0].before, "xX_Drift_Xx") && !strcmp(back.renames[0].now, "NotTurbo"));
    cheat = member("p2");
    assert(cheat && cheat->n_names == 3 && !strcmp(cheat->names[2].name, "NotTurbo"));
    // back to a name already seen: no new name, still flagged
    assert(APPLY(LOBBY_EV_CHANGE, NX, {Ana, "Ana", 1}, {Rin, "Rin", 0}, {Cheat, "Turbo", 0}).n_renames == 0);
    cheat = member("p2");
    assert(!strcmp(cheat->name, "Turbo") && cheat->n_names == 3);

    // a game that shows no name: listed, not a rename; said twice in one roster: once; this console's player first
    APPLY(LOBBY_EV_CHANGE, NX, {Rin, "", 0}, {Rin, "Rin", 0}, {Ana, "Ana", 1});
    lobby_view(&LV);
    assert(LV.n == 2 && !strcmp(LV.members[0].uid, Ana) && LV.members[0].local && !strcmp(LV.members[1].uid, Rin) &&
           !LV.members[1].name[0] && !lobby_renamed(&LV.members[1]));
    assert(lobby_known() == 3);

    // ---- "left" clears the lobby and every name of the session
    lobby_end();
    APPLY(LOBBY_EV_CHANGE, MK, {Ana, "Ana", 1}, {Cheat, "Turbo", 0});
    APPLY(LOBBY_EV_CHANGE, MK, {Ana, "Ana", 1}, {Cheat, "xX_Drift_Xx", 0});
    assert(lobby_renamed(member("p2")));
    LobbyOutcome gone = left(MK);
    assert(gone.changed && gone.ended && gone.members == 0);
    lobby_view(&LV);
    assert(!LV.in_lobby && LV.n == 0 && !LV.server[0] && lobby_known() == 0);
    assert(!left(MK).changed);   // already out
    // the next online session starts clean: the old names are forgotten, the handles start again
    assert(APPLY(LOBBY_EV_CHANGE, MK, {Ana, "Ana", 1}, {Cheat, "xX_Drift_Xx", 0}).started);
    const LobbyMember *again = member("p2");
    assert(again && !strcmp(again->uid, Cheat) && !lobby_renamed(again) && again->n_names == 1);
    // another network is another session too; a server spelled in another case is not; the end clears as "left" does
    assert(!APPLY(LOBBY_EV_CHANGE, MK_CASE, {Ana, "Ana", 1}, {Cheat, "xX_Drift_Xx", 0}).changed);
    LobbyOutcome moved = APPLY(LOBBY_EV_CHANGE, NX, {Ana, "Ana", 1}, {Cheat, "Other", 0});
    lobby_view(&LV);
    assert(moved.started && moved.ended && moved.n_renames == 0 && LV.nextendo && !lobby_renamed(member("p2")));
    assert(lobby_end() && !lobby_end());
    lobby_view(&LV);
    assert(LV.n == 0 && !LV.in_lobby);

    // ---- a roster's caps: 32 members, an id of 1024 bytes, a name of 64; rows without an id are dropped
    static char uids[40][8], long_uid[1100], long_name[200];
    LobbyRow rows[40];
    for (int i = 0; i < 40; i++) {
        snprintf(uids[i], sizeof uids[i], "u%02d", i);
        rows[i] = (LobbyRow){uids[i], "N", i == 39};
    }
    LobbyOutcome many;
    lobby_apply(LOBBY_EV_CHANGE, rows, 40, NX, &many);
    lobby_view(&LV);
    assert(many.members == 32 && LV.n == 32 && !LV.members[0].local && !strcmp(LV.members[31].id, "p32"));   // the 40th was not read
    lobby_end();
    memset(long_uid, 'u', 1025);
    memset(long_name, 'n', 100);
    LobbyOutcome odd = APPLY(LOBBY_EV_CHANGE, NX, {long_uid, "TooLong", 0}, {"", "NoId", 0}, {NULL, "NoId", 0}, {"a\tb", "Tab", 0},
                             {"ok", long_name, 0}, {"\xff\xfe", "Bytes", 0});
    lobby_view(&LV);
    assert(odd.dropped == 4 && odd.members == 2 && LV.n == 2 && strlen(LV.members[0].name) == 64 && !strcmp(LV.members[1].uid, "??"));
    lobby_end();
    printf("lobby: who is in it now, a rename within the session, left, another network, the caps of a roster\n");
}

static void test_flags(void) {
    lobby_end();
    assert(lobby_time_parse("2026-11-27T12:00:00Z", &g_now));
    APPLY(LOBBY_EV_CHANGE, MK, {Ana, "Ana", 1}, {Cheat, "Turbo", 0});
    LobbyFlagIn f = {.uid = Cheat, .rule = "I3", .detail = "4 Lightning within 90 s; the game allows 3", .race = "7_1_0_12_ab",
                     .high = 1, .item = LOBBY_ITEM_LIGHTNING, .count = 4, .limit = 3, .seconds = 90};
    uint32_t rev = lobby_rev();
    assert(lobby_flag(&f, &M) && M.n_flags == 1 && lobby_flagged(&M) && !strcmp(M.flags[0].rule, "I3") && M.flags[0].at == g_now &&
           M.flags[0].count == 4 && lobby_rev() == rev + 1);
    assert(!lobby_flag(&f, &M));                       // once per rule, level and race
    f.race = "7_2_0_12_ab";
    assert(lobby_flag(&f, NULL));                      // the next race: again
    f.high = 0, f.rule = "S2", f.detail = "fast\n";
    assert(lobby_flag(&f, &M) && M.n_flags == 3 && !M.flags[2].high && !strcmp(M.flags[2].detail, "fast"));
    assert(lobby_flags_shown(&M, 0) == 2 && lobby_flags_shown(&M, 1) == 3);
    f.uid = Ana;
    assert(!lobby_flag(&f, NULL));                     // this console's player
    f.uid = Rin;
    assert(!lobby_flag(&f, NULL));                     // nobody of the lobby
    f.uid = Cheat, f.rule = "X1";
    assert(!lobby_flag(&f, NULL));                     // no rule of the checks
    f.rule = "I33";
    assert(!lobby_flag(&f, NULL));
    // the flags stay with the id while the session lasts, and are in the report a player copies
    APPLY(LOBBY_EV_CHANGE, MK, {Ana, "Ana", 1});
    APPLY(LOBBY_EV_CHANGE, MK, {Ana, "Ana", 1}, {Cheat, "Turbo", 0});
    assert(member("p2") && M.n_flags == 3);
    lobby_view(&LV);
    lobby_report_text(&LV, &M, "1.7.0", g_now, g_text, sizeof g_text);
    HAS("Flagged by the MKWRecompMP mod's cheat checks in this online session (2):\n- 2026-11-27 12:00:00 UTC: 4 Lightning within 90 s; "
        "the game allows 3 (rule I3)\n");
    assert(!strstr(g_text, "fast"));                   // a LOW flag is not in it
    lobby_report_brief(&M, 500, g_text, sizeof g_text);
    HAS(". Cheat checks: 4 Lightning within 90 s; the game allows 3; 4 Lightning within 90 s; the game allows 3");
    lobby_end();
    printf("flags: once per rule, level and race, never this console's player, kept for the session, in the report\n");
}

static void test_lobby_report(void) {
    lobby_end();
    assert(lobby_time_parse("2026-11-27T12:00:00Z", &g_now));
    APPLY(LOBBY_EV_CHANGE, NX, {Ana, "Ana", 1}, {Cheat, "Turbo", 0});
    g_now += 2 * MIN;
    APPLY(LOBBY_EV_CHANGE, NX, {Ana, "Ana", 1}, {Cheat, "xX_Drift_Xx", 0});
    lobby_view(&LV);
    assert(member("p2"));
    char want[600];
    lobby_report_text(&LV, &M, "1.7.0", g_now, g_text, sizeof g_text);
    snprintf(want, sizeof want, "Player ID: %s\n", Cheat);
    HAS(want);
    HAS("Name shown now: \"xX_Drift_Xx\"\n");
    HAS("Network: Nextendo Network (nextendo.network)\n");
    HAS("Mod: MKWRecompMP 1.7.0\n");
    HAS("in this online session (2):\n- \"Turbo\": first seen 2026-11-27 12:00:00 UTC\n- \"xX_Drift_Xx\": first seen 2026-11-27 12:02:00 UTC\n");
    assert(!strstr(g_text, Ana));   // nobody else is in it
    snprintf(want, sizeof want, "Player ID %s. Names used: Turbo, xX_Drift_Xx", Cheat);
    lobby_report_brief(&M, 500, g_text, sizeof g_text);
    EXPECT_TEXT(g_text, want);
    assert(lobby_report_brief(&M, 20, g_text, sizeof g_text) == 20);
    char network[300];
    lobby_network_text(0, "mkw.example.net", network, sizeof network);
    assert(!strcmp(network, "MKWRecompMP server mkw.example.net"));
    lobby_end();
    g_now -= 2 * MIN;
    printf("report (lobby): the id, the names of this session and the network\n");
}

// ---- the saved races (the launcher's RaceHistoryTests)
static char g_folder[800], g_file[900];
static int g_store;

static void new_store(void) {
    snprintf(g_folder, sizeof g_folder, "%s" SEP "store-%d" SEP RACES_FOLDER, g_root, ++g_store);
    snprintf(g_file, sizeof g_file, "%s" SEP RACES_FILE, g_folder);
    races_set_folder(g_folder, NULL);
    races_forget();
    lobby_end();
    assert(lobby_time_parse("2026-11-27T12:00:00Z", &g_now));
}
static int file_there(const char *path) {
    char byte[1];
    return plat_read_file(path, byte, 0) >= 0;
}
static void write_file(const char *text, size_t n) { assert(plat_mkdirs(g_folder) && plat_write_private(g_file, text, n)); }
static int file_has(const char *needle) {
    static char text[1 << 20];
    long n = plat_read_file(g_file, text, sizeof text - 1);
    assert(n >= 0);
    text[n] = 0;
    return strstr(text, needle) != NULL;
}
#define MATCH(key, net, ...) \
    (apply_(LOBBY_EV_MATCH, net, (LobbyRow[]){__VA_ARGS__}, (int)(sizeof((LobbyRow[]){__VA_ARGS__}) / sizeof(LobbyRow))), record(key))
static RaceOutcome record(const char *key) {
    RaceOutcome o;
    lobby_view(&LV);
    races_record(&LV, key, &o);
    return o;
}
static int read_races(int *dropped) { return races_read(&RL, dropped); }

static void test_race_per_match(void) {
    new_store();
    int64_t t0 = g_now;
    RaceOutcome o;
    lobby_view(&LV);
    races_record(&LV, "k", &o);
    assert(!o.saved);                                  // out of a lobby: nothing
    APPLY(LOBBY_EV_CHANGE, NX, {Ana, "Ana", 1}, {Cheat, "Turbo", 0});
    assert(!file_there(g_file));                       // a lobby is no race

    g_now += 3 * MIN;
    RaceOutcome first = MATCH("7_1_0_12_ab", NX, {Ana, "Ana", 1}, {Cheat, "Turbo", 0}, {Rin, "Rin", 0});
    assert(first.saved && first.players == 3 && first.dropped == 0 && !first.save_failed);
    g_now += 5 * MIN;
    APPLY(LOBBY_EV_CHANGE, NX, {Ana, "Ana", 1}, {Cheat, "xX_Drift_Xx", 0}, {Rin, "Rin", 0});
    g_now += 1 * MIN;
    MATCH("7_2_0_12_ab", NX, {Ana, "Ana", 1}, {Cheat, "xX_Drift_Xx", 0}, {Rin, "Rin", 0});
    MATCH("7_2_0_12_ab", NX, {Ana, "Ana", 1}, {Cheat, "xX_Drift_Xx", 0});   // said twice: still one race
    char tmp[920];
    snprintf(tmp, sizeof tmp, "%s.tmp", g_file);
    assert(file_there(g_file) && !file_there(tmp));    // one file, no temporary

    int dropped = -1;
    assert(read_races(&dropped) == 2 && dropped == 0 && RL.n == 2 && RL.loaded);
    assert(!strcmp(RL.races[0].key, "7_2_0_12_ab") && !strcmp(RL.races[1].key, "7_1_0_12_ab"));   // newest first
    assert(RL.races[0].time == t0 + 9 * MIN && RL.races[1].time == t0 + 3 * MIN);
    for (int i = 0; i < 2; i++) assert(RL.races[i].nextendo && !strcmp(RL.races[i].server, "nextendo.network"));
    // this console's player first; the same id, two names in that session: flagged, with when each was first seen
    const Race *newest = &RL.races[0];
    assert(newest->n == 2 && !strcmp(newest->players[0].uid, Ana) && newest->players[0].local &&
           !strcmp(newest->players[1].uid, Cheat) && !strcmp(newest->players[1].name, "xX_Drift_Xx") && !newest->players[1].local);
    assert(newest->players[1].n_names == 2 && !strcmp(newest->players[1].names[0].name, "Turbo") &&
           newest->players[1].names[0].first == t0 && !strcmp(newest->players[1].names[1].name, "xX_Drift_Xx") &&
           newest->players[1].names[1].first == t0 + 8 * MIN);
    assert(race_renamed(newest) == 1 && race_renamed(&RL.races[1]) == 0 && RL.races[1].n == 3);
    assert(RL.races[1].players[1].n_names == 1 && RL.races[1].players[1].names[0].first == t0);   // the race before: one name so far
    assert(newest->id[0] == 'r' && strcmp(newest->id, RL.races[1].id));

    // a player across the stored races: every name, first and last seen, the races newest first
    assert(races_player(&RL, Cheat, &H) && !H.local && H.n_names == 2 && H.n_sightings == 2 && H.sightings[0].race == 0);
    assert(!strcmp(H.names[0].name, "Turbo") && H.names[0].first == t0 && H.names[0].last == t0 + 3 * MIN);
    assert(!strcmp(H.names[1].name, "xX_Drift_Xx") && H.names[1].first == t0 + 8 * MIN && H.names[1].last == t0 + 9 * MIN);
    assert(races_player(&RL, Ana, &H) && H.local);
    assert(races_player(&RL, Rin, &H) && H.n_sightings == 1);   // not in the race they left
    assert(!races_player(&RL, "nobody", &H));

    // the report a player copies
    assert(races_player(&RL, Cheat, &H));
    races_report_text(&RL, &H, "1.7.0", g_text, sizeof g_text);
    char want[400];
    snprintf(want, sizeof want, "Player ID: %s\nNetwork: Nextendo Network (nextendo.network)\nMod: MKWRecompMP 1.7.0\n", Cheat);
    HAS(want);
    HAS("Names shown under this Player ID (2):\n- \"Turbo\": first seen 2026-11-27 12:00:00 UTC, last seen 2026-11-27 12:03:00 UTC\n"
        "- \"xX_Drift_Xx\": first seen 2026-11-27 12:08:00 UTC, last seen 2026-11-27 12:09:00 UTC\n");
    HAS("Races where this Player ID was seen (2):\n- 2026-11-27 12:09:00 UTC, Nextendo Network (nextendo.network), as \"xX_Drift_Xx\" "
        "(match key 7_2_0_12_ab)\n- 2026-11-27 12:03:00 UTC, Nextendo Network (nextendo.network), as \"Turbo\" (match key 7_1_0_12_ab)\n");
    assert(!strstr(g_text, Ana) && !strstr(g_text, "Rin"));
    snprintf(want, sizeof want, "Player ID %s. Names used: Turbo, xX_Drift_Xx", Cheat);
    races_report_brief(&H, 500, g_text, sizeof g_text);
    EXPECT_TEXT(g_text, want);
    assert(races_report_brief(&H, 12, g_text, sizeof g_text) == 12);

    // the copy the pages show follows
    static RaceList shown;
    races_cached(&shown);
    assert(shown.loaded && shown.n == 2 && shown.rev == races_rev() && !strcmp(shown.races[0].key, "7_2_0_12_ab") &&
           races_next_due() == t0 + 3 * MIN + RACES_KEEP_MS);
    printf("races: a match is a race with every name its players showed in that session\n");
}

static void test_last_5(void) {
    new_store();
    char key[8];
    for (int i = 0; i < 7; i++) {
        g_now += 1 * MIN;
        snprintf(key, sizeof key, "k%d", i);
        assert(MATCH(key, NX, {Ana, "Ana", 1}, {Cheat, "Turbo", 0}).dropped == (i >= 5));
    }
    assert(read_races(NULL) == 5);
    for (int i = 0; i < 5; i++) {
        snprintf(key, sizeof key, "k%d", 6 - i);
        assert(!strcmp(RL.races[i].key, key));
    }
    assert(!file_has("\"k1\"") && file_has("\"k2\""));
    // a match without a key is a race of its own every time; an MKWMP server is another network
    g_now += 1 * MIN;
    MATCH("", MK, {Ana, "Ana", 1});
    MATCH("", MK, {Ana, "Ana", 1});
    assert(read_races(NULL) == 5 && !RL.races[0].key[0] && !RL.races[1].key[0] && !strcmp(RL.races[2].key, "k6") &&
           !strcmp(RL.races[4].key, "k4"));
    assert(!RL.races[0].nextendo && !strcmp(RL.races[0].server, "mkw.example.net"));
    assert(strcmp(RL.races[0].id, RL.races[1].id));    // the same millisecond: two ids
    // the same key on another network is another race
    MATCH("k6", MK, {Ana, "Ana", 1});
    assert(read_races(NULL) == 5 && !strcmp(RL.races[0].key, "k6") && !RL.races[0].nextendo && !strcmp(RL.races[3].key, "k6") &&
           RL.races[3].nextendo);
    printf("races: only the last 5 are kept\n");
}

static void test_48_hours(void) {
    new_store();
    MATCH("a", NX, {Ana, "Ana", 1}, {Cheat, "Turbo", 0});
    g_now += 1 * HOUR;
    MATCH("b", NX, {Ana, "Ana", 1}, {Cheat, "Turbo", 0});
    int dropped;
    g_now += 47 * HOUR - 1000;
    assert(read_races(&dropped) == 2 && dropped == 0);
    g_now += 2000;   // "a" is 48 hours old: gone, from the file too
    assert(read_races(&dropped) == 1 && dropped == 1 && !strcmp(RL.races[0].key, "b"));
    assert(!file_has("\"a\"") && file_has("\"b\""));
    assert(read_races(&dropped) == 1 && dropped == 0);   // said once
    // on write: a race that turned 48 hours old goes when the next one is written
    g_now += 1 * HOUR - 2000;
    RaceOutcome o = MATCH("c", NX, {Ana, "Ana", 1});
    assert(o.saved && o.dropped == 0);
    g_now += 2000;
    o = MATCH("d", NX, {Ana, "Ana", 1});
    assert(o.saved && o.dropped == 1 && !file_has("\"b\"") && file_has("\"c\"") && file_has("\"d\""));
    g_now += 48 * HOUR;
    assert(read_races(&dropped) == 0 && dropped == 2 && RL.n == 0);
    assert(!file_there(g_file));                       // no race left: no file
    static RaceList shown;
    races_cached(&shown);
    assert(shown.n == 0 && races_next_due() == 0 && !races_player(&RL, Cheat, &H));
    printf("races: a race goes when it turns 48 hours old (on read, on write)\n");
}

static void test_not_a_file(void) {
    static const char *const kNot[] = {"", "not json", "[1,2,3]", "{\"v\":2}", "{\"v\":2,\"races\":\"many\"}", "{ \"races\": [ {\"id\":\"r1\" "};
    new_store();
    int dropped;
    for (size_t i = 0; i < sizeof kNot / sizeof kNot[0]; i++) {
        write_file(kNot[i], strlen(kNot[i]));
        assert(read_races(&dropped) == 0 && dropped == 1 && !file_there(g_file));
    }
    // bytes that are not UTF-8 too; and writing goes on
    write_file("{\"\xff\xfe\":1,\"races\":[]}", 21);
    assert(read_races(&dropped) == 0 && dropped == 1 && !file_there(g_file));
    assert(MATCH("k", NX, {Ana, "Ana", 1}).saved && read_races(NULL) == 1);
    // a file far too large is not ours
    static char big[RACES_FILE_MAX + 4096];
    memset(big, ' ', sizeof big);
    memcpy(big, "{\"races\":[]}", 12);
    write_file(big, sizeof big);
    assert(read_races(&dropped) == 0 && dropped == 1 && !file_there(g_file));
    printf("races: a file that is not one is deleted\n");
}

static void test_wrong_in_file(void) {
    new_store();
    static char text[8192];
    char t1[28], t0[28], t3[28], t2[28];
    lobby_time_iso(g_now - 1 * HOUR, t1), lobby_time_iso(g_now, t0), lobby_time_iso(g_now - 72 * HOUR, t3), lobby_time_iso(g_now + 2 * HOUR, t2);
    // a file someone edited: a good race with odd players, and races that are not ones (or no longer)
    int n = snprintf(text, sizeof text,
        "{\"v\":2,\"races\":[\n"
        " {\"id\":\"r100\",\"time\":\"%s\",\"network\":\"nextendo\",\"server\":\"nextendo.network\",\"key\":\"k\",\n"
        "  \"players\":[{\"uid\":\"u2\",\"name\":\"Bo\"},\n"
        "   {\"uid\":\"u1\",\"name\":\"A\\u202E\",\"local\":true,\"names\":[{\"name\":\"A\"},{\"name\":7},{\"name\":\"B\",\"first\":\"x\"},{\"name\":\"A\"}]},\n"
        "   {\"uid\":\"u1\",\"name\":\"dup\"},{\"uid\":5},{\"uid\":\"a\\u0000b\",\"name\":\"control\"},{\"name\":\"no uid\"},\"text\"]},\n"
        " {\"id\":\"../client\",\"time\":\"%s\",\"players\":[{\"uid\":\"u1\"}]},\n"
        " {\"id\":\"r101\",\"players\":[{\"uid\":\"u1\"}]},\n"
        " {\"id\":\"r102\",\"time\":\"%s\",\"players\":[]},\n"
        " {\"id\":\"r100\",\"time\":\"%s\",\"players\":[{\"uid\":\"u9\"}]},\n"
        " {\"id\":\"r103\",\"time\":\"%s\",\"players\":[{\"uid\":\"u1\"}]},\n"
        " {\"id\":\"r104\",\"time\":\"%s\",\"players\":[{\"uid\":\"u1\"}]},\n"
        " 7]}\n", t1, t0, t0, t0, t3, t2);
    write_file(text, (size_t)n);
    int dropped;
    assert(read_races(&dropped) == 1 && dropped == 7);
    const Race *race = &RL.races[0];
    assert(!strcmp(race->id, "r100") && race->nextendo && !strcmp(race->server, "nextendo.network") && !strcmp(race->key, "k") &&
           race->time == g_now - 1 * HOUR);
    // this console's player first; a name loses what cannot be shown; the name shown is always one of the names
    assert(race->n == 2 && !strcmp(race->players[0].uid, "u1") && !strcmp(race->players[0].name, "A") && race->players[0].local &&
           !strcmp(race->players[1].uid, "u2") && !strcmp(race->players[1].name, "Bo") && !race->players[1].local);
    assert(race->players[0].n_names == 2 && !strcmp(race->players[0].names[0].name, "A") && !strcmp(race->players[0].names[1].name, "B"));
    assert(race->players[1].n_names == 1 && !strcmp(race->players[1].names[0].name, "Bo") && race->players[1].names[0].first == race->time);
    // the file now holds what was kept, and only that
    assert(read_races(&dropped) == 1 && dropped == 0 && !strcmp(RL.races[0].id, "r100") && !file_has("r104") && !file_has("dup"));
    printf("races: what is wrong in the file is left out, and the rest is checked again\n");
}

// A file as the launcher writes it (v2: indented, a byte order mark allowed, times with seven digits and an offset):
// what the one-time import brings over is read as it is.
static void test_launcher_file(void) {
    new_store();
    static char text[4096];
    int n = snprintf(text, sizeof text,
        "\xEF\xBB\xBF{\r\n  \"v\": 2,\r\n  \"races\": [\r\n    {\r\n      \"id\": \"r1795780000000\",\r\n"
        "      \"time\": \"2026-11-27T11:46:40.000Z\",\r\n      \"network\": \"mkwmp\",\r\n      \"server\": \"mkw.example.net\",\r\n"
        "      \"key\": \"7_1_0_12_ab\",\r\n      \"players\": [\r\n        {\r\n          \"uid\": \"%s\",\r\n          \"name\": \"Ana\",\r\n"
        "          \"local\": true,\r\n          \"names\": [ { \"name\": \"Ana\", \"first\": \"2026-11-27T11:40:00.0000000+00:00\" } ]\r\n        },\r\n"
        "        {\r\n          \"uid\": \"%s\",\r\n          \"name\": \"J\\u00F6rg \\\"x\\\"\",\r\n          \"local\": false,\r\n"
        "          \"names\": [ { \"name\": \"Turbo\", \"first\": \"2026-11-27T11:40:00.000Z\" },\r\n"
        "                     { \"name\": \"J\xC3\xB6rg \\\"x\\\"\", \"first\": \"2026-11-27T11:45:00.000Z\" } ]\r\n        }\r\n      ]\r\n    }\r\n  ]\r\n}\r\n",
        Ana, Cheat);
    write_file(text, (size_t)n);
    int dropped;
    assert(read_races(&dropped) == 1 && dropped == 0 && file_there(g_file));
    const Race *race = &RL.races[0];
    assert(!strcmp(race->id, "r1795780000000") && race->time == 1795780000000ll && !race->nextendo &&
           !strcmp(race->server, "mkw.example.net") && !strcmp(race->key, "7_1_0_12_ab") && race->n == 2);
    assert(!strcmp(race->players[0].uid, Ana) && race->players[0].local && race->players[0].names[0].first == race->time - 400000);
    assert(!strcmp(race->players[1].name, "J\xC3\xB6rg \"x\"") && race->players[1].n_names == 2 && race_renamed(race) == 1);
    // written again by the mod (a new race), it is still that file: read back whole
    g_now += 5 * MIN;
    assert(MATCH("7_2_0_12_ab", MK, {Ana, "Ana", 1}, {Cheat, "J\xC3\xB6rg \"x\"", 0}).saved);
    assert(file_has("\"v\": 2") && read_races(&dropped) == 2 && dropped == 0 && !strcmp(RL.races[1].id, "r1795780000000") &&
           !strcmp(RL.races[1].players[1].name, "J\xC3\xB6rg \"x\"") && !strcmp(RL.races[0].players[1].name, "J\xC3\xB6rg \"x\""));
    printf("races: a file the launcher wrote (v2) is read as it is\n");
}

static void test_cannot_write(void) {
    new_store();
    char blocked[800];
    snprintf(blocked, sizeof blocked, "%s" SEP "blocked", g_root);
    assert(plat_write_private(blocked, "a file where the folder should be", 33));
    races_set_folder(blocked, NULL);
    RaceOutcome first = MATCH("a", NX, {Ana, "Ana", 1});
    assert(first.saved && first.save_failed);
    assert(!MATCH("b", NX, {Ana, "Ana", 1}).save_failed);   // said once
    assert(read_races(NULL) == 0);
    printf("races: a file that cannot be written is said once\n");
}

static void test_start(void) {
    new_store();
    RacePrune pr;
    races_prune(&pr);
    assert(pr.kept == 0 && pr.dropped == 0 && pr.files == 0);   // no folder yet: nothing
    // four races in the folder in use
    char key[8];
    for (int i = 0; i < 4; i++) {
        g_now += 10 * MIN;
        snprintf(key, sizeof key, "n%d", i);
        MATCH(key, NX, {Ana, "Ana", 1}, {Cheat, "Turbo", 0});
    }
    // the folder used before it: a race from three days ago, one from an hour ago, and one the new folder has too
    char old[800], old_file[900], t3[28], t1[28], tn[28];
    static char text[4096];
    snprintf(old, sizeof old, "%s" SEP "store-%d" SEP "before" SEP RACES_FOLDER, g_root, g_store);
    snprintf(old_file, sizeof old_file, "%s" SEP RACES_FILE, old);
    lobby_time_iso(g_now - 72 * HOUR, t3), lobby_time_iso(g_now - 1 * HOUR, t1), lobby_time_iso(g_now - 2 * HOUR, tn);
    int n = snprintf(text, sizeof text,
        "{\"v\":2,\"races\":[{\"id\":\"r3\",\"time\":\"%s\",\"network\":\"nextendo\",\"server\":\"nextendo.network\",\"key\":\"old\",\"players\":[{\"uid\":\"u1\"}]},"
        "{\"id\":\"r2\",\"time\":\"%s\",\"network\":\"nextendo\",\"server\":\"nextendo.network\",\"key\":\"before\",\"players\":[{\"uid\":\"u1\",\"name\":\"Uno\",\"local\":true}]},"
        "{\"id\":\"r1\",\"time\":\"%s\",\"network\":\"nextendo\",\"server\":\"nextendo.network\",\"key\":\"n2\",\"players\":[{\"uid\":\"u1\"}]}]}",
        t3, t1, tn);
    assert(plat_mkdirs(old) && plat_write_private(old_file, text, (size_t)n));
    races_set_folder(g_folder, old);
    races_forget();
    races_prune(&pr);
    // kept: the four and the one from an hour ago; gone: the three-day-old race and the match stored twice; the old file
    assert(pr.kept == 5 && pr.dropped == 2 && pr.files == 1 && !file_there(old_file));
    assert(read_races(NULL) == 5 && !strcmp(RL.races[0].key, "n3") && !strcmp(RL.races[4].key, "before") &&
           !strcmp(RL.races[4].players[0].name, "Uno"));
    // the next start: nothing to do
    races_prune(&pr);
    assert(pr.kept == 5 && pr.dropped == 0 && pr.files == 0);
    // a full new folder and an old one again: the newest 5 of both stay
    g_now += 10 * MIN;
    lobby_time_iso(g_now, t1);
    n = snprintf(text, sizeof text, "{\"v\":2,\"races\":[{\"id\":\"r9\",\"time\":\"%s\",\"network\":\"mkwmp\",\"server\":\"mkw.example.net\",\"key\":\"late\",\"players\":[{\"uid\":\"u1\"}]}]}", t1);
    assert(plat_write_private(old_file, text, (size_t)n));
    races_prune(&pr);
    assert(pr.kept == 5 && pr.dropped == 1 && pr.files == 1 && !file_there(old_file));
    assert(read_races(NULL) == 5 && !strcmp(RL.races[0].key, "late") && !strcmp(RL.races[4].key, "n0"));
    // two days later: none left, and no file
    g_now += 48 * HOUR;
    races_prune(&pr);
    assert(pr.kept == 0 && pr.dropped == 5 && pr.files == 0 && !file_there(g_file));
    // "Clear History"
    g_now += 1 * MIN;
    MATCH("x", NX, {Ana, "Ana", 1});
    MATCH("y", NX, {Ana, "Ana", 1});
    assert(races_clear() == 2 && !file_there(g_file) && read_races(NULL) == 0 && races_clear() == 0);
    printf("races: at start only the last 5 races of 48 hours stay, the folder used before is brought over; clear\n");
}

static void test_private(void) {
    assert(races_is_private("C:\\data\\mkwmp\\races\\races.json") && races_is_private("/home/a/.local/share/mkwmp/races/notes.txt") &&
           races_is_private("Races/x") && races_is_private("races.json.tmp") && races_is_private("bundle/RACES.JSON") &&
           races_is_private("old/lobby-2026-11-17-12-00-00.json"));
    assert(!races_is_private("") && !races_is_private(NULL) && !races_is_private("mkwmp.log") && !races_is_private("races/sub/mkw.log") &&
           !races_is_private("braces/x") && !races_is_private("lobby-ca.pem"));
    // where the file goes by default: MKWMP_DATA_DIR (the build sets it for every test), else the runtime's folder for
    // the mod's files with the user's data folder as the one used before
    char dir[900], old[900], env[900];
    races_set_folder(NULL, NULL);
    nextendo_auth_set_data_dir(NULL);
    assert(plat_getenv("MKWMP_DATA_DIR", env, sizeof env) && env[0]);   // never the user's own folder in a test
    assert(races_folder(dir, sizeof dir, old, sizeof old) && !strncmp(dir, env, strlen(env)) && strstr(dir, RACES_FOLDER) && !old[0]);
    nextendo_auth_set_data_dir(g_root);
    printf("races: its paths are private; the file is under MKWMP_DATA_DIR when that is set\n");
}

// ---- the pages
static int build(uint32_t kind, const char *id, int opened) { return fake_ui_build(kind, id, opened, g_text, sizeof g_text); }
#define LOBBY(opened) build(MKW_UI_NAV_ITEM, "online/lobby", (opened))
#define RACES(opened) build(MKW_UI_NAV_ITEM, "online/races", (opened))
#define PAGE(id, opened) build(MKW_UI_PAGE, (id), (opened))
static int nx_loaded(void) {
    NxView v;
    nextendo_view(&v);
    return v.loaded;
}
static int account_read(void) {
    OnlineSnapshot s;
    online_core_snapshot(&s);
    return s.account_read;
}
static int has_toast(const char *line) {
    static char text[32768];
    fake_ui_dump(text, sizeof text);
    return strstr(text, line) != NULL;
}
static const ReportView *report(void) {
    static ReportView v;
    report_view(&v);
    return &v;
}

static Roster R;
static void roster(int event, const char *key, const LobbyRow *rows, int n) {
    R.count = n;
    for (int i = 0; i < n; i++) {
        memset(&R.rows[i], 0, sizeof R.rows[i]);
        R.rows[i].ussid = (uint32_t)(i + 1), R.rows[i].local = (uint8_t)rows[i].local;
        snprintf(R.rows[i].uid, sizeof R.rows[i].uid, "%s", rows[i].uid);
        snprintf(R.rows[i].name, sizeof R.rows[i].name, "%s", rows[i].name);
    }
    mkwmp_lobby_roster(event, key, &R);
}
#define ROSTER(event, key, ...) roster((event), (key), (LobbyRow[]){__VA_ARGS__}, (int)(sizeof((LobbyRow[]){__VA_ARGS__}) / sizeof(LobbyRow)))

static void test_pages(void) {
    char want[4096], host[64];
    snprintf(host, sizeof host, "%s", g_server + 7);
    new_store();
    lobby_set_clock(NULL), races_set_clock(NULL);      // the pages run on the system's clock
    races_set_folder(g_folder, NULL);

    // ---- PLAY goes to the other network (chosen: unset means MKWMP): the lobby's entry says so, nothing to report to
    fake_ui_reset(MKW_UI_HOST_GAME, NULL);
    fake_ui_setting("play_on", "nextendo");
    assert(mkwmp_ui_start(fake_ui_api(), "1.7.0-test"));
    assert(fake_ui_has(MKW_UI_NAV_ITEM, "online/lobby") && fake_ui_has(MKW_UI_NAV_ITEM, "online/races") && fake_ui_has(MKW_UI_PAGE, "player") &&
           fake_ui_has(MKW_UI_PAGE, "race") && fake_ui_has(MKW_UI_PAGE, "report") && fake_ui_refusals() == 0);
    WAIT(nx_loaded() && account_read());
    assert(LOBBY(1) == 2);
    EXPECT_TEXT(g_text, "section \"Current Lobby\"\n"
                        "text dim \"You're not in an online lobby. While you play online, the players in your lobby are listed here.\"\n");
    WAIT((RACES(1), !strstr(g_text, "busy")));
    EXPECT_TEXT(g_text, "section \"Previous Races\"\n"
                        "text dim \"The players of your online races: the last 5 races, kept for 48 hours on this device. Nothing is sent "
                        "anywhere: you choose whether to copy a report.\"\n"
                        "list_begin rc.list \"No online races in the last 48 hours. The players of your next online races will be listed here.\"\n"
                        "list_end\n");
    PAGE("report", 1);
    HAS("text normal \"On Nextendo Network a report goes to Nextendo's staff");
    PAGE("player", 1);
    HAS("section \"Player\"\n");
    PAGE("race", 1);
    HAS("text warn \"This race is no longer saved on this device. Only the last 5 races are kept, for 48 hours.\"\n");
    // a lobby there: named as that network's, and nobody can be reported to a server's host
    ROSTER(ROSTER_EV_CHANGE, "", {Ana, "Ana", 1}, {Cheat, "Turbo", 0});
    LOBBY(0);
    HAS("text dim \"Nextendo Network\"\nsection \"PLAYERS" DOT "2\"\n");
    assert(!strstr(g_text, "lb.report"));
    lobby_view(&LV);
    assert(LV.nextendo && !strcmp(LV.server, "nextendo.network") && !mkwmp_can_report_to_host(LV.nextendo, LV.server, "Turbo", 0));
    fake_ui_press("lb.p2");
    LOBBY(0);
    assert(!strcmp(fake_ui_opened(), "player"));
    PAGE("player", 1);
    HAS("section \"Turbo\"\n");
    assert(!strstr(g_text, "pl.report"));
    // Copy Report where there is a clipboard (the runtime's, or Windows' own); it is never pressed here: a test must
    // not write the clipboard of whoever runs it
    const MkwUiApi *table = fake_ui_api();
    if (strstr(g_text, "row_action pl.copy \"Copy Report\"\n")) {
#ifndef _WIN32
        assert(MKW_UI_HAS(table, MkwUiApi, clipboard_set) && table->clipboard_set);
#endif
    } else {
        HAS("text dim \"A report to copy needs the clipboard");
        assert(!(MKW_UI_HAS(table, MkwUiApi, clipboard_set) && table->clipboard_set));
    }
    ROSTER(ROSTER_EV_LEFT, "", {Ana, "", 0});
    PAGE("player", 0);
    HAS("section \"Turbo\"\ntext warn \"This player is no longer in your lobby.\"\n");
    assert(fake_ui_close() == 1 && online_core_threads() == 0);

    // ---- an MKWMP server, signed up: Luz, on the fake server
    fake_ui_reset(MKW_UI_HOST_GAME, NULL);
    fake_ui_setting("play_on", "mkwmp");
    fake_ui_setting("server", g_server);
    fake_ui_setting("pin_name", "Luz");
    fake_ui_setting("pin", "333333");
    fake_ui_setting("consent18", "1");
    {   // as the server has it
        char url[160], out[64];
        snprintf(url, sizeof url, "%s/test/v1/config", g_server);
        assert(plat_http("POST", url, NULL, "{\"accept\":[\"Luz\"]}", out, sizeof out, 5000).status == 204);
    }
    assert(mkwmp_ui_start(fake_ui_api(), "1.7.0-test"));
    WAIT(nx_loaded() && account_read());
    char base[256], token[160];
    WAIT(friendsvc_presence(base, sizeof base, token, sizeof token));
    assert(LOBBY(1) == 3);
    HAS("row_action lb.report \"Report Abuse\"\n");

    // the game tells its lobby (rosterhook.c's sink): this console's player first
    uint32_t inv = fake_ui_invalidations();
    ROSTER(ROSTER_EV_CHANGE, "", {Cheat, "Rafa", 0}, {Ana, "Luz", 1}, {Rin, "", 0});
    assert(fake_ui_invalidations() > inv);
    snprintf(want, sizeof want,
             "section \"Current Lobby\"\ntext dim \"MKWRecompMP server" DOT "%s\"\nsection \"PLAYERS" DOT "3\"\nlist_begin lb.list\n"
             "list_item lb.p2 \"Luz\" \"You\" icon=avatar\nlist_item lb.p1 \"Rafa\" \"\" icon=avatar\nlist_item lb.p3 \"(no name)\" \"\" icon=avatar\n"
             "list_end\nrow_action lb.report \"Report Abuse\"\n", host);
    LOBBY(0);
    EXPECT_TEXT(g_text, want);
    assert(fake_ui_count(MKW_UI_TOAST) == 0);
    // a rename is said at once, and the row says it
    ROSTER(ROSTER_EV_CHANGE, "", {Cheat, "Turbo", 0}, {Ana, "Luz", 1}, {Rin, "", 0});
    assert(has_toast("warn \"Rafa changed their name\" \"Now Turbo, with the same Player ID. Open Current Lobby to report it.\"\n"));
    LOBBY(0);
    HAS("list_item lb.p1 \"Turbo\" \"Used 2 names" DOT "Rafa" DOT "Turbo\" icon=avatar\n");
    // the cheat checks flag them (achook.c's sink): a toast with the player and the reason, the row, the page
    AcFlagOut flag = {.uid = Cheat, .name = "Turbo", .rule = "I3", .high = 1, .item = LOBBY_ITEM_LIGHTNING, .item_name = "Lightning",
                      .count = 4, .limit = 3, .seconds = 90, .detail = "4 Lightning within 90 s; the game allows 3", .race = "7_1_0_12_ab"};
    mkwmp_lobby_flag(&flag);
    assert(has_toast("warn \"Turbo\" \"Suspicious behavior: Used 4 Lightning within 90 seconds; the game allows 3.\"\n"));
    int toasts = fake_ui_count(MKW_UI_TOAST);
    mkwmp_lobby_flag(&flag);                           // said already in that race
    flag.uid = Ana;
    mkwmp_lobby_flag(&flag);                           // this console's player
    flag.uid = Cheat, flag.rule = "S2", flag.high = 0, flag.seconds = 0, flag.count = 180;
    mkwmp_lobby_flag(&flag);                           // LOW: kept, not said (no Debug mode)
    assert(fake_ui_count(MKW_UI_TOAST) == toasts);
    LOBBY(0);
    HAS("list_item lb.p1 \"Turbo\" \"Suspicious behavior\" icon=avatar\n");
    assert(!strstr(fake_ui_last_log(), Cheat) && !strstr(fake_ui_last_log(), "Turbo"));   // the log: rules and counts

    // ---- a player of the lobby
    fake_ui_press("lb.p1");
    LOBBY(0);
    assert(!strcmp(fake_ui_opened(), "player"));
    PAGE("player", 1);
    HAS("section \"Turbo\"\ntext warn \"The cheat checks flagged this player in this online session:\"\n"
        "text warn \"Used 4 Lightning within 90 seconds; the game allows 3.\"\n"
        "text warn \"This player used 2 different names with the same Player ID.\"\n");
    snprintf(want, sizeof want, "row_action pl.id \"Player ID\" \"%s\"\nsection \"NAMES" DOT "2\"\nlist_begin pl.names \"(no name)\"\n"
             "list_item pl.n0 \"Rafa\" \"First seen ", Cheat);
    HAS(want);
    HAS("list_item pl.n1 \"Turbo\" \"First seen ");
    // Report to the Server's Host: a name the server can know, someone else, met on this very server
    HAS("button pl.report \"Report to the Server's Host\" primary\n");
    lobby_view(&LV);
    assert(!LV.nextendo && !strcmp(LV.server, host));
    assert(mkwmp_can_report_to_host(0, host, "Rafa", 0) && !mkwmp_can_report_to_host(0, host, "Rafa", 1) &&
           !mkwmp_can_report_to_host(1, host, "Rafa", 0) && !mkwmp_can_report_to_host(0, "other.example", "Rafa", 0) &&
           !mkwmp_can_report_to_host(0, host, "luz", 0) && !mkwmp_can_report_to_host(0, host, "no name", 0) &&
           !mkwmp_can_report_to_host(0, host, "", 0));
    // this console's own player: no report of any kind
    fake_ui_press("lb.p2");
    LOBBY(0);
    PAGE("player", 1);
    HAS("section \"Luz\"\ntext dim \"You\"\n");
    assert(!strstr(g_text, "pl.report") && !strstr(g_text, "pl.copy"));
    printf("pages: the lobby as the game tells it, a rename and a flag said at once, a player\n");

    // ---- Report Abuse, opened from the player: the name and, as the details, the id and the names
    fake_ui_press("lb.p1");
    LOBBY(0);
    PAGE("player", 1);
    fake_ui_press("pl.report");
    PAGE("player", 0);
    assert(!strcmp(fake_ui_opened(), "report"));
    PAGE("report", 1);
    WAIT((PAGE("report", 0), report()->loaded == 1 && !report()->busy));
    PAGE("report", 0);
    snprintf(want, sizeof want, "section \"Report Abuse\"\ntext dim \"The report goes to the host of %s.\"\n"
             "row_text rp.name \"Player\" \"Turbo\" cap=17 flags=0 hint=\"Their gamertag\"\n"
             "row_choice rp.reason \"What Happened\" 0 [Harassment or bullying|Hate speech or slurs|Sexual content|Threats or doxxing|"
             "Loud noise, music or spam|Something else]\n"
             "row_text rp.details \"Details\" \"Player ID %s. Names used: Rafa, Turbo. Cheat checks: 4 Lightning within 90 s; the game allows 3\" "
             "cap=256 flags=0 hint=\"Optional: when, in which lobby, what was said\"\n"
             "row_text rp.more \"More Details\" \"\" cap=256 flags=0 hint=\"Optional: up to 500 characters in all\"\n"
             "button rp.send \"Send Report\" primary\n"
             "text dim \"The server's host reviews reports. Filing false reports can get you blocked.\"\n", host, Cheat);
    EXPECT_TEXT(g_text, want);
    // nobody has that name on the server: its refusal in the page's words, the form as it was left
    fake_ui_press("rp.send");
    PAGE("report", 0);
    WAIT((PAGE("report", 0), !report()->busy && report()->note));
    PAGE("report", 0);
    HAS("text error \"Nobody has that gamertag on this server.\"\n");
    assert(report()->note == REPORT_E_UNKNOWN && !report()->has_open);
    // the page's own rules: a gamertag, and not one's own
    fake_ui_value_text("rp.name", "l u z");
    fake_ui_press("rp.send");
    PAGE("report", 0);
    PAGE("report", 0);
    HAS("row_text rp.name \"Player\" \"luz\"");
    HAS("text error \"That is your own gamertag.\"\n");
    fake_ui_value_text("rp.name", "x");
    fake_ui_press("rp.send");
    PAGE("report", 0);
    PAGE("report", 0);
    HAS("text error \"A gamertag is 3-16 letters, digits, - or _ (no spaces).\"\n");
    // sent: the one report that waits, shown with its reason
    fake_ui_value_text("rp.name", "Rafa");
    fake_ui_value_int("rp.reason", 1);
    fake_ui_value_text("rp.details", "said things");
    fake_ui_value_text("rp.more", "in the lobby");
    fake_ui_press("rp.send");
    PAGE("report", 0);
    WAIT((PAGE("report", 0), report()->has_open && !report()->busy));
    PAGE("report", 0);
    EXPECT_TEXT(g_text, "section \"Report Abuse\"\n"
                        "card rp.open \"A report is waiting\" \"Your report about Rafa (Hate speech or slurs) is waiting for the host's review.\" icon=shield info\n"
                        "text dim \"You can have one report waiting at a time.\"\nbutton rp.withdraw \"Withdraw\" danger\n"
                        "text ok \"Report about Rafa sent. The server's host will review it.\"\n");
    assert(!strcmp(report()->open.reported, "Rafa") && !strcmp(report()->open.reason, "hate"));
    LOBBY(0);
    HAS("row_action lb.report \"Report Abuse\" \"1 waiting\"\n");
    // the page again, later: asked of the server again, still there; a second report is the server's to refuse
    fake_ui_press("lb.report");
    LOBBY(0);
    assert(!strcmp(fake_ui_opened(), "report"));
    PAGE("report", 1);
    WAIT((PAGE("report", 0), !report()->busy));
    HAS("card rp.open ");
    assert(!strstr(g_text, "text ok"));
    WAIT(report_send("Rafa", "other", "", NULL));
    WAIT(!report()->busy);
    assert(report()->note == REPORT_E_ACTIVE && report()->has_open);
    assert(!report_send("Rafa", "rude", "", NULL) && !report_send("R a", "other", "", NULL));
    // withdrawn: the form again
    fake_ui_press("rp.withdraw");
    PAGE("report", 0);
    WAIT((PAGE("report", 0), !report()->has_open && !report()->busy));
    PAGE("report", 0);
    HAS("row_text rp.name \"Player\" \"\" cap=17");
    HAS("text ok \"Report withdrawn.\"\n");
    LOBBY(0);
    HAS("row_action lb.report \"Report Abuse\"\n");
    printf("pages: Report Abuse filled in from a player, the server's refusals, the report that waits, withdrawn\n");

    // ---- a match starts: a race is kept (the last 5, 48 hours), and Previous Races shows it
    ROSTER(ROSTER_EV_MATCH, "7_1_0_12_ab", {Cheat, "Turbo", 0}, {Ana, "Luz", 1}, {Rin, "", 0});
    assert(file_there(g_file));
    static RaceList shown;
    races_cached(&shown);
    assert(shown.n == 1 && !strcmp(shown.races[0].key, "7_1_0_12_ab") && !shown.races[0].nextendo && !strcmp(shown.races[0].server, host));
    char item[64], at[28];
    lobby_time_text(shown.races[0].time, at);
    snprintf(item, sizeof item, "rc.%s", shown.races[0].id);
    WAIT((RACES(1), strstr(g_text, item)));
    snprintf(want, sizeof want, "list_begin rc.list \"No online races in the last 48 hours. The players of your next online races will be listed here.\"\n"
             "list_item %s \"%s\" \"MKWRecompMP server" DOT "%s" DOT "Players: 3" DOT "Name changes: 1\" icon=flag badge=1\nlist_end\n"
             "row_action rc.clear \"Clear History\"\n", item, at, host);
    HAS(want);
    fake_ui_press(item);
    RACES(0);
    assert(!strcmp(fake_ui_opened(), "race"));
    PAGE("race", 1);
    snprintf(want, sizeof want, "section \"%s\"\ntext dim \"MKWRecompMP server" DOT "%s\"\ntext dim \"Match 7_1_0_12_ab\"\nsection \"PLAYERS" DOT "3\"\n"
             "list_begin rc.players\nlist_item rc.p0 \"Luz\" \"You\" icon=avatar\n"
             "list_item rc.p1 \"Turbo\" \"Used 2 names" DOT "Rafa" DOT "Turbo\" icon=avatar\nlist_item rc.p2 \"(no name)\" \"\" icon=avatar\nlist_end\n", at, host);
    EXPECT_TEXT(g_text, want);
    // a player of a saved race: the names with when they were seen, the races, the same two reports
    fake_ui_press("rc.p1");
    PAGE("race", 0);
    assert(!strcmp(fake_ui_opened(), "player"));
    PAGE("player", 1);
    snprintf(want, sizeof want, "section \"Turbo\"\ntext warn \"This player used 2 different names with the same Player ID.\"\n"
             "row_action pl.id \"Player ID\" \"%s\"\nsection \"NAMES" DOT "2\"\nlist_begin pl.names \"(no name)\"\nlist_item pl.n0 \"Rafa\" \"First seen ", Cheat);
    HAS(want);
    snprintf(want, sizeof want, "section \"RACES" DOT "1\"\nlist_begin pl.races\nlist_item pl.%s \"%s\" \"MKWRecompMP server" DOT "%s, as \\\"Turbo\\\"\"\nlist_end\n"
             "button pl.report \"Report to the Server's Host\" primary\n", shown.races[0].id, at, host);
    if (!strstr(g_text, want)) {   // the fake may write the quotes as they are
        snprintf(want, sizeof want, "section \"RACES" DOT "1\"\nlist_begin pl.races\nlist_item pl.%s \"%s\" \"MKWRecompMP server" DOT "%s, as \"Turbo\"\"\nlist_end\n"
                 "button pl.report \"Report to the Server's Host\" primary\n", shown.races[0].id, at, host);
        HAS(want);
    }
    fake_ui_press("pl.report");
    PAGE("player", 0);
    assert(!strcmp(fake_ui_opened(), "report"));
    PAGE("report", 1);
    WAIT((PAGE("report", 0), report()->loaded == 1 && !report()->busy));
    snprintf(want, sizeof want, "row_text rp.details \"Details\" \"Player ID %s. Names used: Rafa, Turbo\" cap=256", Cheat);
    HAS(want);
    HAS("row_text rp.name \"Player\" \"Turbo\"");
    // the same match said again is the same race; the next one is a second
    ROSTER(ROSTER_EV_MATCH, "7_1_0_12_ab", {Cheat, "Turbo", 0}, {Ana, "Luz", 1});
    ROSTER(ROSTER_EV_MATCH, "7_2_0_12_ab", {Cheat, "Turbo", 0}, {Ana, "Luz", 1});
    WAIT((RACES(0), races_cached(&shown), shown.n == 2));
    RACES(0);
    HAS(DOT "Players: 2" DOT "Name changes: 1\" icon=flag badge=1\n");
    assert(!strstr(fake_ui_last_log(), "Turbo") && !strstr(fake_ui_last_log(), Cheat));
    // Clear History: a second press, then nothing is left, on disk either
    fake_ui_press("rc.clear");
    RACES(0);
    RACES(0);
    HAS("row_action rc.clear \"Press again to clear\"\n");
    assert(file_there(g_file));
    fake_ui_press("rc.clear");
    RACES(0);
    WAIT((RACES(0), strstr(g_text, "list_begin rc.list \"History cleared\"\nlist_end\n")));
    assert(!file_there(g_file) && !strstr(g_text, "rc.clear"));
    PAGE("race", 0);
    HAS("text warn \"This race is no longer saved on this device.");
    PAGE("player", 0);
    HAS("text warn \"This player is no longer in the saved races.\"\n");
    // the player leaves online: the lobby is forgotten
    ROSTER(ROSTER_EV_LEFT, "", {Ana, "", 0});
    LOBBY(0);
    HAS("text dim \"You're not in an online lobby.");
    assert(lobby_known() == 0);
    assert(fake_ui_close() == 1 && friendsvc_threads() == 0 && online_core_threads() == 0);
    mkwmp_lobby_roster(ROSTER_EV_LEFT, "", NULL);   // told after the close: nothing breaks
    printf("pages: a match is a race kept, Previous Races, a race, its player, Clear History\n");
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 3 || strncmp(argv[1], "http://127.0.0.1:", 17)) {
        fprintf(stderr, "usage: test_lobby http://127.0.0.1:<port of tests/fake_seat.py> <an empty folder>\n");
        return 2;
    }
    g_server = argv[1];
    snprintf(g_root, sizeof g_root, "%s", argv[2]);
    nextendo_auth_set_origin("http://127.0.0.1:9");   // never the real provider
    nextendo_auth_set_data_dir(argv[2]);
    friendsvc_set_pace(20, 100);
    assert(lobby_time_parse("2026-11-27T12:00:00Z", &g_now));
    lobby_set_clock(test_clock);
    test_text();
    test_lobby();
    test_flags();
    test_lobby_report();
    test_race_per_match();
    test_last_5();
    test_48_hours();
    test_not_a_file();
    test_wrong_in_file();
    test_launcher_file();
    test_cannot_write();
    test_start();
    test_private();
    test_pages();
    printf("test_lobby: OK\n");
    return 0;
}
