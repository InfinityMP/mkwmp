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

#include "ui.h"

#include "../online/nextendo_auth.h"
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

static void build_nextendo(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    NxView v;
    nextendo_view(&v);
    if (b->opened) g_confirm_out = 0, g_said[0] = 0;
    b->section(b, TR("Nextendo Network"));
    if (!v.loaded) {
        b->busy(b, TR("Reading..."));
        return;
    }
    if (v.linking) {
        b->busy(b, TR("Waiting for the browser"));
        b->text(b, MKW_UI_TONE_NORMAL,
                v.browser_opened ? TR("Sign in on the page that opened in your browser. If no page opened, open this address in a "
                                   "browser on this device:")
                                 : TR("No browser could be opened from here. Open this address in a browser on this device:"));
        b->text(b, MKW_UI_TONE_DIM, v.link_url);
        if (HAVE_CLIPBOARD && b->row_action(b, "nx.copy", TR("Copy the address"), NULL, TR("Puts the address on the clipboard.")))
            say(plat_clipboard_set(v.link_url) ? TR("Copied.") : TR("The address could not be copied."));
        if (b->button(b, "nx.cancel", TR("Cancel"), MKW_UI_BUTTON_NORMAL)) nextendo_sign_in_cancel();
        if (g_said[0]) b->text(b, MKW_UI_TONE_INFO, g_said);
        return;
    }
    char line[300];
    if (!v.linked) {
        b->text(b, MKW_UI_TONE_NORMAL, TR("Sign in with your Nextendo account to race online on Nextendo Network."));
        b->text(b, MKW_UI_TONE_DIM, TR("The sign-in opens nextendo.network in your browser and stays on this device. Nothing of it is "
                                    "sent to MKWMP servers."));
        if (v.in_game) {
            b->text(b, MKW_UI_TONE_WARN, TR("Sign in from the start screen: the game cannot change accounts while it runs."));
            b->disabled(b, 1);
        }
        if (b->button(b, "nx.signin", TR("Sign in with Nextendo"), MKW_UI_BUTTON_PRIMARY)) {
            g_said[0] = 0;
            nextendo_sign_in();
        }
        if (b->row_action(b, "nx.create", TR("Create a Nextendo Account"), NULL, TR("Opens nextendo.network in your browser.")) &&
            !nextendo_open_register())
            say(TR("No browser could be opened from here. The page is nextendo.network/register.html"));
        if (v.in_game) b->disabled(b, 0);
    } else {
        uint32_t tone = v.standing == NX_STANDING_ALLOWED ? MKW_UI_TONE_OK
                      : v.standing == NX_STANDING_PROBLEM || !strcmp(v.standing_reason, "suspended") ? MKW_UI_TONE_ERROR
                      : v.standing == NX_STANDING_REFUSED ? MKW_UI_TONE_WARN : MKW_UI_TONE_NORMAL;
        MkwUiIcon icon = ui_icon("user");
        if (v.friend_code[0]) snprintf(line, sizeof line, TR("Friend code %s"), v.friend_code);
        else snprintf(line, sizeof line, "%s", TR("Linked Nextendo account"));
        b->card(b, "nx.account", v.username, line, &icon, tone);
        if (v.checking) b->busy(b, TR("Asking Nextendo Network..."));
        else if (v.standing == NX_STANDING_ALLOWED) b->text(b, MKW_UI_TONE_OK, TR("This account can go online."));
        else if (v.standing != NX_STANDING_NONE) b->text(b, tone, v.standing_text);
        if (!v.mode) b->text(b, MKW_UI_TONE_DIM, TR("Online play goes to MKWMP servers now. Choose Nextendo Network below to play there."));
        if (v.mode) {
            nx_friends_want_lobbies();   // the count is on screen: kept current while it is
            int players = nx_friends_lobby_players();
            if (players >= 0) {
                snprintf(line, sizeof line, TR("Players in lobbies now: %d"), players);
                b->text(b, MKW_UI_TONE_DIM, line);
            }
        }
        if (b->row_action(b, "nx.check", TR("Check again"), NULL, TR("Asks Nextendo Network who the account is and whether it can go online.")))
            nextendo_check();
        if (HAVE_CLIPBOARD && v.friend_code[0] &&
            b->row_action(b, "nx.copycode", TR("Copy friend code"), v.friend_code, TR("Puts your friend code on the clipboard.")))
            say(plat_clipboard_set(v.friend_code) ? TR("Copied.") : TR("The friend code could not be copied."));
        int show = v.show_online;
        if (b->row_toggle(b, "nx.show", TR("Show me online to friends"),
                          TR("Friends see you online while the game or its start screen is open."), &show))
            nextendo_set_show_online(show);
        if (b->row_action(b, "nx.blocked", TR("Blocked players"), NULL,
                          TR("Blocked players are not your friends and cannot send you friend requests.")))
            ui_open("blocked");
    }

    // where PLAY goes online: the choice is its own, with or without an account
    const char *const kNetworks[] = {TR("Nextendo Network"), TR("MKWMP servers")};
    int network = v.play_on;
    if (v.in_game) b->disabled(b, 1);
    if (b->row_choice(b, "nx.playon", TR("Play online on"), TR("Where the game goes online. Without an account on Nextendo Network it stays offline there."),
                      kNetworks, 2, &network))
        nextendo_set_play_on(network);
    if (v.linked) {
        b->text(b, MKW_UI_TONE_DIM, TR("Signing out forgets the account on this device. You can sign in again any time."));
        if (b->button(b, "nx.signout", g_confirm_out ? TR("Press again to sign out") : TR("Sign out"), MKW_UI_BUTTON_DANGER)) {
            if (g_confirm_out) nextendo_sign_out();
            g_confirm_out = !g_confirm_out;
            ui_invalidate();   // the label changes
        }
    }
    if (v.in_game) {
        b->disabled(b, 0);
        b->text(b, MKW_UI_TONE_DIM, TR("The game cannot change networks or accounts while it runs. Change this from the start screen."));
    }
    if (v.note[0]) b->text(b, v.note_error ? MKW_UI_TONE_ERROR : MKW_UI_TONE_INFO, v.note);
    if (g_said[0]) b->text(b, MKW_UI_TONE_INFO, g_said);
}

static void build_blocked(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    static NxPerson people[NX_PEOPLE_MAX];   // the UI thread's
    NxView v;
    nextendo_view(&v);
    if (!v.mode) {
        b->text(b, MKW_UI_TONE_NORMAL, TR("Blocked players are kept on Nextendo Network. MKWMP servers have no block list."));
        return;
    }
    if (b->opened) nx_friends_open();   // the list is asked for when the page opens (at most once a minute)
    char note[200];
    int error = 0, busy = 0;
    int n = nx_friends_blocked(people, NX_PEOPLE_MAX, note, sizeof note, &error, &busy);
    b->text(b, MKW_UI_TONE_DIM, TR("Blocked players are not your friends and cannot send you friend requests."));
    if (busy) b->busy(b, TR("Asking Nextendo Network..."));
    const char *const kActions[] = {TR("Unblock")};
    MkwUiIcon icon = ui_icon("user");
    b->list_begin(b, "blocked.list", TR("Nobody is blocked."));
    for (int i = 0; i < n; i++) {
        char id[40];
        snprintf(id, sizeof id, "blocked.%lld", (long long)people[i].pid);
        if (b->list_item(b, id, people[i].name[0] ? people[i].name : TR("A player"), people[i].friend_code, &icon, MKW_UI_BADGE_NONE,
                         kActions, 1) == 2)
            nx_friends_act(NX_VERB_UNBLOCK, people[i].pid);
    }
    b->list_end(b);
    if (note[0]) b->text(b, error ? MKW_UI_TONE_ERROR : MKW_UI_TONE_INFO, note);
}

static void notice(int tone, const char *id, const char *title, const char *text) {
    ui_toast(tone ? MKW_UI_TONE_WARN : MKW_UI_TONE_INFO, id, title, text);
}

void mkwmp_page_nextendo_register(int order) {
    ui_nav((MkwUiNavItem){.page = "options", .id = "nextendo", .label = TR("Nextendo"), .icon = ui_icon("star"), .order = order,
                          .build = build_nextendo});
    ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "blocked", .title = TR("Blocked Players"), .build = build_blocked});
    nextendo_on_notice(notice);
    nextendo_service_start();
}
