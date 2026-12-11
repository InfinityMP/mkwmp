// Friends, its home items, Options > Notifications and the friend toasts: see page_friends.h.
//
// mkw_ui.h version 1 as vendored: a list item has one named icon and no state tone (gap G2: "user", the state as
// words), no question (gap G6: Remove and Block ask for a second press, the action's label changes), no clipboard
// (gap G10: the mod asks the system, Windows only), a toast of ui.h's helper has no page to open. The drawer and the
// home bar's shortcut came within version 1 (MkwUiPage.present, MKW_UI_HOME_SHORTCUT).
#include "page_friends.h"

#include "../online/core.h"
#include "../online/friendsvc.h"
#include "../online/nextendo_auth.h"
#include "../plat.h"
#include "avatar_pic.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
enum { HAVE_CLIPBOARD = 1 };
#else
enum { HAVE_CLIPBOARD = 0 };   // the runtime's SDL has it, not the mod
#endif

#define DOT " \xC2\xB7 "       // " · "

// ---- strings: English, one table per page (the menu language comes from strings.h)
static const struct {
    const char *title, *reading, *summary, *add, *add_hint, *add_button, *asking, *loading, *on_server, *empty, *register_first,
        *no_consent, *locked_title, *locked_text, *name_rule, *requests, *friends, *sent, *wants, *request_sent, *playing,
        *online, *offline, *accept, *decline, *cancel, *remove, *remove_again, *more, *in_game;
    const char *note[6];     // FRIENDS_NOW ... FRIENDS_REMOVED by FriendsNote
    const char *error[14];   // from FRIENDS_E_FIRST
} kFriendsEn = {
    .title = K("friends.title", "Friends"),
    .reading = K("friends.reading", "Reading..."),
    .summary = K("friends.summary", "%d of %d online"),
    .add = K("friends.add", "Add a friend"),
    .add_hint = K("friends.add_hint", "Add a friend by gamertag"),
    .add_button = K("friends.add_button", "Add"),
    .asking = K("friends.asking", "Asking the server..."),
    .loading = K("friends.loading", "Loading your friends..."),
    .on_server = K("friends.on_server", "Friends are kept on the server, and are your friends in the game."),
    .empty = K("friends.empty", "No friends yet. Add someone by their gamertag above."),
    .register_first = K("friends.register_first", "Register your gamertag to add friends (Mods > MKWRecompMP > Options > Profile)."),
    .no_consent = K("friends.no_consent", "Accept the server's privacy policy to see your friends (Mods > MKWRecompMP > Options > Privacy)."),
    .locked_title = K("friends.locked_title", "Friends live on an MKWRecompMP server"),
    .locked_text = K("friends.locked_text", "Choose a server to add friends, see who is racing and play together (Mods > MKWRecompMP > Options > Servers)."),
    .name_rule = K("friends.name_rule", "3-16 letters, digits, - or _ (no spaces)"),
    .requests = K("friends.requests", "REQUESTS" DOT "%d"),
    .friends = K("friends.friends", "FRIENDS" DOT "%d ONLINE"),
    .sent = K("friends.sent", "SENT" DOT "%d"),
    .wants = K("friends.wants", "wants to be friends"),
    .request_sent = K("friends.request_sent", "request sent"),
    .playing = K("friends.playing", "Racing"),
    .online = K("friends.online", "Online"),
    .offline = K("friends.offline", "Offline"),
    .accept = K("friends.accept", "Accept"),
    .decline = K("friends.decline", "Decline"),
    .cancel = K("friends.cancel", "Cancel"),
    .remove = K("friends.remove", "Remove Friend"),
    .remove_again = K("friends.remove_again", "Press again to remove"),
    .more = K("friends.more", "and %d more"),
    .in_game = "",
    .note = {"", K("friends.note.1", "You and %s are friends now."), K("friends.note.2", "Request sent to %s."), K("friends.note.3", "Request from %s declined."), K("friends.note.4", "Request to %s cancelled."),
             K("friends.note.5", "%s removed from your friends.")},
    .error = {K("friends.error.0", "Can't reach the server right now."), K("friends.error.1", "3-16 letters, digits, - or _ (no spaces)"),
              K("friends.error.2", "Nobody has that gamertag on this server."), K("friends.error.3", "That is your own gamertag."), K("friends.error.4", "You are friends already."),
              K("friends.error.5", "You already asked them. They have to accept."), K("friends.error.6", "The list is full: 100 friends, 50 requests waiting."),
              K("friends.error.7", "That request is gone."), K("friends.error.8", "Too many tries. Wait %d min, then try again."),
              K("friends.error.9", "Accept the server's privacy policy first (Mods > MKWRecompMP > Options > Privacy)."),
              K("friends.error.10", "The server does not take the saved PIN. Check it in Mods > MKWRecompMP > Options > Profile."),
              K("friends.error.11", "This gamertag is not registered on this server (Mods > MKWRecompMP > Options > Profile)."),
              K("friends.error.12", "This server does not let this gamertag or this connection in (banned)."), K("friends.error.13", "The server refused: %s")},
};
MKWMP_STR_TABLE(kFriends, kFriendsEn)
#define kFriends (*kFriends_get_())

static const struct {
    const char *locked_title, *locked_text, *my_code, *copy_desc, *copied, *copy_failed, *add_hint, *code_rule, *hint, *empty,
        *met, *playing, *playing_game, *banned, *favorite, *unfavorite, *favorite_tag, *block, *block_again, *someone, *asking;
} kNxEn = {
    .locked_title = K("friends_nx.locked_title", "Your Nextendo friends"),
    .locked_text = K("friends_nx.locked_text", "Link your Nextendo account to see your friends, add new ones and know when they play (Mods > MKWRecompMP > Options > "
                   "Profile)."),
    .my_code = K("friends_nx.my_code", "Your friend code"),
    .copy_desc = K("friends_nx.copy_desc", "Puts your friend code on the clipboard."),
    .copied = K("friends_nx.copied", "Friend code copied."),
    .copy_failed = K("friends_nx.copy_failed", "The friend code could not be copied."),
    .add_hint = K("friends_nx.add_hint", "Add a friend by friend code"),
    .code_rule = K("friends_nx.code_rule", "A friend code looks like SW-1234-5678-9012."),
    .hint = K("friends_nx.hint", "These are your Nextendo friends. Add someone by their friend code."),
    .empty = K("friends_nx.empty", "No friends yet. Add someone by their friend code above."),
    .met = K("friends_nx.met", "PLAYERS YOU MET" DOT "%d"),
    .playing = K("friends_nx.playing", "Playing"),
    .playing_game = K("friends_nx.playing_game", "Playing %s"),
    .banned = K("friends_nx.banned", "Account closed"),
    .favorite = K("friends_nx.favorite", "Add to Favorites"),
    .unfavorite = K("friends_nx.unfavorite", "Remove from Favorites"),
    .favorite_tag = K("friends_nx.favorite_tag", "Favorite"),
    .block = K("friends_nx.block", "Block"),
    .block_again = K("friends_nx.block_again", "Press again to block"),
    .someone = K("friends_nx.someone", "A player"),
    .asking = K("friends_nx.asking", "Asking Nextendo Network..."),
};
MKWMP_STR_TABLE(kNx, kNxEn)
#define kNx (*kNx_get_())

static const struct {
    const char *title, *when, *online, *playing, *requests, *online_desc, *playing_desc, *requests_desc, *test, *test_desc,
        *test_title, *test_text, *locked, *locked_nx, *is_online, *is_playing, *is_playing_game, *wants, *online_body, *playing_body, *request_body,
        *more, *more_body;
} kNotifyEn = {
    .title = K("notify.title", "Notifications"),
    .when = K("notify.when", "Notify Me When"),
    .online = K("notify.online", "A friend comes online"),
    .playing = K("notify.playing", "A friend starts playing"),
    .requests = K("notify.requests", "Someone sends me a friend request"),
    .online_desc = K("notify.online_desc", "A notification when a friend opens the game or its start screen."),
    .playing_desc = K("notify.playing_desc", "A notification when a friend goes online in the game."),
    .requests_desc = K("notify.requests_desc", "A notification when someone asks to be your friend."),
    .test = K("notify.test", "Show a Test Notification"),
    .test_desc = K("notify.test_desc", "Shows a sample notification."),
    .test_title = K("notify.test_title", "Luna is online"),
    .test_text = K("notify.test_text", "This is what a friend notification looks like."),
    .locked = K("notify.locked", "Friend notifications need a server (Mods > MKWRecompMP > Options > Servers)."),
    .locked_nx = K("notify.locked_nx", "Link your Nextendo account to get friend notifications (Mods > MKWRecompMP > Options > Profile)."),
    .is_online = K("notify.is_online", "%s is online"),
    .is_playing = K("notify.is_playing", "%s is playing"),
    .is_playing_game = K("nx_friends.is_playing_game", "%s is playing %s"),
    .wants = K("notify.wants", "%s wants to be your friend"),
    .online_body = K("notify.online_body", "Your friend is on the server."),
    .playing_body = K("notify.playing_body", "Your friend is in MKW online."),
    .request_body = K("notify.request_body", "Open Friends to accept or decline."),
    .more = K("notify.more", "Friends: %d more"),
    .more_body = K("notify.more_body", "Open Friends to see what is new."),
};
MKWMP_STR_TABLE(kNotify, kNotifyEn)
#define kNotify (*kNotify_get_())

enum { LOCAL_NONE, LOCAL_NAME_RULE, LOCAL_CODE_RULE, LOCAL_COPIED, LOCAL_COPY_FAILED };
enum { SHOWN_FRIENDS = 250, SHOWN_REQUESTS = 50 };   // a build holds 512 descriptors: the rest is "and N more"

// The page's own state: the runtime's UI thread only.
static struct {
    char add[64];        // the "add a friend" field
    int local;           // LOCAL_*: the page's own line, in the note's place
    char confirm[48];    // the item whose Remove or Block was pressed once ("rm:Luna", "block:1002")
} P;

static void page_reset(void) { memset(&P, 0, sizeof P); }

// 1 when key's action was pressed for the second time; the first press only arms it.
static int confirmed(const char *key) {
    if (!strcmp(P.confirm, key)) {
        P.confirm[0] = 0;
        return 1;
    }
    snprintf(P.confirm, sizeof P.confirm, "%s", key);
    ui_invalidate();   // the label changes
    return 0;
}

static void more_line(const MkwUiBuilder *b, int total, int shown) {
    char line[64];
    if (total <= shown) return;
    snprintf(line, sizeof line, kFriends.more, total - shown);
    b->text(b, MKW_UI_TONE_DIM, line);
}

// ---- MKWMP servers
// the state of a friend as the tone of its line: offline is muted, the rest in the usual colour (the runtime puts a dot on an
// avatar by a tone: online and racing get the green one)
static uint32_t friend_tone(int offline) { return offline ? MKW_UI_TONE_DIM : MKW_UI_TONE_OK; }

// Whether a friend who plays is in this game: an account can be in any game of its Identity Provider, and a server with
// its own accounts says no game. The Identity Provider tells this one by the id it had first (NPLN_PRODUCT_ID).
static int in_this_game(const char *game) { return !game[0] || !strcmp(game, NPLN_PRODUCT_GAME) || !strcmp(game, NPLN_PRODUCT_ID); }

static const char *state_text(const SeatApiFriend *f, char *out, size_t cap) {
    if (strcmp(f->state, "playing")) return !strcmp(f->state, "online") ? kFriends.online : kFriends.offline;
    if (!f->game_name[0]) return in_this_game(f->game) ? kFriends.playing : kNx.playing;
    snprintf(out, cap, kNx.playing_game, f->game_name);
    return out;
}

static void note_text(const FriendsvcView *v, char *out, size_t cap) {
    out[0] = 0;
    if (v->note > FRIENDS_NOTE_NONE && v->note <= FRIENDS_REMOVED) snprintf(out, cap, kFriends.note[v->note], v->note_name);
    else if (v->note == FRIENDS_E_RATE_LIMITED) snprintf(out, cap, kFriends.error[v->note - FRIENDS_E_FIRST], (v->note_seconds + 59) / 60 > 0 ? (v->note_seconds + 59) / 60 : 1);
    else if (v->note == FRIENDS_E_REFUSED) snprintf(out, cap, kFriends.error[v->note - FRIENDS_E_FIRST], v->note_detail);
    else if (v->note >= FRIENDS_E_FIRST && v->note < FRIENDS_E_REFUSED) snprintf(out, cap, "%s", kFriends.error[v->note - FRIENDS_E_FIRST]);
}

// The page "friends" is a drawer on this runtime (it took the home bar's Y shortcut): its header holds the title and
// "N of M online", so the content does not repeat them. Written by mkwmp_page_friends_badges, read by the builds.
static int32_t g_drawer;

static void build_mkwmp(const MkwUiBuilder *b, int drawer) {
    static FriendsvcView V;   // the UI thread's
    const char *const kRequest[] = {kFriends.accept, kFriends.decline};
    const char *const kSent[] = {kFriends.cancel};
    MkwUiIcon lock = ui_icon("globe");
    char line[300], id[48];
    friendsvc_view(&V);
    OnlineSnapshot s;
    online_core_snapshot(&s);
    if (V.state == FRIENDSVC_OFF || (V.state == FRIENDSVC_NO_ACCOUNT && !s.account_read)) {
        b->busy(b, kFriends.reading);
        return;
    }
    if (V.state == FRIENDSVC_NO_ACCOUNT) {
        if (!s.server[0]) b->card(b, "fr.locked", kFriends.locked_title, kFriends.locked_text, &lock, MKW_UI_TONE_NORMAL);
        else b->text(b, MKW_UI_TONE_NORMAL, kFriends.register_first);
        return;
    }
    if (V.state == FRIENDSVC_NO_CONSENT) {
        b->text(b, MKW_UI_TONE_WARN, kFriends.no_consent);
        return;
    }
    if (!drawer && V.loaded && V.list.nfriends > 0) {
        snprintf(line, sizeof line, kFriends.summary, V.online, V.list.nfriends);
        b->text(b, MKW_UI_TONE_DIM, line);
    }

    // add by gamertag
    if (b->row_text(b, "fr.add", kFriends.add, kFriends.add_hint, P.add, SEATAPI_NAME_MAX + 1, 0) |
        ui_paste(b, "fr.add.paste", P.add, SEATAPI_NAME_MAX + 1)) {
        size_t k = 0;
        for (size_t i = 0; P.add[i]; i++)
            if (P.add[i] != ' ' && P.add[i] != '\t') P.add[k++] = P.add[i];   // a gamertag has no spaces
        P.add[k] = 0;
        P.local = LOCAL_NONE;
    }
    if (V.busy) b->disabled(b, 1);
    if (b->button(b, "fr.add.go", kFriends.add_button, MKW_UI_BUTTON_PRIMARY) && !V.busy) {
        if (!seatapi_name_ok(P.add)) {
            P.local = LOCAL_NAME_RULE;
            friendsvc_note_clear();
        } else {
            P.local = LOCAL_NONE;
            if (friendsvc_act(FRIENDS_ADD, P.add)) P.add[0] = 0;
        }
        ui_invalidate();
    }
    if (V.busy) b->disabled(b, 0);

    // exactly one message line
    note_text(&V, line, sizeof line);
    if (V.busy) b->busy(b, kFriends.asking);
    else if (P.local == LOCAL_NAME_RULE) b->text(b, MKW_UI_TONE_ERROR, kFriends.name_rule);
    else if (line[0]) b->text(b, friends_note_failed(V.note) ? MKW_UI_TONE_ERROR : MKW_UI_TONE_OK, line);
    else if (!V.loaded) b->busy(b, kFriends.loading);
    else b->text(b, MKW_UI_TONE_DIM, kFriends.on_server);
    if (!V.loaded) return;

    const SeatApiFriends *l = &V.list;
    if (l->nincoming > 0) {
        snprintf(line, sizeof line, kFriends.requests, l->nincoming);
        b->section(b, line);
        b->list_begin(b, "fr.in", NULL);
        for (int i = 0; i < l->nincoming && i < SHOWN_REQUESTS; i++) {
            snprintf(id, sizeof id, "fr.in.%s", l->incoming[i].name);
            int pressed = ui_person_item(b, id, l->incoming[i].name, l->incoming[i].name, kFriends.wants, 0, MKW_UI_TONE_NORMAL, kRequest, 2);
            if (pressed == 2) friendsvc_act(FRIENDS_ACCEPT, l->incoming[i].name);
            else if (pressed == 3) friendsvc_act(FRIENDS_DECLINE, l->incoming[i].name);
        }
        b->list_end(b);
    }
    if (l->nfriends > 0) {   // as the server orders them: racing, online, offline, by name in each
        snprintf(line, sizeof line, kFriends.friends, V.online);
        b->section(b, line);
        b->list_begin(b, "fr.list", NULL);
        for (int i = 0; i < l->nfriends && i < SHOWN_FRIENDS; i++) {
            char key[48], state[160];
            snprintf(id, sizeof id, "fr.f.%s", l->friends[i].name);
            snprintf(key, sizeof key, "rm:%s", l->friends[i].name);
            const char *actions[1] = {!strcmp(P.confirm, key) ? kFriends.remove_again : kFriends.remove};
            if (ui_person_item(b, id, l->friends[i].name, l->friends[i].name, state_text(&l->friends[i], state, sizeof state), 0, friend_tone(!strcmp(l->friends[i].state, "offline")), actions, 1) == 2 &&
                confirmed(key))
                friendsvc_act(FRIENDS_REMOVE, l->friends[i].name);
        }
        b->list_end(b);
    }
    if (l->noutgoing > 0) {
        snprintf(line, sizeof line, kFriends.sent, l->noutgoing);
        b->section(b, line);
        b->list_begin(b, "fr.out", NULL);
        for (int i = 0; i < l->noutgoing && i < SHOWN_REQUESTS; i++) {
            snprintf(id, sizeof id, "fr.out.%s", l->outgoing[i].name);
            if (ui_person_item(b, id, l->outgoing[i].name, l->outgoing[i].name, kFriends.request_sent, 0, MKW_UI_TONE_NORMAL, kSent, 1) == 2)
                friendsvc_act(FRIENDS_CANCEL, l->outgoing[i].name);
        }
        b->list_end(b);
    }
    if (!l->nincoming && !l->nfriends && !l->noutgoing) b->text(b, MKW_UI_TONE_DIM, kFriends.empty);
}

// ---- Nextendo Network
static const char *nx_name(const NxPerson *p) { return p->name[0] ? p->name : p->friend_code[0] ? p->friend_code : kNx.someone; }

static void nx_state_text(const NxPerson *f, char *out, size_t cap) {
    if (f->banned) snprintf(out, cap, "%s", kNx.banned);
    else if (f->state != NX_STATE_PLAYING) snprintf(out, cap, "%s", f->state == NX_STATE_ONLINE ? kFriends.online : kFriends.offline);
    else {
        char playing[120];
        if (f->game[0]) snprintf(playing, sizeof playing, kNx.playing_game, f->game);
        else snprintf(playing, sizeof playing, "%s", kNx.playing);
        snprintf(out, cap, "%s%s%s", playing, f->detail[0] ? DOT : "", f->detail);
    }
}

static int ci_cmp(const char *a, const char *b) {
    for (;; a++, b++) {
        int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : (unsigned char)*a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : (unsigned char)*b;
        if (x != y || !x) return x - y;
    }
}

// Who plays and who is online first, favourites before the others, by name.
static int nx_before(const NxPerson *a, const NxPerson *b) {
    int sa = a->banned ? NX_STATE_OFFLINE : a->state, sb = b->banned ? NX_STATE_OFFLINE : b->state;
    if (sa != sb) return sa > sb;
    if (!a->favorite != !b->favorite) return a->favorite != 0;
    int c = ci_cmp(a->name, b->name);
    return c ? c < 0 : a->pid < b->pid;
}

static void build_nx(const MkwUiBuilder *b, const NxView *account, const NxFriendsView *view, int drawer);
void mkwmp_page_friends_build_nx(const MkwUiBuilder *b, const NxView *account, const NxFriendsView *view) {
    build_nx(b, account, view, 0);
}

static void build_nx(const MkwUiBuilder *b, const NxView *account, const NxFriendsView *view, int drawer) {
    const char *const kRequest[] = {kFriends.accept, kFriends.decline};
    const char *const kMet[] = {kFriends.add_button};
    static int16_t order[NX_FRIENDS_MAX];   // the UI thread's
    static uint32_t ordered_rev;
    static const NxFriendsView *ordered_of;
    MkwUiIcon star = ui_icon("star");
    char line[300], id[48], key[48];
    if (!ui_builder_ok(b) || !account || !view) return;
    if (!account->linked) {
        b->card(b, "fr.locked", kNx.locked_title, kNx.locked_text, &star, MKW_UI_TONE_NORMAL);
        return;
    }
    const NxFriendList *l = &view->list;
    int n_friends = l->n_friends < NX_FRIENDS_MAX ? l->n_friends : NX_FRIENDS_MAX;
    int online = 0;
    for (int i = 0; i < n_friends; i++) online += !l->friends[i].banned && l->friends[i].state != NX_STATE_OFFLINE;
    if (!drawer && view->loaded && n_friends > 0) {
        snprintf(line, sizeof line, kFriends.summary, online, n_friends);
        b->text(b, MKW_UI_TONE_DIM, line);
    }
    if (account->friend_code[0]) {
        if (b->row_action(b, "fr.nx.code", kNx.my_code, account->friend_code, HAVE_CLIPBOARD ? kNx.copy_desc : NULL) && HAVE_CLIPBOARD)
            P.local = plat_clipboard_set(account->friend_code) ? LOCAL_COPIED : LOCAL_COPY_FAILED;
    }
    if (b->row_text(b, "fr.add", kFriends.add, kNx.add_hint, P.add, 40, 0) | ui_paste(b, "fr.add.paste", P.add, 40)) P.local = LOCAL_NONE;
    if (view->busy) b->disabled(b, 1);
    if (b->button(b, "fr.add.go", kFriends.add_button, MKW_UI_BUTTON_PRIMARY) && !view->busy) {
        char code[20];
        if (!nx_friend_code(P.add, code)) P.local = LOCAL_CODE_RULE;
        else {
            P.local = LOCAL_NONE;
            if (nx_friends_add(P.add)) P.add[0] = 0;
        }
        ui_invalidate();
    }
    if (view->busy) b->disabled(b, 0);

    if (view->busy) b->busy(b, kNx.asking);
    else if (P.local == LOCAL_CODE_RULE) b->text(b, MKW_UI_TONE_ERROR, kNx.code_rule);
    else if (P.local == LOCAL_COPIED) b->text(b, MKW_UI_TONE_OK, kNx.copied);
    else if (P.local == LOCAL_COPY_FAILED) b->text(b, MKW_UI_TONE_ERROR, kNx.copy_failed);
    else if (view->note[0]) b->text(b, view->note_error ? MKW_UI_TONE_ERROR : MKW_UI_TONE_OK, view->note);
    else if (!view->loaded) b->busy(b, kFriends.loading);
    else b->text(b, MKW_UI_TONE_DIM, kNx.hint);
    if (!view->loaded) return;

    int n_in = l->n_incoming < NX_PEOPLE_MAX ? l->n_incoming : NX_PEOPLE_MAX;
    int n_sent = l->n_sent < NX_PEOPLE_MAX ? l->n_sent : NX_PEOPLE_MAX;
    int n_recent = view->n_recent < NX_RECENT_SHOWN ? view->n_recent : NX_RECENT_SHOWN;
    if (n_in > 0) {
        snprintf(line, sizeof line, kFriends.requests, n_in);
        b->section(b, line);
        b->list_begin(b, "fr.in", NULL);
        for (int i = 0; i < n_in && i < SHOWN_REQUESTS; i++) {
            const NxPerson *p = &l->incoming[i];
            snprintf(id, sizeof id, "fr.nxin.%lld", (long long)p->pid);
            int pressed = ui_person_item(b, id, nx_name(p), nx_name(p), kFriends.wants, avatar_texture(p->pid), MKW_UI_TONE_NORMAL, kRequest, 2);
            if (pressed == 2) nx_friends_act(NX_VERB_ACCEPT, p->pid);
            else if (pressed == 3) nx_friends_act(NX_VERB_DECLINE, p->pid);
        }
        b->list_end(b);
        more_line(b, n_in, SHOWN_REQUESTS);
    }
    if (n_friends > 0) {
        if (ordered_of != view || ordered_rev != view->rev || b->opened) {   // sorted once per list, not per frame
            for (int i = 0; i < n_friends; i++) {
                int k = i;
                for (; k > 0 && nx_before(&l->friends[i], &l->friends[order[k - 1]]); k--) order[k] = order[k - 1];
                order[k] = (int16_t)i;
            }
            ordered_of = view, ordered_rev = view->rev;
        }
        snprintf(line, sizeof line, kFriends.friends, online);
        b->section(b, line);
        b->list_begin(b, "fr.list", NULL);
        for (int i = 0; i < n_friends && i < SHOWN_FRIENDS; i++) {
            const NxPerson *f = &l->friends[order[i]];
            char title[120], detail[300], block[48];
            snprintf(id, sizeof id, "fr.nx.%lld", (long long)f->pid);
            snprintf(key, sizeof key, "rm:%lld", (long long)f->pid);
            snprintf(block, sizeof block, "block:%lld", (long long)f->pid);
            snprintf(title, sizeof title, "%s", f->name[0] ? f->name : kNx.someone);   // (the font has no star: a favourite is told in words)
            {
                char state[260];
                nx_state_text(f, state, sizeof state);
                snprintf(detail, sizeof detail, "%s%s%s", f->favorite ? kNx.favorite_tag : "", f->favorite ? DOT : "", state);
            }
            const char *actions[3] = {f->favorite ? kNx.unfavorite : kNx.favorite,
                                      !strcmp(P.confirm, key) ? kFriends.remove_again : kFriends.remove,
                                      !strcmp(P.confirm, block) ? kNx.block_again : kNx.block};
            int pressed = ui_person_item(b, id, nx_name(f), title, detail, avatar_texture(f->pid), friend_tone(f->banned || f->state == NX_STATE_OFFLINE), actions, 3);
            if (pressed == 2) nx_friends_favorite(f->pid, !f->favorite);
            else if (pressed == 3 && confirmed(key)) nx_friends_act(NX_VERB_REMOVE, f->pid);
            else if (pressed == 4 && confirmed(block)) nx_friends_act(NX_VERB_BLOCK, f->pid);
        }
        b->list_end(b);
        more_line(b, n_friends, SHOWN_FRIENDS);
    }
    if (n_sent > 0) {   // the network cannot take a request back: no action
        snprintf(line, sizeof line, kFriends.sent, n_sent);
        b->section(b, line);
        b->list_begin(b, "fr.out", NULL);
        for (int i = 0; i < n_sent && i < SHOWN_REQUESTS; i++) {
            snprintf(id, sizeof id, "fr.nxout.%lld", (long long)l->sent[i].pid);
            ui_person_item(b, id, nx_name(&l->sent[i]), nx_name(&l->sent[i]), kFriends.request_sent, avatar_texture(l->sent[i].pid), MKW_UI_TONE_NORMAL, NULL, 0);
        }
        b->list_end(b);
        more_line(b, n_sent, SHOWN_REQUESTS);
    }
    if (n_recent > 0) {
        snprintf(line, sizeof line, kNx.met, n_recent);
        b->section(b, line);
        b->list_begin(b, "fr.met", NULL);
        for (int i = 0; i < n_recent; i++) {
            const NxPerson *p = &view->recent[i];
            int has_code = p->friend_code[0] != 0;
            snprintf(id, sizeof id, "fr.nxmet.%lld", (long long)p->pid);
            if (ui_person_item(b, id, nx_name(p), nx_name(p), p->friend_code, avatar_texture(p->pid), MKW_UI_TONE_NORMAL, has_code ? kMet : NULL, has_code) == 2)
                nx_friends_add(p->friend_code);
        }
        b->list_end(b);
    }
    if (!n_in && !n_friends && !n_sent && !n_recent) b->text(b, MKW_UI_TONE_DIM, kNx.empty);
}

// ---- the page (a drawer where the runtime has them), and the entry Friends of the page "online"
// user: non-NULL for the page "friends", NULL for the entry.
static void build_friends(const MkwUiBuilder *b, void *user) {
    static NxFriendsView nxv;   // some 200 KB: the UI thread's, copied again only when the list moved
    static int have;
    if (!ui_builder_ok(b)) return;
    int drawer = user != NULL && plat_load(&g_drawer);
    NxView nx;
    nextendo_view(&nx);
    if (b->opened) {
        page_reset();
        friendsvc_note_clear();
        friendsvc_wake();   // the account may have changed in Options since
    }
    if (!drawer) b->section(b, kFriends.title);   // a drawer's header says it
    if (!nx.loaded) {
        b->busy(b, kFriends.reading);
        return;
    }
    if (nx.play_on != NX_PLAY_NEXTENDO) {
        build_mkwmp(b, drawer);
        return;
    }
    if (b->opened) nx_friends_open();   // asked sooner while a page shows the lists
    if (!have || nxv.rev != nx_friends_rev()) nx_friends_view(&nxv), have = 1;
    build_nx(b, &nx, &nxv, drawer);
}

static void *const kPageUser = (void *)(uintptr_t)1;   // build_friends: the page, not the entry

// The page "friends": a drawer with the friends icon and "N of M online" in its header (sub NULL: none yet). A runtime
// without drawers reads none of that and shows it as a page.
static int register_page(const char *sub) {
    return ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "friends", UI_TITLE(kFriendsEn.title), .build = build_friends,
                               .user = kPageUser, .present = MKW_UI_PRESENT_DRAWER, .icon = ui_icon("friends"), .subtitle = sub});
}

// ---- the home screen's items and the entry's badge
static PlatLock g_badge_lock = PLAT_LOCK_INIT;
static int g_badge_online = -1, g_badge_requests = -1, g_badge_total = -1, g_online_order;
static int g_shortcut = -1;   // the runtime took the Y shortcut (1) or refused it (0: one from before shortcuts); -1 not asked

void mkwmp_page_friends_badges(void) {
    int online = 0, requests = 0, total = 0;
    NxView nx;
    nextendo_view(&nx);
    if (nx.loaded && nx.play_on == NX_PLAY_NEXTENDO) {
        if (nx.mode) nx_friends_counts(&online, &requests), total = nx_friends_total();
    } else {
        friendsvc_counts(&online, &requests);
        total = friendsvc_total();
    }
    plat_lock(&g_badge_lock);
    if (online != g_badge_online || requests != g_badge_requests || total != g_badge_total) {
        char sub[48];
        g_badge_online = online, g_badge_requests = requests, g_badge_total = total;
        // the drawer's header: "5 of 8 online" once there is a friend to count
        if (total > 0) snprintf(sub, sizeof sub, kFriends.summary, online, total);
        register_page(total > 0 ? sub : NULL);
        ui_home((MkwUiHomeItem){.kind = MKW_UI_HOME_DOCK, .id = "friends", UI_TITLE(kFriendsEn.title), .icon = ui_icon("friends"),
                                .badge = requests, .tone = requests ? MKW_UI_TONE_INFO : MKW_UI_TONE_NORMAL, .page = "friends"});
        // the home bar's "(Y) Friends", the requests waiting as its badge; the drawer opens on Y
        if (g_shortcut != 0)
            g_shortcut = ui_home((MkwUiHomeItem){.kind = MKW_UI_HOME_SHORTCUT, .id = "friends-y", UI_TITLE(kFriendsEn.title),
                                                 .icon = ui_icon("friends"), .badge = requests,
                                                 .tone = requests ? MKW_UI_TONE_INFO : MKW_UI_TONE_NORMAL, .page = "friends",
                                                 .button = MKW_UI_BUTTON_Y});
        // a runtime from before shortcuts refuses it (mkw_ui.h: fall back to a DOCK item): the dock icon above opens
        // Friends there, as a page (such a runtime reads no drawer field either)
        plat_store(&g_drawer, g_shortcut == 1);
        ui_nav((MkwUiNavItem){.page = "online", .id = "friends", UI_LABEL(kFriendsEn.title), .icon = ui_icon("friends"),
                              .badge = requests, .order = g_online_order, .build = build_friends});
    }
    plat_unlock(&g_badge_lock);
}

// ---- toasts for what is new in an MKWMP server's list (the friends service's thread)
static void on_events(const FriendEvent *events, int n) {
    char title[200];
    for (int i = 0; i < n && i < 3; i++) {
        const char *fmt = events[i].kind == FRIEND_EV_ONLINE ? kNotify.is_online
                        : events[i].kind == FRIEND_EV_PLAYING ? kNotify.is_playing : kNotify.wants;
        const char *body = events[i].kind == FRIEND_EV_ONLINE ? kNotify.online_body
                         : events[i].kind == FRIEND_EV_PLAYING ? (in_this_game(events[i].game) ? kNotify.playing_body : "") : kNotify.request_body;
        if (events[i].game_name[0]) snprintf(title, sizeof title, kNotify.is_playing_game, events[i].name, events[i].game_name);
        else snprintf(title, sizeof title, fmt, events[i].name);
        ui_toast(events[i].kind == FRIEND_EV_REQUEST ? MKW_UI_TONE_INFO : MKW_UI_TONE_OK, NULL, title, body);
    }
    if (n > 3) {   // the runtime shows four at once
        snprintf(title, sizeof title, kNotify.more, n - 3);
        ui_toast(MKW_UI_TONE_INFO, NULL, title, kNotify.more_body);
    }
}

// ---- Options > Notifications. The switches are read and written on the core's worker (the settings are the
// host's); the build shows what it last read.
static const char *const kNotifyKeys[3] = {"notify_online", "notify_playing", "notify_requests"};
static int32_t g_notify_on[3] = {1, 1, 1}, g_notify_read;

static void job_notify_read(void *arg) {
    (void)arg;
    for (int i = 0; i < 3; i++) {
        char v[8] = "";
        online_core_setting_get(kNotifyKeys[i], v, sizeof v);
        plat_store(&g_notify_on[i], strcmp(v, "0") != 0);   // on unless turned off
    }
    plat_store(&g_notify_read, 1);
    ui_invalidate();
}

static void job_notify_write(void *arg) {   // arg: the switch's index * 2 + its value
    uintptr_t what = (uintptr_t)arg;
    if (what / 2 < 3) online_core_setting_set(kNotifyKeys[what / 2], what & 1 ? "1" : "0");
}

static void build_notifications(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    if (b->opened) online_core_post(job_notify_read, NULL);
    b->section(b, kNotify.title);
    if (!plat_load(&g_notify_read)) {
        b->busy(b, kFriends.reading);
        return;
    }
    NxView nx;
    nextendo_view(&nx);
    FriendsvcView *v = NULL;
    static FriendsvcView V;
    if (nx.loaded && nx.play_on == NX_PLAY_NEXTENDO) {
        if (!nx.linked) b->text(b, MKW_UI_TONE_DIM, kNotify.locked_nx);
    } else {
        friendsvc_view(v = &V);
        if (v->state == FRIENDSVC_NO_ACCOUNT) b->text(b, MKW_UI_TONE_DIM, kNotify.locked);
    }
    b->text(b, MKW_UI_TONE_NORMAL, kNotify.when);
    const char *const labels[3] = {kNotify.online, kNotify.playing, kNotify.requests};
    const char *const descs[3] = {kNotify.online_desc, kNotify.playing_desc, kNotify.requests_desc};
    for (int i = 0; i < 3; i++) {
        char id[32];
        int on = plat_load(&g_notify_on[i]) != 0;
        snprintf(id, sizeof id, "ntf.%s", kNotifyKeys[i] + 7);   // ntf.online, ntf.playing, ntf.requests
        if (b->row_toggle(b, id, labels[i], descs[i], &on)) {
            plat_store(&g_notify_on[i], on != 0);
            online_core_post(job_notify_write, (void *)(uintptr_t)(i * 2 + (on != 0)));
        }
    }
    if (b->row_action(b, "ntf.test", kNotify.test, NULL, kNotify.test_desc))
        ui_toast(MKW_UI_TONE_OK, "notify-test", kNotify.test_title, kNotify.test_text);
}

int mkwmp_page_friends_register(int notifications_order, int online_order) {
    page_reset();
    plat_store(&g_notify_read, 0);
    plat_lock(&g_badge_lock);
    g_badge_online = g_badge_requests = g_badge_total = -1, g_online_order = online_order, g_shortcut = -1;
    plat_unlock(&g_badge_lock);
    plat_store(&g_drawer, 0);
    int ok = register_page(NULL);
    ok &= ui_nav((MkwUiNavItem){.page = "options", .id = "notifications", UI_LABEL(kNotifyEn.title), .icon = ui_icon("bell"),
                                .order = notifications_order, .build = build_notifications});
    mkwmp_page_friends_badges();   // the dock icon, the side entry and online/friends, with nothing to count yet
    friendsvc_on_events(on_events);
    friendsvc_on_changed(mkwmp_page_friends_badges);
    friendsvc_start();
    return ok;
}
