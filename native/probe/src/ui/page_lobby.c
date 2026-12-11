// Current Lobby and the page of one player, and the hooks' way into the mod's own lobby and race store: see
// page_lobby.h. A build copies the lobby (only when it changed) and formats text: no request, no file, no wait.
#include "page_lobby.h"

#include "../online/account.h"
#include "../online/core.h"
#include "../online/lobby.h"
#include "../online/nextendo_auth.h"
#include "../online/nx_friends.h"
#include "../online/report.h"
#include "../plat.h"
#include "avatar_pic.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
enum { OWN_CLIPBOARD = 1 };
#else
enum { OWN_CLIPBOARD = 0 };   // the runtime's SDL has it, not the mod
#endif
enum { UI_CLIPBOARD_MAX = 4095 };   // MkwUiApi.clipboard_set's limit

// The clipboard: the runtime's (MkwUiApi.clipboard_set, added within version 1 of mkw_ui.h) when it has one, else the
// system's, which the mod reaches on Windows only.
static int ui_clipboard(void) {
    const MkwUiApi *ui = ui_api();
    return ui && MKW_UI_HAS(ui, MkwUiApi, clipboard_set) && ui->clipboard_set;
}
static int can_copy(void) { return OWN_CLIPBOARD || ui_clipboard(); }
static int copy_text(const char *text) {
    const MkwUiApi *ui = ui_api();
    if (ui_clipboard() && strlen(text) <= UI_CLIPBOARD_MAX && ui->clipboard_set(ui->ctx, text)) return 1;
    return plat_clipboard_set(text);
}

#define DOT " \xC2\xB7 "   // " · "

// English, one table for the two pages (the menu language comes from strings.h).
static const struct {
    const char *title, *empty, *nextendo, *mkwmp, *players, *you, *no_name, *cheat_flag, *used_names, *report, *report_desc,
        *report_waiting, *player, *gone, *race_gone, *id, *id_desc, *id_copy_desc, *id_copied, *copy_failed, *warn, *cheat,
        *names, *first_seen, *seen, *races, *as, *host, *host_caption, *copy, *copy_nextendo, *copy_mkwmp, *copied,
        *copied_nextendo, *copied_mkwmp, *no_clipboard, *renamed_title, *renamed_body, *cheat_body, *cheat_low,
        *thunder_many, *thunder_early, *speed, *other;
} kLobbyEn = {
    .title = K("lobby.title", "Current Lobby"),
    .empty = K("lobby.empty", "You're not in an online lobby. While you play online, the players in your lobby are listed here."),
    .nextendo = "Nextendo Network",
    .mkwmp = K("lobby.mkwmp", "MKWRecompMP server"),
    .players = K("lobby.players", "PLAYERS" DOT "%d"),
    .you = K("lobby.you", "You"),
    .no_name = K("lobby.no_name", "(no name)"),
    .cheat_flag = K("lobby.cheat_flag", "Suspicious behavior"),
    .used_names = K("lobby.used_names", "Used %d names"),
    .report = K("lobby.report", "Report Abuse"),
    .report_desc = K("lobby.report_desc", "Report a player to the host of the server you play on."),
    .report_waiting = K("lobby.report_waiting", "1 waiting"),
    .player = K("lobby.player", "Player"),
    .gone = K("lobby.gone", "This player is no longer in your lobby."),
    .race_gone = K("lobby.race_gone", "This player is no longer in the saved races."),
    .id = K("lobby.id", "Player ID"),
    .id_desc = K("lobby.id_desc", "Given by the server. It stays the same when the player changes their name."),
    .id_copy_desc = K("lobby.id_copy_desc", "Given by the server. It stays the same when the player changes their name. Press to copy it."),
    .id_copied = K("lobby.id_copied", "Player ID copied"),
    .copy_failed = K("lobby.copy_failed", "Could not copy to the clipboard"),
    .warn = K("lobby.warn", "This player used %d different names with the same Player ID."),
    .cheat = K("lobby.cheat", "The cheat checks flagged this player in this online session:"),
    .names = K("lobby.names", "NAMES" DOT "%d"),
    .first_seen = K("lobby.first_seen", "First seen %s"),
    .seen = K("lobby.seen", "First seen %s" DOT "Last seen %s"),
    .races = K("lobby.races", "RACES" DOT "%d"),
    .as = K("lobby.as", "%s, as %s"),
    .host = K("lobby.host", "Report to the Server's Host"),
    .host_caption = K("lobby.host_caption", "Opens Report Abuse with this player's name and Player ID filled in. You choose whether to send it."),
    .copy = K("lobby.copy", "Copy Report"),
    .copy_nextendo = K("lobby.copy_nextendo", "Copies a text report (Player ID, names, times) to the clipboard. Send it to Nextendo staff. Nothing is sent "
                     "automatically."),
    .copy_mkwmp = K("lobby.copy_mkwmp", "Copies a text report (Player ID, names, times) to the clipboard. Send it to the host of the server. Nothing "
                  "is sent automatically."),
    .copied = K("lobby.copied", "Report copied."),
    .copied_nextendo = K("lobby.copied_nextendo", "Report copied. Paste it in a message to Nextendo staff."),
    .copied_mkwmp = K("lobby.copied_mkwmp", "Report copied. Paste it in a message to the host of %s."),
    .no_clipboard = K("lobby.no_clipboard", "A report to copy needs the clipboard, which this version of the game does not give the mod."),
    .renamed_title = K("lobby.renamed_title", "%s changed their name"),
    .renamed_body = K("lobby.renamed_body", "Now %s, with the same Player ID. Open Current Lobby to report it."),
    .cheat_body = K("lobby.cheat_body", "Suspicious behavior: %s"),
    .cheat_low = K("lobby.cheat_low", "%s: something unusual (Debug mode)"),
    .thunder_many = K("lobby.thunder_many", "Used %d Lightning within %d seconds; the game allows %d."),
    .thunder_early = K("lobby.thunder_early", "Used Lightning %d seconds into the race; the game gives none before %d seconds."),
    .speed = K("lobby.speed", "Drove faster than the game allows for %d seconds."),
    .other = K("lobby.other", "The cheat checks saw this: %s."),
};
MKWMP_STR_TABLE(kLobby, kLobbyEn)
#define kLobby (*kLobby_get_())

// ---- what both pages and the hooks need
int mkwmp_lobby_debug(void) {
    static int32_t known;   // 0: not asked; 1: off; 2: on
    int32_t v = plat_load(&known);
    if (!v) {
        char text[8] = "";
        v = plat_getenv("MKWMP_TRACE_EDGES", text, sizeof text) && !strcmp(text, "1") ? 2 : 1;
        plat_store(&known, v);
    }
    return v == 2;
}

void mkwmp_cheat_line(const LobbyFlag *f, char *out, size_t cap) {
    if (!strcmp(f->rule, "I3") && f->item == LOBBY_ITEM_LIGHTNING) snprintf(out, cap, kLobby.thunder_many, f->count, f->seconds, f->limit);
    else if (!strcmp(f->rule, "I5") && f->item == LOBBY_ITEM_LIGHTNING) snprintf(out, cap, kLobby.thunder_early, f->count, f->limit);
    else if (!strcmp(f->rule, "S1") || !strcmp(f->rule, "S2")) {
        int seconds = f->seconds > 0 ? f->seconds : f->count / 60;
        snprintf(out, cap, kLobby.speed, seconds > 1 ? seconds : 1);
    } else snprintf(out, cap, kLobby.other, f->detail);
}

int mkwmp_report_offered(void) {
    NxView nx;
    OnlineSnapshot s;
    nextendo_view(&nx);
    online_core_snapshot(&s);
    return nx.loaded && nx.play_on == NX_PLAY_MKWMP && s.server[0];
}

int mkwmp_can_report_to_host(int nextendo, const char *server, const char *name, int local) {
    OnlineSnapshot s;
    char host[300];
    if (local || nextendo || !mkwmp_report_offered()) return 0;
    online_core_snapshot(&s);
    if (!s.name[0] || !s.has_pin || !s.consent || !seatapi_name_ok(name) || lobby_ci_equal(name, s.name)) return 0;
    account_server_host(s.server, host, sizeof host);
    return host[0] && lobby_ci_equal(server ? server : "", host);
}

uint32_t mkwmp_player_picture(int nextendo, const char *uid, int local) {
    char account[17] = "";
    if (!nextendo) return 0;
    int64_t pid = local ? nextendo_self(account) : uid && uid[0] ? nx_friends_pid_of_account(uid) : 0;
    return pid > 0 ? avatar_texture(pid) : 0;
}

// "Nextendo Network", or "MKWRecompMP server · mkw.example.net".
static void network_label(int nextendo, const char *server, char *out, size_t cap) {
    if (nextendo) snprintf(out, cap, "%s", kLobby.nextendo);
    else if (server[0]) snprintf(out, cap, "%s" DOT "%s", kLobby.mkwmp, server);
    else snprintf(out, cap, "%s", kLobby.mkwmp);
}

// What a row says of a player: "You", "Suspicious behavior", or "Used 3 names · a · b · c".
static void row_detail(int local, int cheat, const LobbyName *names, int n_names, char *out, size_t cap) {
    size_t k = 0;
    out[0] = 0;
#define ADD(...) (k += k < cap ? (size_t)snprintf(out + k, cap - k, __VA_ARGS__) : 0)
    if (local) ADD("%s", kLobby.you);
    if (cheat) ADD("%s%s", k ? DOT : "", kLobby.cheat_flag);
    else if (n_names > 1) {
        ADD("%s", k ? DOT : "");
        ADD(kLobby.used_names, n_names);
        for (int i = 0; i < n_names && k < cap; i++) ADD(DOT "%s", names[i].name);
    }
#undef ADD
    lobby_cut_chars(out, 0x7fffffff);   // a cut never leaves half a character
}

// ---- the hooks' side: rosters and flags, in the process (rosterhook.c's and achook.c's worker threads)
static PlatLock g_feed = PLAT_LOCK_INIT;   // one roster or flag at a time
static LobbyView g_fed;                    // g_feed held
static struct { char key[12]; int count; } g_flag_counts[32];

static void network_now(int *nextendo, char *server, size_t cap) {
    NxView nx;
    OnlineSnapshot s;
    nextendo_view(&nx);
    online_core_snapshot(&s);
    *nextendo = nx.loaded ? nx.play_on == NX_PLAY_NEXTENDO : 0;
    account_server_host(*nextendo ? NX_ORIGIN : s.server, server, cap);
}

void mkwmp_lobby_roster(int event, const char *key, const Roster *r) {
    LobbyRow rows[LOBBY_MEMBERS_MAX];
    LobbyOutcome o;
    char server[LOBBY_SERVER_CAP];
    int nextendo, n = 0;
    for (; r && event != ROSTER_EV_LEFT && n < r->count && n < LOBBY_MEMBERS_MAX; n++)
        rows[n] = (LobbyRow){.uid = r->rows[n].uid, .name = r->rows[n].name, .local = r->rows[n].local};
    network_now(&nextendo, server, sizeof server);
    plat_lock(&g_feed);
    lobby_apply(event == ROSTER_EV_LEFT ? LOBBY_EV_LEFT : event == ROSTER_EV_MATCH ? LOBBY_EV_MATCH : LOBBY_EV_CHANGE, rows, n,
                nextendo, server, &o);
    RaceOutcome race = {0};
    if (o.match) {   // Previous Races: who raced, the last 5 races, 48 hours
        lobby_view(&g_fed);
        races_record(&g_fed, key, &race);
    }
    plat_unlock(&g_feed);
    // Counts only: the log goes into bug reports.
    if (o.started) online_core_log("lobby: an online session started (%d players)", o.members);
    if (o.match) online_core_log("lobby: a match started (%d players)", o.members);
    if (o.ended) online_core_log("lobby: the online session ended");
    if (o.dropped > 0 && (o.started || o.match)) online_core_log("lobby: %d members without an id were left out", o.dropped);
    if (race.saved && race.dropped > 0)
        online_core_log("previous races: %d older races deleted (the last %d are kept, 48 hours)", race.dropped, RACES_MAX);
    if (race.save_failed) online_core_log("previous races: the race could not be saved");
    // Said at once, so the player can report it while it happens.
    for (int i = 0; i < o.n_renames && i < LOBBY_RENAMES_MAX; i++) {
        char title[160], body[200];
        snprintf(title, sizeof title, kLobby.renamed_title, o.renames[i].before);
        snprintf(body, sizeof body, kLobby.renamed_body, o.renames[i].now);
        ui_toast(MKW_UI_TONE_WARN, NULL, title, body);
    }
    if (o.n_renames > 0) online_core_log("lobby: %d player(s) showed another name under the same id", o.n_renames);
    if (o.changed || race.saved) ui_invalidate();
}

void mkwmp_lobby_flag(const AcFlagOut *f) {
    static LobbyMember member;   // g_feed held
    char key[12], line[300], title[160], body[360];
    int count = 0, taken, high;
    if (!f || !f->rule) return;
    high = f->high != 0;
    snprintf(key, sizeof key, "%.4s %s", f->rule, high ? "high" : "low");
    plat_lock(&g_feed);
    taken = lobby_flag(&(LobbyFlagIn){.uid = f->uid, .rule = f->rule, .detail = f->detail, .race = f->race, .high = high,
                                      .item = f->item, .count = f->count, .limit = f->limit, .seconds = f->seconds,
                                      .speed = f->speed, .bound = f->bound}, &member);
    for (size_t i = 0; i < sizeof g_flag_counts / sizeof g_flag_counts[0]; i++) {
        if (g_flag_counts[i].key[0] && strcmp(g_flag_counts[i].key, key)) continue;
        memcpy(g_flag_counts[i].key, key, sizeof key);
        count = ++g_flag_counts[i].count;
        break;
    }
    if (taken) {
        mkwmp_cheat_line(&member.flags[member.n_flags - 1], line, sizeof line);
        snprintf(title, sizeof title, high ? "%s" : kLobby.cheat_low, member.name[0] ? member.name : kLobby.no_name);
        if (high) snprintf(body, sizeof body, kLobby.cheat_body, line);   // the player, then "Suspicious behavior: <reason>"
        else snprintf(body, sizeof body, "%s", line);
    }
    plat_unlock(&g_feed);
    // Rules and counts only: the log goes into bug reports.
    online_core_log("cheat check: %s (%d this session)%s", key, count,
                    taken ? "" : ", not taken (not in the lobby, this console's player, or said already)");
    if (!taken || (!high && !mkwmp_lobby_debug())) return;
    ui_toast(high ? MKW_UI_TONE_WARN : MKW_UI_TONE_INFO, NULL, title, body);
    ui_invalidate();
}

// ---- Online > Current Lobby
static LobbyView V;   // the runtime's UI thread: copied again only when the lobby changed
static int g_have;

static const LobbyView *view_now(void) {
    if (!g_have || V.rev != lobby_rev()) lobby_view(&V), g_have = 1;
    return &V;
}

static void build_lobby(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    const LobbyView *v = view_now();
    char line[LOBBY_SERVER_CAP + 64], detail[1024], id[32];
    b->section(b, kLobby.title);
    if (!v->in_lobby) {
        b->text(b, MKW_UI_TONE_DIM, kLobby.empty);
    } else {
        network_label(v->nextendo, v->server, line, sizeof line);
        b->text(b, MKW_UI_TONE_DIM, line);
        snprintf(line, sizeof line, kLobby.players, v->n);
        b->section(b, line);
        b->list_begin(b, "lb.list", NULL);
        const char *open = NULL;
        for (int i = 0; i < v->n; i++) {
            const LobbyMember *m = &v->members[i];
            row_detail(m->local, lobby_flags_shown(m, mkwmp_lobby_debug()) > 0, m->names, m->n_names, detail, sizeof detail);
            snprintf(id, sizeof id, "lb.%s", m->id);
            const char *shown = m->name[0] ? m->name : kLobby.no_name;
            if (ui_person_item(b, id, m->name, shown, detail, mkwmp_player_picture(v->nextendo, m->uid, m->local), MKW_UI_TONE_NORMAL, NULL, 0) == 1)
                open = m->id;
        }
        b->list_end(b);
        if (open) mkwmp_page_player_open_member(open);
    }
    if (mkwmp_report_offered()) {
        ReportView rv;
        report_view(&rv);
        if (b->row_action(b, "lb.report", kLobby.report, rv.has_open ? kLobby.report_waiting : NULL, kLobby.report_desc))
            mkwmp_page_report_open(NULL, NULL);
    }
}

// ---- the page "player"
enum { FROM_NONE, FROM_LOBBY, FROM_RACES };
enum { NOTE_NONE, NOTE_ID_COPIED, NOTE_REPORT_COPIED, NOTE_COPY_FAILED };
static struct {
    int from;
    char handle[12];                  // FROM_LOBBY
    char uid[LOBBY_UID_CAP];          // FROM_RACES
    char last_name[LOBBY_NAME_CAP];   // the name last shown, once they are gone
    int note;
    char note_server[LOBBY_SERVER_CAP];
    int note_nextendo;
} P;   // the runtime's UI thread

void mkwmp_page_player_open_member(const char *handle) {
    memset(&P, 0, sizeof P);
    P.from = FROM_LOBBY;
    snprintf(P.handle, sizeof P.handle, "%s", handle ? handle : "");
    ui_open("player");
}

void mkwmp_page_player_open_race(const char *uid) {
    memset(&P, 0, sizeof P);
    P.from = FROM_RACES;
    snprintf(P.uid, sizeof P.uid, "%s", uid ? uid : "");
    ui_open("player");
}

static void copy_note(int ok, int nextendo, const char *server) {
    P.note = ok ? NOTE_REPORT_COPIED : NOTE_COPY_FAILED;
    P.note_nextendo = nextendo;
    snprintf(P.note_server, sizeof P.note_server, "%s", server);
    ui_invalidate();
}

static void note_line(const MkwUiBuilder *b) {
    char line[LOBBY_SERVER_CAP + 80];
    if (P.note == NOTE_ID_COPIED) b->text(b, MKW_UI_TONE_OK, kLobby.id_copied);
    else if (P.note == NOTE_COPY_FAILED) b->text(b, MKW_UI_TONE_ERROR, kLobby.copy_failed);
    else if (P.note == NOTE_REPORT_COPIED) {
        if (P.note_nextendo) snprintf(line, sizeof line, "%s", kLobby.copied_nextendo);
        else if (P.note_server[0]) snprintf(line, sizeof line, kLobby.copied_mkwmp, P.note_server);
        else snprintf(line, sizeof line, "%s", kLobby.copied);
        b->text(b, MKW_UI_TONE_OK, line);
    }
}

static void id_row(const MkwUiBuilder *b, const char *uid) {
    int copy = can_copy();
    if (b->row_action(b, "pl.id", kLobby.id, uid, copy ? kLobby.id_copy_desc : kLobby.id_desc) && copy) {
        P.note = copy_text(uid) ? NOTE_ID_COPIED : NOTE_COPY_FAILED;
        ui_invalidate();
    }
}

static char g_text[24 * 1024];   // a report to copy (the UI thread's)

static void build_player_lobby(const MkwUiBuilder *b) {
    const LobbyView *v = view_now();
    const LobbyMember *m = NULL;
    char line[400], at[28];
    for (int i = 0; i < v->n && !m; i++)
        if (!strcmp(v->members[i].id, P.handle)) m = &v->members[i];
    if (m && m->name[0]) snprintf(P.last_name, sizeof P.last_name, "%s", m->name);
    b->section(b, m ? (m->name[0] ? m->name : kLobby.no_name) : P.last_name[0] ? P.last_name : kLobby.player);
    if (!m) {   // they left the lobby (or the player left online): nothing is kept of them
        b->text(b, MKW_UI_TONE_WARN, kLobby.gone);
        return;
    }
    if (m->local) b->text(b, MKW_UI_TONE_DIM, kLobby.you);
    int debug = mkwmp_lobby_debug();
    if (lobby_flags_shown(m, debug) > 0) {
        b->text(b, MKW_UI_TONE_WARN, kLobby.cheat);
        for (int i = 0; i < m->n_flags; i++) {
            if (!m->flags[i].high && !debug) continue;
            mkwmp_cheat_line(&m->flags[i], line, sizeof line);
            b->text(b, m->flags[i].high ? MKW_UI_TONE_WARN : MKW_UI_TONE_DIM, line);
        }
    }
    if (lobby_renamed(m)) {
        snprintf(line, sizeof line, kLobby.warn, m->n_names);
        b->text(b, MKW_UI_TONE_WARN, line);
    }
    id_row(b, m->uid);
    snprintf(line, sizeof line, kLobby.names, m->n_names);
    b->section(b, line);
    b->list_begin(b, "pl.names", kLobby.no_name);
    for (int i = 0; i < m->n_names; i++) {
        char id[24];
        lobby_time_text(m->names[i].first, at);
        snprintf(line, sizeof line, kLobby.first_seen, at);
        snprintf(id, sizeof id, "pl.n%d", i);
        b->list_item(b, id, m->names[i].name, line, NULL, MKW_UI_BADGE_NONE, NULL, 0);
    }
    b->list_end(b);
    if (m->local) return;   // nobody reports themselves
    if (mkwmp_can_report_to_host(v->nextendo, v->server, m->name, m->local)) {
        if (b->button(b, "pl.report", kLobby.host, MKW_UI_BUTTON_PRIMARY)) {
            lobby_report_brief(m, SEATAPI_REPORT_DETAILS_MAX, g_text, sizeof g_text);
            mkwmp_page_report_open(m->name, g_text);
            return;
        }
        b->text(b, MKW_UI_TONE_DIM, kLobby.host_caption);
    }
    if (!can_copy()) {
        b->text(b, MKW_UI_TONE_DIM, kLobby.no_clipboard);
    } else if (b->row_action(b, "pl.copy", kLobby.copy, NULL, v->nextendo ? kLobby.copy_nextendo : kLobby.copy_mkwmp)) {
        // the report goes to the clipboard and nowhere else: the line says who to send it to
        lobby_report_text(v, m, mkwmp_ui_version(), lobby_now_ms(), g_text, sizeof g_text);
        copy_note(copy_text(g_text), v->nextendo, v->server);
    }
    note_line(b);
}

static void build_player_races(const MkwUiBuilder *b) {
    static RacePlayerHistory H;   // the UI thread's
    const RaceList *l = mkwmp_races_shown(b->opened);
    char line[400], first[28], last[28], shown[LOBBY_NAME_CAP + 4];
    int found = l->loaded && races_player(l, P.uid, &H);
    if (found) {
        const RacePlayer *latest = &l->races[H.sightings[0].race].players[H.sightings[0].player];
        if (latest->name[0]) snprintf(P.last_name, sizeof P.last_name, "%s", latest->name);
        b->section(b, latest->name[0] ? latest->name : kLobby.no_name);
    } else {
        b->section(b, P.last_name[0] ? P.last_name : kLobby.player);
    }
    if (!l->loaded) return;
    if (!found) {
        b->text(b, MKW_UI_TONE_WARN, kLobby.race_gone);
        return;
    }
    const Race *newest = &l->races[H.sightings[0].race];
    const RacePlayer *latest = &newest->players[H.sightings[0].player];
    if (H.local) b->text(b, MKW_UI_TONE_DIM, kLobby.you);
    if (H.n_names > 1) {
        snprintf(line, sizeof line, kLobby.warn, H.n_names);
        b->text(b, MKW_UI_TONE_WARN, line);
    }
    id_row(b, H.uid);
    snprintf(line, sizeof line, kLobby.names, H.n_names);
    b->section(b, line);
    b->list_begin(b, "pl.names", kLobby.no_name);
    for (int i = 0; i < H.n_names; i++) {
        char id[24];
        lobby_time_text(H.names[i].first, first);
        lobby_time_text(H.names[i].last, last);
        snprintf(line, sizeof line, kLobby.seen, first, last);
        snprintf(id, sizeof id, "pl.n%d", i);
        b->list_item(b, id, H.names[i].name, line, NULL, MKW_UI_BADGE_NONE, NULL, 0);
    }
    b->list_end(b);
    snprintf(line, sizeof line, kLobby.races, H.n_sightings);
    b->section(b, line);
    b->list_begin(b, "pl.races", NULL);
    const char *open = NULL;
    for (int i = 0; i < H.n_sightings; i++) {
        const Race *race = &l->races[H.sightings[i].race];
        const RacePlayer *as = &race->players[H.sightings[i].player];
        char id[40], network[LOBBY_SERVER_CAP + 32];
        network_label(race->nextendo, race->server, network, sizeof network);
        if (as->name[0]) snprintf(shown, sizeof shown, "\"%s\"", as->name);
        else snprintf(shown, sizeof shown, "%s", kLobby.no_name);
        snprintf(line, sizeof line, kLobby.as, network, shown);
        lobby_time_text(race->time, first);
        snprintf(id, sizeof id, "pl.%s", race->id);
        if (b->list_item(b, id, first, line, NULL, MKW_UI_BADGE_NONE, NULL, 0) == 1) open = race->id;
    }
    b->list_end(b);
    if (open) {
        mkwmp_page_race_open(open);
        return;
    }
    if (H.local) return;
    if (mkwmp_can_report_to_host(newest->nextendo, newest->server, latest->name, H.local)) {
        if (b->button(b, "pl.report", kLobby.host, MKW_UI_BUTTON_PRIMARY)) {
            races_report_brief(&H, SEATAPI_REPORT_DETAILS_MAX, g_text, sizeof g_text);
            mkwmp_page_report_open(latest->name, g_text);
            return;
        }
        b->text(b, MKW_UI_TONE_DIM, kLobby.host_caption);
    }
    if (!can_copy()) {
        b->text(b, MKW_UI_TONE_DIM, kLobby.no_clipboard);
    } else if (b->row_action(b, "pl.copy", kLobby.copy, NULL, newest->nextendo ? kLobby.copy_nextendo : kLobby.copy_mkwmp)) {
        races_report_text(l, &H, mkwmp_ui_version(), g_text, sizeof g_text);
        copy_note(copy_text(g_text), newest->nextendo, newest->server);
    }
    note_line(b);
}

static void build_player(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    if (b->opened) P.note = NOTE_NONE;
    if (P.from == FROM_LOBBY) build_player_lobby(b);
    else if (P.from == FROM_RACES) build_player_races(b);
    else {
        b->section(b, kLobby.player);
        b->text(b, MKW_UI_TONE_DIM, kLobby.gone);
    }
}

int mkwmp_page_lobby_register(int lobby_order, int races_order) {
    memset(&P, 0, sizeof P);
    g_have = 0;
    int ok = ui_nav((MkwUiNavItem){.page = "online", .id = "lobby", UI_LABEL(kLobbyEn.title), .icon = ui_icon("friends"),
                                   .order = lobby_order, .build = build_lobby});
    ok &= ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "player", UI_TITLE(kLobbyEn.player), .build = build_player});
    ok &= mkwmp_page_races_register(races_order);
    ok &= mkwmp_page_report_register();
    return ok;
}
