// The page "online" (the overlay's tab): see page_online.h. A build copies the core's snapshot, the other network's
// view and this file's own seat state, and formats text. Nothing is asked of a server here.
#include "page_online.h"
#include "../online/friendsvc.h"

#include "ui.h"

#include "../online/account.h"
#include "../online/core.h"
#include "../online/nextendo_auth.h"
#include "page_community.h"
#include "page_welcome.h"
#include "../plat.h"

#include <stdio.h>
#include <string.h>

// English, one table for the page (the menu language comes from strings.h).
static const struct {
    const char *status, *reading, *nx_title, *nx_signed_in, *nx_signed_out, *nx_no_mkwmp, *nx_can, *no_server, *no_server_text,
        *no_account, *no_consent, *gamertag, *seat_none, *seat_none_start, *seat_none_game, *seat_idle, *seated, *seated_text,
        *seated_room, *queued, *queued_text, *refused, *unavailable, *unavailable_text, *hacks, *toast_queue, *toast_queue_text,
        *toast_seated, *toast_seated_text, *toast_offline, *in_game;
    const char *refusal[6];
    const char *coming;
    const char *lobby, *lobby_text, *races, *races_text, *voice, *voice_text;
} kOnlineEn = {
    .status = K("online.status", "Status"),
    .reading = K("online.reading", "Reading..."),
    .nx_title = "Nextendo Network",
    .nx_signed_in = K("online.nx_signed_in", "Signed in as %s"),
    .nx_signed_out = K("online.nx_signed_out", "Not linked. Link a Nextendo account from Mods > MKWRecompMP > Options > Profile."),
    .nx_no_mkwmp = K("online.nx_no_mkwmp", "Online play goes to Nextendo Network. No MKWRecompMP server is contacted."),
    .nx_can = K("online.nx_can", "This account can go online."),
    .no_server = K("online.no_server", "No server chosen"),
    .no_server_text = K("online.no_server_text", "You play offline. Choose a server in Mods > MKWRecompMP > Options > Servers."),
    .no_account = K("online.no_account", "No gamertag yet. Register one in Mods > MKWRecompMP > Options > Profile."),
    .no_consent = K("online.no_consent", "Accept the server's privacy policy to play online (Mods > MKWRecompMP > Options > Privacy)."),
    .gamertag = K("online.gamertag", "Gamertag: %s"),
    .seat_none = K("online.seat_none", "No seat yet"),
    .seat_none_start = K("online.seat_none_start", "A seat is taken when you choose Online Play in the game."),
    .seat_none_game = K("online.seat_none_game", "A seat is taken when you choose Online Play."),
    .seat_idle = K("online.seat_idle", "Your seat was given back when you left Online Play."),
    .seated = K("online.seated", "You have a seat"),
    .seated_text = K("online.seated_text", "%d seats on this server."),
    .seated_room = K("online.seated_room", "In a room with %d players. %d seats on this server."),
    .queued = K("online.queued", "In line: place %d"),
    .queued_text = K("online.queued_text", "All %d seats are taken. You get one as soon as it is free."),
    .refused = K("online.refused", "The server refused the seat"),
    .unavailable = K("online.unavailable", "The server cannot be reached"),
    .unavailable_text = K("online.unavailable_text", "You play offline until it answers again."),
    .hacks = K("online.hacks", "Online play is off"),
    .toast_queue = K("online.toast_queue", "In line for a seat"),
    .toast_queue_text = K("online.toast_queue_text", "You are #%d in line (%d seats)."),
    .toast_seated = K("online.toast_seated", "Connected"),
    .toast_seated_text = K("online.toast_seated_text", "You have a seat on the server."),
    .toast_offline = K("online.toast_offline", "Server not reachable"),
    .in_game = K("online.in_game", "The network and the server are chosen in the start screen. The game cannot change them while it runs."),
    .refusal = {K("online.refusal.0", "Wrong PIN for this gamertag. Check it in Mods > MKWRecompMP > Options > Profile."),
                K("online.refusal.1", "This gamertag is not registered on this server. Register it in Mods > MKWRecompMP > Options > Profile."),
                K("online.refusal.2", "This gamertag is already online from somewhere else."),
                K("online.refusal.3", "Your gamertag expired and someone else registered it. Pick another in Mods > MKWRecompMP > Options > Profile."),
                K("online.refusal.4", "Accept the server's privacy policy first (Mods > MKWRecompMP > Options > Privacy)."),
                K("online.refusal.5", "This server does not let this gamertag or this connection in (banned).")},
    .coming = K("online.coming", "Not here yet: it comes with a later version of the mod."),
    .lobby = K("online.lobby", "Current Lobby"),
    .lobby_text = K("online.lobby_text", "The players in your room, while you are in one."),
    .races = K("online.races", "Previous Races"),
    .races_text = K("online.races_text", "The players of your last five races, kept for 48 hours on this device."),
    .voice = K("online.voice", "Voice"),
    .voice_text = K("online.voice_text", "Voice chat in a friend room: who talks, and the players you muted."),
};
MKWMP_STR_TABLE(kOnline, kOnlineEn)
#define kOnline (*kOnline_get_())

enum { SEAT_STALE_MS = 45000 };   // the heartbeat is every 15 s: a seat not heard of for this long was given back

static PlatLock g_lock = PLAT_LOCK_INIT;
static struct {
    SeatdSeat seat;
    uint64_t at;         // when it was told
    char hacks[400];
} S;

static const char *refusal_text(const SeatdSeat *s) {
    static const char *const kCodes[6] = {"PIN_WRONG", "PROFILE_NOT_FOUND", "NAME_TAKEN", "NAME_REGISTERED", "PRIVACY_REQUIRED", "BANNED"};
    for (int i = 0; i < 6; i++)
        if (!strcmp(s->code, kCodes[i])) return kOnline.refusal[i];
    return s->message[0] ? s->message : s->code;
}

void mkwmp_online_seat(const SeatdSeat *seat) {
    SeatdSeat now = {0}, was;
    if (seat) now = *seat;
    plat_lock(&g_lock);
    was = S.seat;
    S.seat = now, S.at = plat_ms();
    plat_unlock(&g_lock);
    int moved = was.state != now.state;
    if (moved) friendsvc_playing(now.state == SEATD_SEAT_SEATED);
    char text[240];
    switch (now.state) {
    case SEATD_SEAT_QUEUED:   // one toast, replaced in place as the line moves
        if (moved || was.position != now.position) {
            snprintf(text, sizeof text, kOnline.toast_queue_text, now.position, now.total);
            ui_toast(MKW_UI_TONE_INFO, "seat", kOnline.toast_queue, text);
        }
        break;
    case SEATD_SEAT_SEATED:
        if (moved) ui_toast(MKW_UI_TONE_OK, "seat", kOnline.toast_seated, kOnline.toast_seated_text);
        break;
    case SEATD_SEAT_REFUSED:
        if (moved || strcmp(was.code, now.code)) ui_toast(MKW_UI_TONE_ERROR, "seat", kOnline.refused, refusal_text(&now));
        if (!strcmp(now.code, "PRIVACY_REQUIRED")) account_consent_sync(1);   // the pages ask for it again
        break;
    case SEATD_SEAT_UNAVAILABLE:
        if (moved) ui_toast(MKW_UI_TONE_WARN, "seat", kOnline.toast_offline, kOnline.unavailable_text);
        break;
    default: break;
    }
    if (moved || was.position != now.position || was.room_players != now.room_players) ui_invalidate();
}

void mkwmp_online_hacks(const char *text) {
    plat_lock(&g_lock);
    int moved = strcmp(S.hacks, text ? text : "") != 0;
    snprintf(S.hacks, sizeof S.hacks, "%s", text ? text : "");
    plat_unlock(&g_lock);
    if (moved) ui_invalidate();
}

static void seat_card(const MkwUiBuilder *b, const SeatdSeat *seat, uint64_t at) {
    const int game = b->host == MKW_UI_HOST_GAME;
    MkwUiIcon icon = ui_icon("signal");
    char title[120], text[300];
    int state = seat->state;
    int stale = (state == SEATD_SEAT_SEATED || state == SEATD_SEAT_QUEUED) && plat_ms() - at > SEAT_STALE_MS;
    if (!game) state = SEATD_SEAT_NONE;
    switch (stale ? -1 : state) {
    case SEATD_SEAT_SEATED:
        if (seat->room_players > 0) snprintf(text, sizeof text, kOnline.seated_room, seat->room_players, seat->total);
        else snprintf(text, sizeof text, kOnline.seated_text, seat->total);
        b->card(b, "on.seat", kOnline.seated, text, &icon, MKW_UI_TONE_OK);
        break;
    case SEATD_SEAT_QUEUED:
        snprintf(title, sizeof title, kOnline.queued, seat->position);
        snprintf(text, sizeof text, kOnline.queued_text, seat->total);
        b->card(b, "on.seat", title, text, &icon, MKW_UI_TONE_INFO);
        break;
    case SEATD_SEAT_REFUSED:
        b->card(b, "on.seat", kOnline.refused, refusal_text(seat), &icon, MKW_UI_TONE_ERROR);
        break;
    case SEATD_SEAT_UNAVAILABLE:
        b->card(b, "on.seat", kOnline.unavailable, kOnline.unavailable_text, &icon, MKW_UI_TONE_WARN);
        break;
    default:
        b->card(b, "on.seat", kOnline.seat_none, stale ? kOnline.seat_idle : game ? kOnline.seat_none_game : kOnline.seat_none_start,
                &icon, MKW_UI_TONE_NORMAL);
        break;
    }
}

static void build_status(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    SeatdSeat seat;
    uint64_t at;
    char hacks[400], line[400];
    plat_lock_shared(&g_lock);
    seat = S.seat, at = S.at;
    memcpy(hacks, S.hacks, sizeof hacks);
    plat_unlock_shared(&g_lock);
    NxView nx;
    nextendo_view(&nx);
    OnlineSnapshot s;
    online_core_snapshot(&s);

    b->section(b, kOnline.status);
    if (!nx.loaded || !s.account_read) {
        b->busy(b, kOnline.reading);
        return;
    }
    MkwUiIcon globe = ui_icon("globe"), shield = ui_icon("shield");
    if (nx.play_on == NX_PLAY_NEXTENDO) {
        if (nx.linked) {
            snprintf(line, sizeof line, kOnline.nx_signed_in, nx.username);
            uint32_t tone = nx.standing == NX_STANDING_ALLOWED ? MKW_UI_TONE_OK
                          : nx.standing == NX_STANDING_PROBLEM ? MKW_UI_TONE_ERROR
                          : nx.standing == NX_STANDING_REFUSED ? MKW_UI_TONE_WARN : MKW_UI_TONE_NORMAL;
            b->card(b, "on.network", kOnline.nx_title, line, &globe, tone);
            if (nx.standing == NX_STANDING_ALLOWED) b->text(b, MKW_UI_TONE_OK, kOnline.nx_can);
            else if (nx.standing != NX_STANDING_NONE && nx.standing_text[0]) b->text(b, tone, nx.standing_text);
        } else {
            b->card(b, "on.network", kOnline.nx_title, kOnline.nx_signed_out, &globe, MKW_UI_TONE_WARN);
        }
        b->text(b, MKW_UI_TONE_DIM, kOnline.nx_no_mkwmp);
    } else if (!s.server[0]) {
        b->card(b, "on.network", kOnline.no_server, kOnline.no_server_text, &globe, MKW_UI_TONE_WARN);
    } else {
        char host[200];
        account_server_host(s.server, host, sizeof host);
        int account = s.name[0] && s.has_pin;
        if (!account) snprintf(line, sizeof line, "%s", kOnline.no_account);
        else if (!s.consent) snprintf(line, sizeof line, "%s", kOnline.no_consent);
        else snprintf(line, sizeof line, kOnline.gamertag, s.name);
        b->card(b, "on.network", host, line, &globe, account && s.consent ? MKW_UI_TONE_NORMAL : MKW_UI_TONE_WARN);
        if (account && s.consent) seat_card(b, &seat, at);
    }
    if (hacks[0]) b->card(b, "on.hacks", kOnline.hacks, hacks, &shield, MKW_UI_TONE_ERROR);
    if (b->host == MKW_UI_HOST_GAME) b->text(b, MKW_UI_TONE_DIM, kOnline.in_game);
}

// ---- the entries that come with later packages
typedef struct Later { const char *id, *icon; const char *const *label, *const *text; } Later;
static const Later kLater[] = {
    {"lobby", "friends", &kOnlineEn.lobby, &kOnlineEn.lobby_text},
    {"races", "flag", &kOnlineEn.races, &kOnlineEn.races_text},
    {"voice", "mic", &kOnlineEn.voice, &kOnlineEn.voice_text},
};

static void build_later(const MkwUiBuilder *b, void *user) {
    const Later *l = user;
    if (!ui_builder_ok(b) || !l) return;
    b->section(b, mkwmp_str(*l->label));
    b->text(b, MKW_UI_TONE_NORMAL, mkwmp_str(*l->text));
    b->text(b, MKW_UI_TONE_DIM, kOnline.coming);
}

int mkwmp_page_online_register(int order) {
    int ok = ui_nav((MkwUiNavItem){.page = "online", .id = "status", UI_LABEL(kOnlineEn.status), .icon = ui_icon("signal"),
                                   .order = order, .build = build_status});
    order += 10;   // Friends (ui/page_friends.c)
    for (size_t i = 0; i < sizeof kLater / sizeof kLater[0]; i++)
        ok &= ui_nav((MkwUiNavItem){.page = "online", .id = kLater[i].id, UI_LABEL(*kLater[i].label), .icon = ui_icon(kLater[i].icon),
                                    .order = order += 10, .build = build_later, .user = (void *)(uintptr_t)&kLater[i]});
    return ok;
}

// ---- the player's Online Play in the game
void mkwmp_online_play_clicked(int online, const char *name, int nextendo) {
    if (!mkwmp_ui_running()) return;
    if (online) {
        online_core_mark_online();   // the game signed in with this setup: fixed for this run
        char title[200];
        snprintf(title, sizeof title, TR("online.playing_as", "Playing as %s on %s"), name && name[0] ? name : "?",
                 nextendo ? "Nextendo" : "Infinity");
        ui_toast(MKW_UI_TONE_INFO, "playing-as", title, "");
        mkwmp_community_invite_once();   // the first time: the Discord invitation (ui/page_community.c)
        return;
    }
    if (mkwmp_welcome_ready()) {   // set up, but the server or the session did not answer: their notices say why
        mkwmp_community_invite_once();   // the invitation goes with the click itself, whatever the server answered
        return;
    }
    ui_toast(MKW_UI_TONE_WARN, "setup-needed", TR("online.setup_first", "Set up online play first"),
             TR("online.setup_first_text", "Choose Infinity servers or Nextendo Network and your account here, then pick "
                                           "Online Play again."));
    // the overlay opens on the tab Online (ui/pages.c registers it with the page "online"), the setup over it
    ui_open("online");
    ui_open("welcome");
}
