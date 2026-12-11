// Options > Servers and the page "hidden-servers": see page_servers.h. A build only copies servers_view and formats text;
// what the player does is a call into online/servers.c, which queues the work on the core's worker. UI state kept here
// (the page's own, on the UI thread): how many rows are shown, the text of the two address fields, the last notice.
#include "page_servers.h"

#include "../online/core.h"
#include "../online/nextendo_auth.h"
#include "../online/servers.h"
#include "page_nextendo.h"
#include "ui.h"

#include <stdio.h>
#include <string.h>

// English, one table per page (the menu language comes from strings.h).
static const struct {
    const char *title, *provider_title, *provider, *provider_desc, *provider_mkwmp, *provider_nextendo, *loading, *in_game, *connected, *offline, *disconnect, *closest, *closest_desc, *address, *address_hint,
        *address_desc, *use_typed, *list_title, *none, *none_off, *all_hidden, *not_listed_in_game, *more, *more_count,
        *refresh, *refresh_desc, *hidden_row, *hidden_desc, *beholder, *beholder_hint, *beholder_desc, *beholder_bad, *use,
        *hide, *in_use, *no_answer, *measuring, *players, *players_queue, *ms;
    const char *note[5];       // by SERVERS_NOTE_*
    const char *typed[7];      // by SERVERS_TYPED_*
    const char *notice[5];     // by Notice
} kServersEn = {
    .title = K("servers.title", "Servers"),
    .provider_title = K("servers.provider_title", "Choose your provider"),
    .provider = K("servers.provider", "Provider"),
    .provider_desc = K("servers.provider_desc", "Where the game goes online: community servers with a gamertag and a PIN, or Nextendo Network with your Nextendo account."),
    .provider_mkwmp = "Infinity",
    .provider_nextendo = "Nextendo",
    .loading = K("servers.loading", "Looking for servers..."),
    .in_game = K("servers.in_game", "The server is chosen in the start screen. The game cannot change servers while it runs."),
    .connected = K("servers.connected", "Playing on: %s"),
    .offline = K("servers.offline", "No server chosen: you play offline."),
    .disconnect = K("servers.disconnect", "Disconnect"),
    .closest = K("servers.closest", "Show closest to me"),
    .closest_desc = K("servers.closest_desc", "Measures the delay to each server to show the nearest first. Your location is never used."),
    .address = K("servers.address", "Server address"),
    .address_hint = K("servers.address_hint", "host:port or https://..."),
    .address_desc = K("servers.address_desc", "The address of a server that is not listed. It is asked who it is before you can use it."),
    .use_typed = K("servers.use_typed", "Use this server"),
    .list_title = K("servers.list_title", "Listed servers"),
    .none = K("servers.none", "No server is listed right now. Type an address instead."),
    .none_off = K("servers.none_off", "The announcer address cannot be asked (https, or http on this PC or the local network). Type a server "
                "address instead."),
    .all_hidden = K("servers.all_hidden", "Every listed server is hidden. Show one again in Hidden servers, or type an address."),
    .not_listed_in_game = K("servers.not_listed_in_game", "The list is read in the start screen."),
    .more = K("servers.more", "Show more"),
    .more_count = K("servers.more_count", "%d more servers"),
    .refresh = K("servers.refresh", "Refresh the list"),
    .refresh_desc = K("servers.refresh_desc", "Reads the announcer's list again and measures the servers."),
    .hidden_row = K("servers.hidden_row", "Hidden servers"),
    .hidden_desc = K("servers.hidden_desc", "Servers you took out of the list on this device."),
    .beholder = K("servers.beholder", "Announcer address"),
    .beholder_hint = K("servers.beholder_hint", "empty: the default"),
    .beholder_desc = K("servers.beholder_desc", "The small directory MKWRecompMP servers announce themselves to. Leave it empty unless you run your own."),
    .beholder_bad = K("servers.beholder_bad", "That address cannot be used: https, or http on this PC or the local network."),
    .use = K("servers.use", "Use"),
    .hide = K("servers.hide", "Hide"),
    .in_use = K("servers.in_use", "In use"),
    .no_answer = K("servers.no_answer", "no answer"),
    .measuring = "...",
    .players = K("servers.players", "%d/%d playing"),
    .players_queue = K("servers.players_queue", "%d/%d, %d in queue"),
    .ms = K("servers.ms", "%d ms"),
    .note = {"", K("servers.note.1", "The list could not be read right now: the last good list is shown."), K("servers.note.2", "The announcer's answer was not a server list."),
             K("servers.note.3", "The announcer's list is too large."), K("servers.note.4", "The hidden list could not be saved on this device.")},
    .typed = {"", K("servers.typed.1", "Asking the server..."), K("servers.typed.2", "This is an MKWRecompMP server."), K("servers.typed.3", "That is not a server address."),
              K("servers.typed.4", "Nothing answered at that address."), K("servers.typed.5", "That address answered, but it is not an MKWRecompMP server."),
              K("servers.typed.6", "This MKWRecompMP server is too old to play on.")},
    .notice = {"", K("servers.notice.1", "You are connected to this server. Disconnect before hiding it."), K("servers.notice.locked", "Online play started with this setup: start the game again to change it."),
               K("servers.notice.3", "That server is not in the list any more."), K("servers.notice.4", "That address cannot be used.")},
};
MKWMP_STR_TABLE(kServers, kServersEn)
#define kServers (*kServers_get_())

static const struct {
    const char *title, *caption, *empty, *show, *in_game;
} kHiddenEn = {
    .title = K("hidden.title", "Hidden servers"),
    .caption = K("hidden.caption", "Servers you took out of the list on this device. The choice stays here: it is not sent anywhere."),
    .empty = K("hidden.empty", "No server is hidden."),
    .show = K("hidden.show", "Show again"),
    .in_game = K("hidden.in_game", "The server list is managed in the start screen."),
};
MKWMP_STR_TABLE(kHidden, kHiddenEn)
#define kHidden (*kHidden_get_())

enum { NOTICE_NONE, NOTICE_IN_USE, NOTICE_LOCKED, NOTICE_NO_SUCH, NOTICE_BAD };

// The page's state: the UI thread only.
static struct {
    int limit;                 // rows shown now
    int notice;
    char typed[256];           // the address field
    char beholder[256];        // the announcer field
    int beholder_bad, beholder_synced;   // synced: the field holds the setting (read by the worker, so not at once)
    int provider_pending;      // the choice just made, until the setting shows it; -1 none
    int active;                // the MKWMP content was built since the page opened or the provider changed
} P = {.limit = SERVERS_PAGE_SIZE, .provider_pending = -1};

static ServersView V;          // the copy a build works on (one build at a time)

static int notice_of(int result) {
    switch (result) {
    case SERVERS_IN_USE: return NOTICE_IN_USE;
    case SERVERS_LOCKED: return NOTICE_LOCKED;
    case SERVERS_NO_SUCH: return NOTICE_NO_SUCH;
    case SERVERS_BAD_ADDRESS: return NOTICE_BAD;
    default: return NOTICE_NONE;
    }
}

static void detail_of(const ServerRow *r, int closest, char *out, size_t cap) {
    char parts[6][96];
    int n = 0;
    out[0] = 0;
    if (r->in_use) snprintf(parts[n++], sizeof parts[0], "%s", kServers.in_use);
    if (closest) {
        if (r->online == 1 && r->latency_ms >= 0) snprintf(parts[n++], sizeof parts[0], kServers.ms, r->latency_ms);
        else if (r->online == 0) snprintf(parts[n++], sizeof parts[0], "%s", kServers.no_answer);
        else snprintf(parts[n++], sizeof parts[0], "%s", kServers.measuring);
    }
    if (r->region[0]) snprintf(parts[n++], sizeof parts[0], "%s", r->region);
    if (r->version[0]) snprintf(parts[n++], sizeof parts[0], "v%s", r->version);
    if (r->host[0]) snprintf(parts[n++], sizeof parts[0], "%s", r->host);
    if (r->capacity > 0) {
        if (r->queued > 0) snprintf(parts[n++], sizeof parts[0], kServers.players_queue, r->seated, r->capacity, r->queued);
        else snprintf(parts[n++], sizeof parts[0], kServers.players, r->seated, r->capacity);
    }
    size_t used = 0;
    for (int i = 0; i < n && used + 1 < cap; i++) {
        int w = snprintf(out + used, cap - used, "%s%s", i ? " \xC2\xB7 " : "", parts[i]);   // " · "
        if (w < 0 || (size_t)w >= cap - used) break;
        used += (size_t)w;
    }
}
// ---- Options > Servers
static void servers_content(const MkwUiBuilder *b, int fresh) {
    const int game = mkwmp_setup_locked(b);   // the game went online with it: fixed this run
    char line[512];
    if (fresh) {
        P.limit = SERVERS_PAGE_SIZE, P.notice = NOTICE_NONE;
        P.typed[0] = 0;
        servers_check("");
        P.beholder[0] = 0, P.beholder_bad = P.beholder_synced = 0;
        if (game) servers_load();   // the files only: the game contacts no server to measure it
        else servers_refresh();
    } else if (!game) {
        servers_poll();
    }
    servers_view(&V, P.limit);
    if (!P.beholder_synced && V.loaded) snprintf(P.beholder, sizeof P.beholder, "%s", V.beholder), P.beholder_synced = 1;

    if (V.selected[0]) snprintf(line, sizeof line, kServers.connected, V.selected);
    else snprintf(line, sizeof line, "%s", kServers.offline);
    b->text(b, MKW_UI_TONE_NORMAL, line);
    if (P.notice != NOTICE_NONE) b->text(b, MKW_UI_TONE_WARN, kServers.notice[P.notice]);

    if (game) b->disabled(b, 1);
    if (V.selected[0] && b->button(b, "srv.disconnect", kServers.disconnect, MKW_UI_BUTTON_NORMAL))
        P.notice = notice_of(servers_disconnect());

    int closest = V.closest;
    if (b->row_toggle(b, "srv.closest", kServers.closest, kServers.closest_desc, &closest)) servers_set_closest(closest);

    // an address of a server that is not listed
    if (b->row_text(b, "srv.address", kServers.address, kServers.address_hint, P.typed, (int)sizeof P.typed, 0) |
        ui_paste(b, "srv.address.paste", P.typed, (int)sizeof P.typed)) {
        servers_check(P.typed);
        servers_view(&V, P.limit);
    }
    if (V.typed_state != SERVERS_TYPED_NONE) {
        char shown[400];
        uint32_t tone = V.typed_state == SERVERS_TYPED_OK ? MKW_UI_TONE_OK
                        : V.typed_state == SERVERS_TYPED_CHECKING ? MKW_UI_TONE_DIM : MKW_UI_TONE_WARN;
        if (V.typed_state == SERVERS_TYPED_OK && V.typed_name[0])
            snprintf(shown, sizeof shown, "%s: %s", V.typed_name, kServers.typed[V.typed_state]);
        else snprintf(shown, sizeof shown, "%s", kServers.typed[V.typed_state]);
        b->text(b, tone, shown);
        if (V.typed_state == SERVERS_TYPED_OK && b->button(b, "srv.use_typed", kServers.use_typed, MKW_UI_BUTTON_PRIMARY)) {
            P.notice = notice_of(servers_use_address(V.typed));
            if (P.notice == NOTICE_NONE) {
                P.typed[0] = 0;
                servers_check("");
            }
        }
    }

    // the listed servers
    b->section(b, kServers.list_title);
    if (V.note != SERVERS_NOTE_NONE && V.note < 5) {
        snprintf(line, sizeof line, "%s%s%s", kServers.note[V.note], V.note_detail[0] ? " " : "", V.note_detail);
        b->text(b, MKW_UI_TONE_WARN, line);
    }
    if (V.busy) b->busy(b, kServers.loading);
    const char *empty = V.state == SERVERS_OFF ? kServers.none_off
                        : V.nhidden > 0 && V.total == 0 && V.state != SERVERS_LOADING ? kServers.all_hidden
                        : V.state == SERVERS_LOADING && !game ? kServers.loading
                        : game ? mkwmp_setup_locked_text() : kServers.none;
    b->list_begin(b, "srv.list", empty);
    const char *const actions[] = {kServers.use, kServers.hide};
    for (int i = 0; i < V.nrows; i++) {
        const ServerRow *r = &V.rows[i];
        char detail[256];
        detail_of(r, V.closest, detail, sizeof detail);
        int pressed = b->list_item(b, r->id, r->name, detail, NULL, 0, actions, 2);
        if (pressed == 1 || pressed == 2) P.notice = notice_of(servers_use(r->id));
        else if (pressed == 3) P.notice = notice_of(servers_hide(r->id));
    }
    b->list_end(b);
    if (V.total > V.nrows) {
        snprintf(line, sizeof line, kServers.more_count, V.total - V.nrows);
        b->text(b, MKW_UI_TONE_DIM, line);
        if (b->button(b, "srv.more", kServers.more, MKW_UI_BUTTON_NORMAL)) P.limit += SERVERS_PAGE_SIZE;
    }
    if (V.beholder_ok && b->row_action(b, "srv.refresh", kServers.refresh, NULL, kServers.refresh_desc)) servers_refresh();

    snprintf(line, sizeof line, "%d", V.nhidden);
    if (b->row_action(b, "srv.hidden", kServers.hidden_row, line, kServers.hidden_desc)) ui_open("hidden-servers");

    // the announcer
    if (b->row_text(b, "srv.beholder", kServers.beholder, kServers.beholder_hint, P.beholder, (int)sizeof P.beholder, 0)) {
        P.beholder_bad = servers_set_beholder(P.beholder) == SERVERS_BAD_ADDRESS;
        servers_view(&V, P.limit);
    }
    if (P.beholder_bad || (V.beholder[0] && !V.beholder_ok)) b->text(b, MKW_UI_TONE_WARN, kServers.beholder_bad);
    else b->text(b, MKW_UI_TONE_DIM, kServers.beholder_desc);
    if (game) b->disabled(b, 0);
}

static void (*g_on_provider)(void);
void mkwmp_servers_set_provider_hook(void (*hook)(void)) { g_on_provider = hook; }

// The page: the provider first (the setting play_on; MKWMP when unset), then what belongs to it.
static void build_servers(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    const int game = mkwmp_setup_locked(b);   // the game went online with it: fixed this run
    int network = nextendo_provider();
    if (P.provider_pending >= 0) {   // the account's thread writes the choice a moment later
        if (P.provider_pending == network) P.provider_pending = -1;
        else network = P.provider_pending;
    }
    b->section(b, kServers.provider_title);
    const char *const names[] = {kServers.provider_mkwmp, kServers.provider_nextendo};
    int index = network == NX_PLAY_NEXTENDO ? 1 : 0;
    if (game) b->disabled(b, 1);
    if (b->row_choice(b, "srv.provider", kServers.provider, kServers.provider_desc, names, 2, &index)) {
        int pick = index == 1 ? NX_PLAY_NEXTENDO : NX_PLAY_MKWMP;
        if (!nextendo_set_play_on(pick)) online_core_setting_set("play_on", pick == NX_PLAY_MKWMP ? "mkwmp" : "nextendo");
        P.provider_pending = pick, network = pick;
    }
    if (game) {
        b->disabled(b, 0);
        b->text(b, MKW_UI_TONE_DIM, mkwmp_setup_locked_text());
    }
    if (g_on_provider) g_on_provider();   // Privacy is there while MKWMP is the provider

    if (network == NX_PLAY_MKWMP) {
        b->section(b, kServers.title);
        servers_content(b, b->opened || !P.active);
        P.active = 1;
    } else {
        P.active = 0;
        mkwmp_nextendo_status(b);
    }
}

// ---- Hidden servers
static void build_hidden(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    const int game = mkwmp_setup_locked(b);   // the game went online with it: fixed this run
    static HiddenEntry hidden[SERVERS_MAX_HIDDEN];   // the UI thread only
    if (b->opened) servers_load();
    int n = servers_hidden_list(hidden, SERVERS_MAX_HIDDEN);
    b->section(b, kHidden.title);
    b->text(b, MKW_UI_TONE_DIM, kHidden.caption);
    if (game) {
        b->text(b, MKW_UI_TONE_DIM, mkwmp_setup_locked_text());
        b->disabled(b, 1);
    }
    b->list_begin(b, "hid.list", kHidden.empty);
    const char *const actions[] = {kHidden.show};
    // the newest first: the one just hidden is the first to bring back
    int shown = n < SERVERS_MAX_VIEW ? n : SERVERS_MAX_VIEW;
    for (int i = 0; i < shown; i++) {
        const HiddenEntry *h = &hidden[n - 1 - i];
        char id[16];
        servers_row_id(h->id, id);
        int pressed = b->list_item(b, id, h->name[0] ? h->name : h->address, h->address, NULL, 0, actions, 1);
        if (pressed == 1 || pressed == 2) servers_show(h->id);
    }
    b->list_end(b);
    if (game) b->disabled(b, 0);
}

int mkwmp_page_servers_register(int order) {
    const char *mod = mkwmp_ui_mod_dir();
    char dir[460] = "";
    if (mod[0]) snprintf(dir, sizeof dir, "%s/data", mod);
    servers_set_dir(dir);
    servers_set_default_beholder("https://beholder.anarqz.dev");
    int ok = ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "hidden-servers", UI_TITLE(kHiddenEn.title),
                                 .build = build_hidden});
    ok &= ui_nav((MkwUiNavItem){.page = "options", .id = "servers", UI_LABEL(kServersEn.title), .icon = ui_icon("globe"),
                                .order = order, .build = build_servers});
    return ok;
}
