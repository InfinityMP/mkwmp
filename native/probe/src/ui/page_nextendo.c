// Options > Nextendo: the player's Nextendo Network account (sign in, sign out, who it is, whether it may go online),
// where PLAY goes online (Nextendo Network or MKWMP servers), and the page "blocked" with the players blocked there.
// Descriptors only (mkw_ui.h): a build copies the account's view (online/nextendo_auth.h) and queues what the player
// asked for; the account's own thread does it. Text through strings.h.
//
// The sign-in happens in the system's browser. When none can be opened from here (Steam's Game Mode), the page shows
// the address as text, to open in a browser on this device: the answer comes back to 127.0.0.1, so another device
// cannot finish it. The "ui" extension has no "open this link" and no clipboard yet: the mod asks the system itself
// (plat.h), and "Copy" rows are shown only where it can reach a clipboard.
//
// In the game's process the account and the network are shown, not changed: the game cannot change networks while it
// runs, and one process at a time renews the sign-in.
#include "page_nextendo.h"

#include "avatar_pic.h"
#include "canvas.h"
#include "qrcodegen.h"
#include "ui.h"

#include "../online/core.h"
#include "../online/nextendo_auth.h"
#include "../online/nx_avatars.h"
#include "../online/nx_friends.h"
#include "../plat.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
enum { HAVE_CLIPBOARD = 1 };
#else
enum { HAVE_CLIPBOARD = 0 };   // the runtime's SDL has it, not the mod
#endif

// The runtime's UI thread only.
static int g_confirm_out;        // "Sign out" was pressed once: the next press does it
static char g_said[160];         // what a row of this page answered ("Copied.")

static void say(const char *text) { snprintf(g_said, sizeof g_said, "%s", text); }

// ---- the sign-in's address as a QR code: a LAN sign-in (nextendo_auth.c NX_LAN_SIGN_IN, the console), whose answer a
// phone on the same network can send. Encoded once per address (qrcodegen, vendored); UI thread only.
static uint8_t g_qr[qrcodegen_BUFFER_LEN_MAX];
static char g_qr_url[sizeof ((NxView *)0)->link_url];
static int g_qr_ok;

static int qr_for(const char *url) {
    if (strcmp(url, g_qr_url)) {
        static uint8_t temp[qrcodegen_BUFFER_LEN_MAX];
        snprintf(g_qr_url, sizeof g_qr_url, "%s", url);
        g_qr_ok = qrcodegen_encodeText(url, temp, g_qr, qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                                       qrcodegen_Mask_AUTO, true);
        if (!g_qr_ok) online_core_log("nextendo: the sign-in's address does not fit a QR code");
    }
    return g_qr_ok;
}

enum { QR_QUIET = 3, QR_QUADS = 6000 };   // modules of white around it; rectangles at most (a dark run is one)

// Dark on white whatever the theme (a phone's camera reads that), each row's dark runs as one rectangle each.
static void draw_qr(const MkwUiCanvas *c, void *user) {
    (void)user;
    if (!g_qr_ok) return;
    static MkwDrawVert vtx[QR_QUADS * 4];
    static uint16_t idx[QR_QUADS * 6];
    static MkwDrawCmd cmd[QR_QUADS];
    CanvasBatch b = {vtx, idx, cmd, QR_QUADS, 0, 0};
    const int n = qrcodegen_getSize(g_qr);
    const float side = c->width < c->height ? c->width : c->height;
    const float m = (float)(int)(side / (float)(n + 2 * QR_QUIET));   // whole pixels per module: sharp edges
    if (m < 1) return;
    const float full = m * (float)(n + 2 * QR_QUIET), x0 = (float)(int)((c->width - full) / 2), y0 = 0;
    const float clip[4] = {0, 0, c->width, c->height};
    const uint32_t white = canvas_white(), ink = CANVAS_RGBA(0, 0, 0, 255);
    canvas_quad(&b, white, x0, y0, x0 + full, y0 + full, 0, 0, 1, 1, CANVAS_RGBA(255, 255, 255, 255), clip);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n;) {
            if (!qrcodegen_getModule(g_qr, x, y)) {
                x++;
                continue;
            }
            int end = x;
            while (end < n && qrcodegen_getModule(g_qr, end, y)) end++;
            const float ax = x0 + m * (float)(x + QR_QUIET), ay = y0 + m * (float)(y + QR_QUIET);
            if (!canvas_quad(&b, white, ax, ay, ax + m * (float)(end - x), ay + m, 0, 0, 1, 1, ink, clip)) break;
            x = end;
        }
    canvas_flush(c, &b);
}

void mkwmp_nextendo_content(const MkwUiBuilder *b) {
    if (!ui_builder_ok(b)) return;
    NxView v;
    nextendo_view(&v);
    const int locked = mkwmp_setup_locked(b);   // the game went online with this account: fixed this run
    if (b->opened) g_confirm_out = 0, g_said[0] = 0;
    b->section(b, "Nextendo Network");
    if (!v.loaded) {
        b->busy(b, TR("nextendo.reading", "Reading..."));
        return;
    }
    if (v.linking) {
        b->busy(b, TR("nextendo.waiting_for_the_browser", "Waiting for the browser"));
        if (v.lan && qr_for(v.link_url)) {   // the console: a phone on its network may sign in for it
            b->text(b, MKW_UI_TONE_NORMAL, TR("nextendo.scan_with_your_phone", "Scan this code with your phone and link your account there. The phone must be on the same network as this console."));
            b->canvas(b, "nx.qr", 420, 420, draw_qr, NULL);
            b->text(b, MKW_UI_TONE_DIM, TR("nextendo.or_open_this_address", "Or open this address in a browser:"));
            b->text(b, MKW_UI_TONE_DIM, v.link_url);
        } else {
            b->text(b, MKW_UI_TONE_NORMAL,
                    v.browser_opened ? TR("nextendo.sign_in_on_the_page_that_opened_in", "Finish linking on the page that opened in your browser. If no page opened, open this address in a "
                                       "browser on this device:")
                                     : TR("nextendo.no_browser_address", "No browser could be opened from here. Open this address in a browser on this device:"));
            b->text(b, MKW_UI_TONE_DIM, v.link_url);
        }
        if (HAVE_CLIPBOARD && b->row_action(b, "nx.copy", TR("nextendo.copy_the_address", "Copy the address"), NULL, TR("nextendo.puts_the_address_on_the_clipboard", "Puts the address on the clipboard.")))
            say(plat_clipboard_set(v.link_url) ? TR("nextendo.copied", "Copied.") : TR("nextendo.the_address_could_not_be_copied", "The address could not be copied."));
        if (b->button(b, "nx.cancel", TR("nextendo.cancel", "Cancel"), MKW_UI_BUTTON_NORMAL)) nextendo_sign_in_cancel();
        if (g_said[0]) b->text(b, MKW_UI_TONE_INFO, g_said);
        return;
    }
    char line[300];
    if (!v.linked) {
        b->text(b, MKW_UI_TONE_NORMAL, TR("nextendo.sign_in_with_your_nextendo_account", "Link your Nextendo account to race online on Nextendo Network."));
        b->text(b, MKW_UI_TONE_DIM, TR("nextendo.the_sign_in_opens_nextendo_network", "Linking opens nextendo.network in your browser and stays on this device. Nothing of it is "
                                    "sent to MKWRecompMP servers."));
        if (locked) {
            b->text(b, MKW_UI_TONE_WARN, mkwmp_setup_locked_text());
            b->disabled(b, 1);
        }
        if (b->button(b, "nx.signin", TR("nextendo.sign_in_with_nextendo", "Link Nextendo account"), MKW_UI_BUTTON_PRIMARY)) {
            g_said[0] = 0;
            nextendo_sign_in();
        }
        if (b->row_action(b, "nx.create", TR("nextendo.create_a_nextendo_account", "Create a Nextendo Account"), NULL, TR("nextendo.opens_nextendo_network_in_your", "Opens nextendo.network in your browser.")) &&
            !nextendo_open_register())
            say(TR("nextendo.no_browser_register", "No browser could be opened from here. The page is nextendo.network/register.html"));
        if (locked) b->disabled(b, 0);
    } else {
        uint32_t tone = v.standing == NX_STANDING_ALLOWED ? MKW_UI_TONE_OK
                      : v.standing == NX_STANDING_PROBLEM || !strcmp(v.standing_reason, "suspended") ? MKW_UI_TONE_ERROR
                      : v.standing == NX_STANDING_REFUSED ? MKW_UI_TONE_WARN : MKW_UI_TONE_NORMAL;
        // the account's card: its picture (a letter disc until it is there), name, friend code and id
        uint32_t picture = avatar_texture(v.pid);
        MkwUiIcon icon = {.kind = MKW_UI_ICON_AVATAR, .texture = picture, .name = v.username};
        if (v.friend_code[0]) snprintf(line, sizeof line, TR("nextendo.friend_code", "Friend code %s"), v.friend_code);
        else snprintf(line, sizeof line, "%s", TR("nextendo.linked_nextendo_account", "Linked Nextendo account"));
        b->card(b, "nx.account", v.username, line, &icon, tone);
        if (v.pid > 0) {
            snprintf(line, sizeof line, TR("nextendo.account_id", "Account ID: %lld"), (long long)v.pid);
            b->text(b, MKW_UI_TONE_DIM, line);
        }
        if (v.checking) b->busy(b, TR("nextendo.asking_nextendo_network", "Asking Nextendo Network..."));
        else if (v.standing == NX_STANDING_ALLOWED) b->text(b, MKW_UI_TONE_OK, TR("nextendo.this_account_can_go_online", "This account can go online."));
        else if (v.standing != NX_STANDING_NONE) b->text(b, tone, v.standing_text);
        if (b->row_action(b, "nx.check", TR("nextendo.check_again", "Check again"), NULL, TR("nextendo.asks_nextendo_network_who_the", "Asks Nextendo Network who the account is and whether it can go online.")))
            nextendo_check();
        if (HAVE_CLIPBOARD && v.friend_code[0] &&
            b->row_action(b, "nx.copycode", TR("nextendo.copy_friend_code", "Copy friend code"), v.friend_code, TR("nextendo.puts_your_friend_code_on_the", "Puts your friend code on the clipboard.")))
            say(plat_clipboard_set(v.friend_code) ? TR("nextendo.copied", "Copied.") : TR("nextendo.the_friend_code_could_not_be", "The friend code could not be copied."));
        int show = v.show_online;
        if (b->row_toggle(b, "nx.show", TR("nextendo.show_me_online_to_friends", "Show me online to friends"),
                          TR("nextendo.friends_see_you_online_while_the", "Friends see you online while the game or its start screen is open."), &show))
            nextendo_set_show_online(show);
        if (b->row_action(b, "nx.blocked", TR("nextendo.blocked_players", "Blocked players"), NULL,
                          TR("nextendo.blocked_players_are_not_your", "Blocked players are not your friends and cannot send you friend requests.")))
            ui_open("blocked");
    }

    // where PLAY goes online is chosen at the top of Options > Servers (the provider); Options > Profile shows this
    // content while Nextendo is the provider
    if (locked) b->disabled(b, 1);
    if (v.linked) {
        b->text(b, MKW_UI_TONE_DIM, TR("nextendo.signing_out_forgets_the_account_on", "Unlinking forgets the account on this device. You can link it again any time."));
        if (b->button(b, "nx.signout", g_confirm_out ? TR("nextendo.press_again_to_sign_out", "Press again to unlink") : TR("nextendo.sign_out", "Unlink"), MKW_UI_BUTTON_DANGER)) {
            if (g_confirm_out) nextendo_sign_out();
            g_confirm_out = !g_confirm_out;
            ui_invalidate();   // the label changes
        }
    }
    if (locked) {
        b->disabled(b, 0);
        b->text(b, MKW_UI_TONE_DIM, mkwmp_setup_locked_text());
    }
    if (v.note[0]) b->text(b, v.note_error ? MKW_UI_TONE_ERROR : MKW_UI_TONE_INFO, v.note);
    if (g_said[0]) b->text(b, MKW_UI_TONE_INFO, g_said);
}

// Options > Servers while the provider is Nextendo: the network (connected or not, the lobbies) and a pointer to the
// account, which is on Options > Profile.
void mkwmp_nextendo_status(const MkwUiBuilder *b) {
    if (!ui_builder_ok(b)) return;
    NxView v;
    nextendo_view(&v);
    b->section(b, "Nextendo Network");
    if (!v.loaded) {
        b->busy(b, TR("nextendo.reading", "Reading..."));
        return;
    }
    uint32_t tone = v.standing == NX_STANDING_ALLOWED ? MKW_UI_TONE_OK
                  : v.standing == NX_STANDING_PROBLEM || !strcmp(v.standing_reason, "suspended") ? MKW_UI_TONE_ERROR
                  : v.standing == NX_STANDING_REFUSED ? MKW_UI_TONE_WARN : MKW_UI_TONE_NORMAL;
    if (!v.linked) b->text(b, MKW_UI_TONE_WARN, TR("servers.nx_signed_out", "No Nextendo account linked."));
    else if (v.checking) b->busy(b, TR("nextendo.asking_nextendo_network", "Asking Nextendo Network..."));
    else if (v.standing == NX_STANDING_ALLOWED) b->text(b, MKW_UI_TONE_OK, TR("servers.nx_connected", "Connected to Nextendo Network."));
    else if (v.standing != NX_STANDING_NONE && v.standing_text[0]) b->text(b, tone, v.standing_text);
    else b->text(b, MKW_UI_TONE_NORMAL, TR("nextendo.linked_nextendo_account", "Linked Nextendo account"));
    if (v.mode) {
        nx_friends_want_lobbies();   // the count is on screen: kept current while it is
        int players = nx_friends_lobby_players();
        if (players >= 0) {
            char line[120];
            snprintf(line, sizeof line, TR("nextendo.players_in_lobbies_now", "Players in lobbies now: %d"), players);
            b->text(b, MKW_UI_TONE_DIM, line);
        }
    }
    b->text(b, MKW_UI_TONE_DIM, TR("servers.nx_profile_hint", "Your Nextendo account is in Options > Profile."));
}

static void build_blocked(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    static NxPerson people[NX_PEOPLE_MAX];   // the UI thread's
    NxView v;
    nextendo_view(&v);
    if (!v.mode) {
        b->text(b, MKW_UI_TONE_NORMAL, TR("nextendo.blocked_players_are_kept_on", "Blocked players are kept on Nextendo Network. MKWRecompMP servers have no block list."));
        return;
    }
    if (b->opened) nx_friends_open();   // the list is asked for when the page opens (at most once a minute)
    char note[200];
    int error = 0, busy = 0;
    int n = nx_friends_blocked(people, NX_PEOPLE_MAX, note, sizeof note, &error, &busy);
    b->text(b, MKW_UI_TONE_DIM, TR("nextendo.blocked_players_are_not_your", "Blocked players are not your friends and cannot send you friend requests."));
    if (busy) b->busy(b, TR("nextendo.asking_nextendo_network", "Asking Nextendo Network..."));
    const char *const kActions[] = {TR("nextendo.unblock", "Unblock")};
    b->list_begin(b, "blocked.list", TR("nextendo.nobody_is_blocked", "Nobody is blocked."));
    for (int i = 0; i < n; i++) {
        char id[40];
        snprintf(id, sizeof id, "blocked.%lld", (long long)people[i].pid);
        if (ui_person_item(b, id, people[i].name, people[i].name[0] ? people[i].name : TR("nextendo.a_player", "A player"), people[i].friend_code,
                           0, MKW_UI_TONE_NORMAL, kActions, 1) == 2)
            nx_friends_act(NX_VERB_UNBLOCK, people[i].pid);
    }
    b->list_end(b);
    if (note[0]) b->text(b, error ? MKW_UI_TONE_ERROR : MKW_UI_TONE_INFO, note);
}

static void notice(int tone, const char *id, const char *title, const char *text) {
    ui_toast(tone ? MKW_UI_TONE_WARN : MKW_UI_TONE_INFO, id, title, text);
}

void mkwmp_page_nextendo_register(int order) {
    (void)order;   // no entry of its own: Options > Profile shows the content (mkwmp_nextendo_content)
    ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "blocked", UI_TITLE(K("nextendo.blocked_title", "Blocked Players")), .build = build_blocked});
    nextendo_on_notice(notice);
    const MkwUiApi *ui = ui_api();
    nx_avatars_enable(ui && ui->texture_create);   // pictures are asked for only where something draws them
    nextendo_service_start();
}
