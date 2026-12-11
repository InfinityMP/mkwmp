// Online > Previous Races and the page of one saved race: see page_lobby.h. The user's rule: the last 5 races, each
// for 48 hours, on this device only. The file is read on the online core's worker (when the entry or a page of it
// comes on screen, when the oldest race is due, at start); a build copies what was last read, only when it changed.
#include "page_lobby.h"

#include "../online/core.h"
#include "../plat.h"

#include <stdio.h>
#include <string.h>

#define DOT " \xC2\xB7 "   // " · "

// English, one table for the two pages (the menu language comes from strings.h).
static const struct {
    const char *title, *caption, *reading, *empty, *nextendo, *mkwmp, *row, *renamed, *clear, *clear_again, *clear_desc,
        *cleared, *race, *gone, *players, *you, *no_name, *used_names, *key;
} kRacesEn = {
    .title = K("races.title", "Previous Races"),
    .caption = K("races.caption", "The players of your online races: the last 5 races, kept for 48 hours on this device. Nothing is sent anywhere: "
               "you choose whether to copy a report."),
    .reading = K("races.reading", "Reading..."),
    .empty = K("races.empty", "No online races in the last 48 hours. The players of your next online races will be listed here."),
    .nextendo = "Nextendo Network",
    .mkwmp = K("races.mkwmp", "MKWRecompMP server"),
    .row = K("races.row", "Players: %d"),
    .renamed = K("races.renamed", "Name changes: %d"),
    .clear = K("races.clear", "Clear History"),
    .clear_again = K("races.clear_again", "Press again to clear"),
    .clear_desc = K("races.clear_desc", "Deletes every saved race from this device. This cannot be undone."),
    .cleared = K("races.cleared", "History cleared"),
    .race = K("races.race", "Race"),
    .gone = K("races.gone", "This race is no longer saved on this device. Only the last 5 races are kept, for 48 hours."),
    .players = K("races.players", "PLAYERS" DOT "%d"),
    .you = K("races.you", "You"),
    .no_name = K("races.no_name", "(no name)"),
    .used_names = K("races.used_names", "Used %d names"),
    .key = K("races.key", "Match %s"),
};
MKWMP_STR_TABLE(kRaces, kRacesEn)
#define kRaces (*kRaces_get_())

// ---- the file, on the core's worker
static int32_t g_reading;

static void said(int dropped) {   // counts only: the log goes into bug reports
    if (dropped > 0) online_core_log("previous races: %d races deleted (48 hours old, beyond the last %d, or unreadable)", dropped, RACES_MAX);
}

static void job_read(void *arg) {
    int dropped = 0;
    (void)arg;
    races_read(NULL, &dropped);
    said(dropped);
    plat_store(&g_reading, 0);
    ui_invalidate();
}

static void job_prune(void *arg) {   // at start: the last 5 races of the last 48 hours stay, and nothing else
    RacePrune pruned;
    (void)arg;
    races_prune(&pruned);
    if (pruned.dropped > 0 || pruned.files > 0)
        online_core_log("previous races: %d old races and %d old files deleted, %d races kept", pruned.dropped, pruned.files, pruned.kept);
    ui_invalidate();
}

static void job_clear(void *arg) {
    (void)arg;
    online_core_log("previous races: history cleared (%d races)", races_clear());
    ui_invalidate();
}

static void read_soon(void) {
    if (plat_cas(&g_reading, 1, 0) == 0 && !online_core_post(job_read, NULL)) plat_store(&g_reading, 0);
}

const RaceList *mkwmp_races_shown(int opened) {
    static RaceList L;   // the runtime's UI thread
    static uint64_t asked_due;
    int64_t due = races_next_due();
    if (opened) read_soon();
    else if (due && lobby_now_ms() >= due && plat_ms() - asked_due > 1000) asked_due = plat_ms(), read_soon();   // the rule, on view
    if (L.rev != races_rev() || !L.loaded) races_cached(&L);
    return &L;
}

static void network_label(const Race *r, char *out, size_t cap) {
    if (r->nextendo) snprintf(out, cap, "%s", kRaces.nextendo);
    else if (r->server[0]) snprintf(out, cap, "%s" DOT "%s", kRaces.mkwmp, r->server);
    else snprintf(out, cap, "%s", kRaces.mkwmp);
}

// ---- Online > Previous Races
static struct {
    char race[RACES_ID_CAP];   // the race the page "race" shows
    int confirm;               // Clear History was pressed once
    int cleared;
} P;   // the runtime's UI thread

void mkwmp_page_race_open(const char *race_id) {
    snprintf(P.race, sizeof P.race, "%s", race_id ? race_id : "");
    ui_open("race");
}

static void build_races(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    if (b->opened) P.confirm = P.cleared = 0;
    const RaceList *l = mkwmp_races_shown(b->opened);
    MkwUiIcon flag = ui_icon("flag");
    char at[28], network[LOBBY_SERVER_CAP + 32], detail[LOBBY_SERVER_CAP + 120], id[40];
    b->section(b, kRaces.title);
    b->text(b, MKW_UI_TONE_DIM, kRaces.caption);
    if (!l->loaded) {
        b->busy(b, kRaces.reading);
        return;
    }
    b->list_begin(b, "rc.list", P.cleared ? kRaces.cleared : kRaces.empty);
    const char *open = NULL;
    for (int i = 0; i < l->n; i++) {
        const Race *r = &l->races[i];
        int renamed = race_renamed(r);
        size_t k;
        lobby_time_text(r->time, at);
        network_label(r, network, sizeof network);
        k = (size_t)snprintf(detail, sizeof detail, "%s" DOT, network);
        k += (size_t)snprintf(detail + k, sizeof detail - k, kRaces.row, r->n);
        if (renamed) {
            k += (size_t)snprintf(detail + k, sizeof detail - k, DOT);
            snprintf(detail + k, sizeof detail - k, kRaces.renamed, renamed);
        }
        snprintf(id, sizeof id, "rc.%s", r->id);
        if (b->list_item(b, id, at, detail, &flag, renamed ? renamed : MKW_UI_BADGE_NONE, NULL, 0) == 1) open = r->id;
    }
    b->list_end(b);
    if (open) {
        mkwmp_page_race_open(open);
        return;
    }
    if (l->n > 0 && b->row_action(b, "rc.clear", P.confirm ? kRaces.clear_again : kRaces.clear, NULL, kRaces.clear_desc)) {
        if (!P.confirm) P.confirm = 1;   // no question in version 1 of the header: a second press
        else {
            P.confirm = 0, P.cleared = 1;
            online_core_post(job_clear, NULL);
        }
        ui_invalidate();
    }
}

// ---- the page "race"
static void build_race(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    const RaceList *l = mkwmp_races_shown(b->opened);
    const Race *r = NULL;
    char at[28], line[LOBBY_SERVER_CAP + 200], detail[1024], id[32];
    for (int i = 0; i < l->n && !r; i++)
        if (!strcmp(l->races[i].id, P.race)) r = &l->races[i];
    if (!r) {
        b->section(b, kRaces.race);
        if (!l->loaded) b->busy(b, kRaces.reading);
        else b->text(b, MKW_UI_TONE_WARN, kRaces.gone);
        return;
    }
    lobby_time_text(r->time, at);
    b->section(b, at);
    network_label(r, line, sizeof line);
    b->text(b, MKW_UI_TONE_DIM, line);
    if (r->key[0]) {
        snprintf(line, sizeof line, kRaces.key, r->key);
        b->text(b, MKW_UI_TONE_DIM, line);
    }
    snprintf(line, sizeof line, kRaces.players, r->n);
    b->section(b, line);
    b->list_begin(b, "rc.players", NULL);
    int open = -1;
    for (int i = 0; i < r->n; i++) {
        const RacePlayer *p = &r->players[i];
        size_t k = 0;
        detail[0] = 0;
        if (p->local) k = (size_t)snprintf(detail, sizeof detail, "%s", kRaces.you);
        if (p->n_names > 1) {
            k += (size_t)snprintf(detail + k, sizeof detail - k, "%s", k ? DOT : "");
            k += (size_t)snprintf(detail + k, sizeof detail - k, kRaces.used_names, p->n_names);
            for (int n = 0; n < p->n_names && k < sizeof detail; n++) k += (size_t)snprintf(detail + k, sizeof detail - k, DOT "%s", p->names[n].name);
            lobby_cut_chars(detail, 0x7fffffff);
        }
        snprintf(id, sizeof id, "rc.p%d", i);
        if (ui_person_item(b, id, p->name, p->name[0] ? p->name : kRaces.no_name, detail, mkwmp_player_picture(r->nextendo, p->uid, p->local), MKW_UI_TONE_NORMAL, NULL, 0) == 1)
            open = i;
    }
    b->list_end(b);
    if (open >= 0) mkwmp_page_player_open_race(r->players[open].uid);
}

// The runtime's folder for this mod's files of the player (MkwUiApi.data_dir, added within version 1 of mkw_ui.h:
// <player folder>/mod-data/<mod folder>). The header as vendored does not have it yet: 0, and the races stay in the
// folder used so far (MKWMP_DATA_DIR, else the user's data folder; online/races.h).
static int data_dir(char *out, size_t cap) {
    if (cap) out[0] = 0;
#ifdef MKW_UI_HAS
    const MkwUiApi *ui = ui_api();
    if (ui && MKW_UI_HAS(ui, MkwUiApi, data_dir) && ui->data_dir) return ui->data_dir(ui->ctx, out, cap) && out[0];
#endif
    return 0;
}

int mkwmp_page_races_register(int order) {
    memset(&P, 0, sizeof P);
    plat_store(&g_reading, 0);
    races_set_data_source(data_dir);
    int ok = ui_nav((MkwUiNavItem){.page = "online", .id = "races", UI_LABEL(kRacesEn.title), .icon = ui_icon("flag"), .order = order,
                                   .build = build_races});
    ok &= ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "race", UI_TITLE(kRacesEn.race), .build = build_race});
    online_core_post(job_prune, NULL);
    return ok;
}
