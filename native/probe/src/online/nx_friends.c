// See nx_friends.h. g_lock guards what a page shows and what the player asked for (copies only). Everything else
// (the roster's pace, the watch, the presence, the lobby count) belongs to the service's thread, which is the only one
// that calls nx_friends_service, nx_friends_goodbye and nx_friends_reset while it runs.
#include "../ui/strings.h"
#include "nx_friends.h"

#include "../plat.h"
#include "core.h"
#include "nx_avatars.h"
#include "nx_json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    EVERY_MS = 30000, FAST_MS = 10000, FAST_FOR_MS = 60000, SIGNED_OUT_WAIT_S = 300, EXTRAS_EVERY_MS = 60000,
    PRESENCE_EVERY_MS = 60000, PRESENCE_TICK_MS = 3000, LOBBIES_EVERY_MS = 45000, LOBBIES_STALE_MS = 5 * 60000,
    LOBBIES_WANTED_MS = 60000, DEBOUNCE_MS = 5 * 60000, AT_ONCE = 3, GOODBYE_MS = 3000,
    LIST_BODY = 768 * 1024, SMALL_BODY = 96 * 1024, ACTIONS = 8, TOLD = 256, EVENTS = 16,
};

// ---- pure: text ---------------------------------------------------------------------------------------------------
// A text of someone else's as one short line: no control characters, at most `most` characters, nothing around it.
static void clean(const char *value, char *out, size_t cap, int most) {
    char raw[512];
    if (cap) out[0] = 0;
    if (!nxj_text(value, raw, sizeof raw)) return;
    size_t k = 0;
    int chars = 0;
    for (const unsigned char *p = (const unsigned char *)raw; *p && chars < most;) {
        int n = *p < 0x80 ? 1 : (*p & 0xe0) == 0xc0 ? 2 : (*p & 0xf0) == 0xe0 ? 3 : (*p & 0xf8) == 0xf0 ? 4 : 1;
        for (int i = 1; i < n; i++)
            if ((p[i] & 0xc0) != 0x80) n = i;   // cut short: what is there
        int control = *p < 0x20 || *p == 0x7f || (*p == 0xc2 && n == 2 && p[1] < 0xa0);
        if (!control && (k || *p != ' ')) {   // nothing in front
            if (k + (size_t)n >= cap) break;
            memcpy(out + k, p, (size_t)n);
            k += (size_t)n;
            chars++;
        }
        p += n;
    }
    while (k && out[k - 1] == ' ') k--;
    if (cap) out[k] = 0;
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static int contains_ci(const char *text, const char *what) {
    size_t n = strlen(what);
    for (; *text; text++) {
        size_t i = 0;
        while (i < n && text[i] && lower(text[i]) == what[i]) i++;
        if (i == n) return 1;
    }
    return 0;
}

static int compare_ci(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if (lower(*a) != lower(*b)) return (unsigned char)lower(*a) < (unsigned char)lower(*b) ? -1 : 1;
    return *a ? 1 : *b ? -1 : 0;
}

// What a friend plays, as a page says it: "MKW" for the game (its title id, or its title), another game's own title
// as the network gives it, "" when it gives none. The game's full name and its maker's are never shown.
static void game_name(const char *app_id, const char *title_value, char *out, size_t cap) {
    static const char kTitle[] = "kart" " world", kMaker[] = "nin" "tendo";
    char name[200], id[40];
    clean(title_value, name, sizeof name, 48);
    clean(app_id, id, sizeof id, 32);
    if (!compare_ci(id, NX_TITLE_ID) || contains_ci(name, kTitle)) snprintf(out, cap, "MKW");
    else snprintf(out, cap, "%s", contains_ci(name, kMaker) ? "" : name);
}

// ---- pure: the lists ----------------------------------------------------------------------------------------------
static int person(const char *v, NxPerson *out) {
    memset(out, 0, sizeof *out);
    if (!nxj_is_object(v) || !nxj_id(nxj_get(v, "pid"), &out->pid) || out->pid <= 0) return 0;
    clean(nxj_get(v, "name"), out->name, sizeof out->name, 64);
    if (!out->name[0]) clean(nxj_get(v, "username"), out->name, sizeof out->name, 64);
    clean(nxj_get(v, "friend_code"), out->friend_code, sizeof out->friend_code, 32);
    nextendo_account_hex(v, out->account);
    nx_look_of(v, out->color, out->look);
    return 1;
}

static int friend_of(const char *v, NxPerson *out) {
    static const char *const kTitleKeys[] = {"title", "app_name", "game", "name"};
    if (!person(v, out)) return 0;
    nxj_bool(nxj_get(v, "banned"), &out->banned);
    nxj_bool(nxj_get(v, "favorite"), &out->favorite);
    const char *presence = nxj_get(v, "presence");
    int64_t status = 0;
    nxj_int(nxj_get(presence, "status"), &status);
    out->state = out->banned ? NX_STATE_OFFLINE : status >= 2 ? NX_STATE_PLAYING : status == 1 ? NX_STATE_ONLINE : NX_STATE_OFFLINE;
    if (out->state == NX_STATE_PLAYING) {
        const char *title = NULL;
        for (size_t i = 0; i < sizeof kTitleKeys / sizeof kTitleKeys[0] && !title; i++) {
            char probe[8];
            const char *t = nxj_get(presence, kTitleKeys[i]);
            clean(t, probe, sizeof probe, 4);
            if (probe[0]) title = t;
        }
        const char *app = nxj_get(presence, "app_id");
        if (!nxj_is_string(app)) app = nxj_get(presence, "title_id");
        game_name(app, title, out->game, sizeof out->game);
        const char *detail = nxj_get(presence, "app_detail");
        if (!nxj_is_string(detail)) detail = nxj_get(presence, "detail");
        clean(detail, out->detail, sizeof out->detail, 64);
    }
    return 1;
}

static int listed(const NxPerson *people, int n, int64_t pid) {
    for (int i = 0; i < n; i++)
        if (people[i].pid == pid) return 1;
    return 0;
}

static int people_of(const char *array, NxPerson *out, int cap) {
    if (!nxj_is_array(array)) return -1;
    int n = 0;
    for (const char *e = nxj_first(array); e && n < cap; e = nxj_next(e)) {
        NxPerson p;
        if (!nxj_is_object(e)) {   // a bare pid
            memset(&p, 0, sizeof p);
            if (!nxj_id(e, &p.pid) || p.pid <= 0) continue;
            snprintf(p.look, sizeof p.look, "%s", NX_AVATAR_NO_KEY);
        } else if (!person(e, &p)) continue;
        if (!listed(out, n, p.pid)) out[n++] = p;
    }
    return n;
}

int nx_people_parse(const char *body, const char *key, NxPerson *out, int cap) {
    return people_of(nxj_get(nxj_value(body), key), out, cap);
}

int nx_friends_parse(const char *body, NxFriendList *out) {
    memset(out, 0, sizeof *out);
    const char *v = nxj_value(body), *friends = nxj_get(v, "friends");
    if (!nxj_is_array(friends)) return 0;
    for (const char *e = nxj_first(friends); e && out->n_friends < NX_FRIENDS_MAX; e = nxj_next(e)) {
        NxPerson p;
        if (friend_of(e, &p) && !listed(out->friends, out->n_friends, p.pid)) out->friends[out->n_friends++] = p;
    }
    int n = people_of(nxj_get(v, "requests"), out->incoming, NX_PEOPLE_MAX);
    out->n_incoming = n < 0 ? 0 : n;
    n = people_of(nxj_get(v, "sent"), out->sent, NX_PEOPLE_MAX);
    out->n_sent = n < 0 ? 0 : n;
    return 1;
}

static int game_rank(int state) { return state == NX_STATE_PLAYING ? 0 : state == NX_STATE_ONLINE ? 1 : 2; }

int nx_friends_for_game(const NxFriendList *list, int64_t self, const char *self_account, int *order, int cap) {
    int all[NX_FRIENDS_MAX], n = 0, kept = 0;
    for (int i = 0; i < list->n_friends; i++)
        if (list->friends[i].account[0] && list->friends[i].pid != self) all[n++] = i;
    for (int i = 1; i < n; i++) {   // who plays, who is online, who is offline; by name, then by pid
        int at = all[i], j = i;
        for (; j > 0; j--) {
            const NxPerson *a = &list->friends[all[j - 1]], *b = &list->friends[at];
            int c = game_rank(a->state) - game_rank(b->state);
            if (!c) c = compare_ci(a->name, b->name);
            if (!c) c = a->pid < b->pid ? -1 : 1;
            if (c <= 0) break;
            all[j] = all[j - 1];
        }
        all[j] = at;
    }
    for (int i = 0; i < n && kept < cap; i++) {
        const char *account = list->friends[all[i]].account;
        int twice = self_account && self_account[0] && !strcmp(account, self_account);
        for (int k = 0; k < kept && !twice; k++) twice = !strcmp(list->friends[order[k]].account, account);
        if (!twice) order[kept++] = all[i];
    }
    return kept;
}

size_t nx_friends_game_json(const NxFriendList *list, int64_t self, const char *self_account, char *out, size_t cap) {
    int order[NX_GAME_FRIENDS];
    int n = nx_friends_for_game(list, self, self_account, order, NX_GAME_FRIENDS);
    size_t k = (size_t)snprintf(out, cap, "{\"friends\":[");
    for (int i = 0; i < n && k < cap; i++) {
        const NxPerson *f = &list->friends[order[i]];
        // 1 to 20 characters, as UTF-8, with nothing the game's reader would have to unescape
        char name[100];
        size_t m = 0;
        int chars = 0;
        for (const unsigned char *p = (const unsigned char *)f->name; *p && chars < NX_GAME_NAME;) {
            int len = *p < 0x80 ? 1 : (*p & 0xe0) == 0xc0 ? 2 : (*p & 0xf0) == 0xe0 ? 3 : 4;
            if (*p != '"' && *p != '\\') {
                for (int b = 0; b < len && p[b]; b++) name[m++] = (char)p[b];
                chars++;
            }
            for (int b = 0; b < len && *p; b++) p++;
        }
        while (m && name[m - 1] == ' ') m--;
        name[m] = 0;
        k += (size_t)snprintf(out + k, cap - k, "%s{\"name\":\"%s\",\"online\":%s,\"account\":\"%s\"}", i ? "," : "",
                              name[0] ? name : "Player", f->state != NX_STATE_OFFLINE ? "true" : "false", f->account);
    }
    if (k < cap) k += (size_t)snprintf(out + k, cap - k, "]}");
    if (k >= cap) {
        if (cap) out[0] = 0;
        return 0;
    }
    return k;
}

int nx_friend_code(const char *typed, char out[20]) {
    out[0] = 0;
    const unsigned char *p = (const unsigned char *)(typed ? typed : "");
    while (*p == ' ' || *p == '\t') p++;
    if ((p[0] == 'S' || p[0] == 's') && (p[1] == 'W' || p[1] == 'w')) p += 2;
    char digits[13];
    int n = 0;
    while (*p) {
        int d = -1, len = 1;
        if (*p >= '0' && *p <= '9') d = *p - '0';
        else if (p[0] == 0xef && p[1] == 0xbc && p[2] >= 0x90 && p[2] <= 0x99) d = p[2] - 0x90, len = 3;   // full-width digits
        else if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '-' || *p == '.') len = 1;
        else if (p[0] == 0xe2 && p[1] == 0x80 && (p[2] == 0x90 || p[2] == 0x93 || p[2] == 0x94)) len = 3;   // other dashes
        else if (p[0] == 0xef && p[1] == 0xbc && p[2] == 0x8d) len = 3;                                    // a full-width one
        else if (p[0] == 0xe3 && p[1] == 0x80 && p[2] == 0x80) len = 3;                                    // a wide space
        else if (p[0] == 0xc2 && p[1] == 0xa0) len = 2;                                                    // a hard space
        else return 0;
        if (d >= 0) {
            if (n == 12) return 0;
            digits[n++] = (char)('0' + d);
        }
        p += len;
    }
    if (n != 12) return 0;
    snprintf(out, 20, "SW-%.4s-%.4s-%.4s", digits, digits + 4, digits + 8);
    return 1;
}

int nx_backoff_s(int failures) { return failures <= 1 ? 30 : failures >= 5 ? 300 : (30 << (failures - 1)) > 300 ? 300 : 30 << (failures - 1); }

int nx_lobby_players(const char *body, const char *title_id) {
    const char *games = nxj_get(nxj_value(body), "games");
    if (!nxj_is_array(games)) return -1;
    long long total = 0;
    for (const char *game = nxj_first(games); game; game = nxj_next(game)) {
        const char *titles = nxj_get(game, "titles");
        int serves = 0;
        for (const char *t = nxj_first(titles); t && !serves; t = nxj_next(t)) {
            char id[40];
            serves = nxj_str(t, id, sizeof id) && !compare_ci(id, title_id);
        }
        if (!serves) continue;
        int rooms = 1;
        const char *lobbies = nxj_get(game, "lobbies");
        if ((nxj_bool(nxj_get(game, "roomsAvailable"), &rooms) && !rooms) || !nxj_is_array(lobbies)) return -1;
        for (const char *lobby = nxj_first(lobbies); lobby; lobby = nxj_next(lobby)) {
            int64_t count = 0;
            if (!nxj_is_object(lobby)) continue;
            if (nxj_int(nxj_get(lobby, "count"), &count)) total += count > 0 ? count : 0;
            else
                for (const char *p = nxj_first(nxj_get(lobby, "players")); p; p = nxj_next(p)) total++;
        }
    }
    return total > 0x7fffffff ? 0x7fffffff : (int)total;
}

// ---- pure: the watch ----------------------------------------------------------------------------------------------
struct NxFriendWatch {
    int have, n, n_in, n_sent, n_told;
    int64_t pids[NX_FRIENDS_MAX], in[NX_PEOPLE_MAX], sent[NX_PEOPLE_MAX];
    uint8_t states[NX_FRIENDS_MAX];
    struct { int64_t pid; int kind; uint64_t at; } told[TOLD];
};

NxFriendWatch *nx_watch_new(void) { return calloc(1, sizeof(NxFriendWatch)); }
void nx_watch_free(NxFriendWatch *w) { free(w); }

static int in_set(const int64_t *set, int n, int64_t pid) {
    for (int i = 0; i < n; i++)
        if (set[i] == pid) return 1;
    return 0;
}

// 1 when (pid, kind) was told less than five minutes ago; else it is told now.
static int told_lately(NxFriendWatch *w, int64_t pid, int kind, uint64_t now) {
    int oldest = 0;
    for (int i = 0; i < w->n_told; i++) {
        if (w->told[i].pid == pid && w->told[i].kind == kind) {
            if (now >= w->told[i].at && now - w->told[i].at < DEBOUNCE_MS) return 1;
            w->told[i].at = now;
            return 0;
        }
        if (w->told[i].at < w->told[oldest].at) oldest = i;
    }
    int at = w->n_told < TOLD ? w->n_told++ : oldest;
    w->told[at].pid = pid, w->told[at].kind = kind, w->told[at].at = now;
    return 0;
}

int nx_watch_diff(NxFriendWatch *w, const NxFriendList *list, int notify, int64_t self, uint64_t now_ms, NxFriendEvent *out,
                  int cap) {
    NxFriendWatch *was = malloc(sizeof *was);
    if (!was || cap < 1) {
        free(was);
        return 0;
    }
    memcpy(was, w, sizeof *was);
    int online = 0, n = 0;
    w->n = w->n_in = w->n_sent = 0;
    for (int i = 0; i < list->n_friends; i++) {
        if (list->friends[i].pid == self) continue;
        w->pids[w->n] = list->friends[i].pid, w->states[w->n++] = (uint8_t)list->friends[i].state;
        online += list->friends[i].state != NX_STATE_OFFLINE;
    }
    for (int i = 0; i < list->n_incoming; i++)
        if (list->incoming[i].pid != self) w->in[w->n_in++] = list->incoming[i].pid;
    for (int i = 0; i < list->n_sent; i++) w->sent[w->n_sent++] = list->sent[i].pid;
    w->have = 1;
    int presence = notify & (NX_NOTIFY_ONLINE | NX_NOTIFY_PLAYING);
    if (!was->have) {
        // the first list: nobody who was already there is announced by name
        NxFriendEvent e = {.kind = NX_EV_SUMMARY, .online = presence ? online : 0, .requests = notify & NX_NOTIFY_REQUESTS ? w->n_in : 0};
        if (e.online + e.requests > 0) out[n++] = e;
        free(was);
        return n;
    }
    int arrivals = 0;
    for (int i = 0; i < list->n_friends + list->n_incoming && n < cap; i++) {
        int request = i >= list->n_friends;
        const NxPerson *p = request ? &list->incoming[i - list->n_friends] : &list->friends[i];
        if (p->pid == self) continue;
        NxFriendEvent e = {0};
        if (request) {
            if (notify & NX_NOTIFY_REQUESTS && !in_set(was->in, was->n_in, p->pid)) e.kind = NX_EV_REQUEST;
        } else {
            int before = -1;
            for (int k = 0; k < was->n && before < 0; k++)
                if (was->pids[k] == p->pid) before = was->states[k];
            if (before < 0) {
                // new in the list: said only when the player had asked them; how they are now is not news
                if (in_set(was->sent, was->n_sent, p->pid) && notify & NX_NOTIFY_REQUESTS) e.kind = NX_EV_ACCEPTED;
            } else if (p->state == NX_STATE_PLAYING && before != NX_STATE_PLAYING && notify & NX_NOTIFY_PLAYING) e.kind = NX_EV_PLAYING;
            else if (p->state == NX_STATE_ONLINE && before == NX_STATE_OFFLINE && notify & NX_NOTIFY_ONLINE) e.kind = NX_EV_ONLINE;
        }
        if (!e.kind || told_lately(w, p->pid, e.kind, now_ms)) continue;
        snprintf(e.name, sizeof e.name, "%s", p->name);
        if (e.kind == NX_EV_PLAYING) snprintf(e.game, sizeof e.game, "%s", p->game);
        arrivals += e.kind == NX_EV_ONLINE || e.kind == NX_EV_PLAYING;
        int at = n++;   // by name
        for (; at > 0 && strcmp(out[at - 1].name, e.name) > 0; at--) out[at] = out[at - 1];
        out[at] = e;
    }
    if (arrivals > AT_ONCE) {   // the connection was away: one count, not a row of names
        int k = 0;
        for (int i = 0; i < n; i++)
            if (out[i].kind != NX_EV_ONLINE && out[i].kind != NX_EV_PLAYING) out[k++] = out[i];
        n = k;
        if (n < cap) out[n++] = (NxFriendEvent){.kind = NX_EV_SUMMARY, .online = online};
    }
    free(was);
    return n;
}

void nx_event_text(const NxFriendEvent *e, char *title, size_t title_cap, char *text, size_t text_cap) {
    const char *kNetwork = "Nextendo Network", *kAnswer = TR("nx_friends.open_friends_to_answer", "Open Friends to answer.");
    const char *who = e->name[0] ? e->name : TR("nx_friends.a_player", "A player");
    snprintf(text, text_cap, "%s", kNetwork);
    switch (e->kind) {
    case NX_EV_ONLINE: snprintf(title, title_cap, TR("nx_friends.is_online", "%s is online"), who); break;
    case NX_EV_PLAYING:
        if (e->game[0]) snprintf(title, title_cap, TR("nx_friends.is_playing_game", "%s is playing %s"), who, e->game);
        else snprintf(title, title_cap, TR("nx_friends.is_playing", "%s is playing"), who);
        break;
    case NX_EV_REQUEST:
        snprintf(title, title_cap, TR("nx_friends.wants_to_be_your_friend", "%s wants to be your friend"), who);
        snprintf(text, text_cap, "%s", kAnswer);
        break;
    case NX_EV_ACCEPTED: snprintf(title, title_cap, TR("nx_friends.is_your_friend_now", "%s is your friend now"), who); break;
    default:
        if (e->online > 0 && e->requests > 0) {
            snprintf(title, title_cap, TR("nx_friends.friends_online", "Friends online: %d"), e->online);
            snprintf(text, text_cap, TR("nx_friends.friend_requests", "Friend requests: %d"), e->requests);
        } else if (e->requests > 0) {
            snprintf(title, title_cap, TR("nx_friends.friend_requests", "Friend requests: %d"), e->requests);
            snprintf(text, text_cap, "%s", kAnswer);
        } else snprintf(title, title_cap, TR("nx_friends.friends_online", "Friends online: %d"), e->online);
    }
}

// ---- what a page shows, what the player asked for (g_lock) --------------------------------------------------------
typedef struct {
    int kind;   // 1 add, 2 a verb, 3 favourite
    NxVerb verb;
    int64_t pid;
    int on;
    char code[20];
} Action;

static PlatLock g_lock = PLAT_LOCK_INIT;
static NxFriendsView g_view = {.lobby_players = -1};
static NxPerson g_recent[NX_PEOPLE_MAX];   // every player met, as the network lists them
static int g_nrecent, g_failing, g_note_is_poll;
static Action g_actions[ACTIONS];
static int g_nactions, g_open;
static uint64_t g_lobbies_until;

static void changed(void) {   // g_lock held by the caller's edit; told outside it
    online_core_edit(NULL, NULL);
}

uint32_t nx_friends_rev(void) {
    plat_lock_shared(&g_lock);
    uint32_t rev = g_view.rev;
    plat_unlock_shared(&g_lock);
    return rev;
}

void nx_friends_view(NxFriendsView *out) {
    plat_lock_shared(&g_lock);
    *out = g_view;
    plat_unlock_shared(&g_lock);
}

void nx_friends_counts(int *online, int *requests) {
    int n = 0;
    plat_lock_shared(&g_lock);
    for (int i = 0; i < g_view.list.n_friends; i++) n += g_view.list.friends[i].state != NX_STATE_OFFLINE;
    if (requests) *requests = g_view.list.n_incoming;
    plat_unlock_shared(&g_lock);
    if (online) *online = n;
}

int nx_friends_total(void) {
    plat_lock_shared(&g_lock);
    int n = g_view.list.n_friends < NX_FRIENDS_MAX ? g_view.list.n_friends : NX_FRIENDS_MAX;
    plat_unlock_shared(&g_lock);
    return n;
}

int nx_friends_blocked(NxPerson *out, int cap, char *note, size_t note_cap, int *note_error, int *busy) {
    plat_lock_shared(&g_lock);
    int n = g_view.n_blocked < cap ? g_view.n_blocked : cap;
    if (n > 0) memcpy(out, g_view.blocked, (size_t)n * sizeof *out);
    if (note) snprintf(note, note_cap, "%s", g_view.note);
    if (note_error) *note_error = g_view.note_error;
    if (busy) *busy = g_view.busy;
    plat_unlock_shared(&g_lock);
    return n;
}

int64_t nx_friends_pid_of_account(const char *account) {
    int64_t pid = 0;
    if (!account || !account[0]) return 0;
    plat_lock_shared(&g_lock);
    const NxPerson *lists[] = {g_view.list.friends, g_view.list.incoming, g_view.list.sent, g_view.recent};
    const int counts[] = {g_view.list.n_friends, g_view.list.n_incoming, g_view.list.n_sent, g_view.n_recent};
    for (int l = 0; l < 4 && !pid; l++)
        for (int i = 0; i < counts[l] && !pid; i++)
            if (lists[l][i].account[0] && !compare_ci(lists[l][i].account, account)) pid = lists[l][i].pid;
    plat_unlock_shared(&g_lock);
    return pid;
}

int nx_friends_lobby_players(void) {
    plat_lock_shared(&g_lock);
    int n = g_view.lobby_players;
    plat_unlock_shared(&g_lock);
    return n;
}

static void set_note(const char *text, int error, int from_poll) {
    plat_lock(&g_lock);
    snprintf(g_view.note, sizeof g_view.note, "%s", text ? text : "");
    g_view.note_error = error, g_note_is_poll = from_poll, g_view.rev++;
    plat_unlock(&g_lock);
    changed();
}

void nx_friends_open(void) {
    plat_lock(&g_lock);
    g_open = 1;
    // how the last thing the player asked for ended was read on the page that closed (why the list does not come stays)
    if (g_view.note[0] && !g_note_is_poll && !g_view.busy) g_view.note[0] = 0, g_view.note_error = 0, g_view.rev++;
    plat_unlock(&g_lock);
    nextendo_service_wake();
}

void nx_friends_want_lobbies(void) {
    plat_lock(&g_lock);
    g_lobbies_until = plat_ms() + LOBBIES_WANTED_MS;
    plat_unlock(&g_lock);
}

static int enqueue(const Action *a) {
    plat_lock(&g_lock);
    int ok = g_view.on && !g_view.busy && g_nactions < ACTIONS;   // one thing at a time, as the launcher's panel
    if (ok) g_actions[g_nactions++] = *a;
    plat_unlock(&g_lock);
    if (ok) nextendo_service_wake();
    return ok;
}

int nx_friends_add(const char *typed_code) {
    Action a = {.kind = 1};
    NxView account;
    nextendo_view(&account);
    if (!account.mode) return 0;
    if (!nx_friend_code(typed_code, a.code)) {
        set_note(TR("nx_friends.a_friend_code_is_twelve_digits", "A friend code is twelve digits, like SW-1234-5678-9012."), 1, 0);
        return 0;
    }
    if (!compare_ci(a.code, account.friend_code)) {
        set_note(TR("nx_friends.that_is_your_own_friend_code", "That is your own friend code."), 1, 0);
        return 0;
    }
    return enqueue(&a);
}

int nx_friends_act(NxVerb verb, int64_t pid) {
    Action a = {.kind = 2, .verb = verb, .pid = pid};
    return pid > 0 && enqueue(&a);
}

int nx_friends_favorite(int64_t pid, int on) {
    Action a = {.kind = 3, .pid = pid, .on = on != 0};
    return pid > 0 && enqueue(&a);
}

// ---- the game ------------------------------------------------------------------------------------------------------
int nx_local_request(const char *method, const char *path, const char *json, char *buf, size_t cap, const char **body) {
    (void)json;
    if (!cap) return 0;
    buf[0] = 0;
    *body = buf;
    if (!strcmp(method, "GET") && !strcmp(path, "/local/v1/friends")) {
        char account[17];
        int64_t self = nextendo_self(account);
        plat_lock_shared(&g_lock);
        int status = 200;
        // The game reads its friends once per sign-in: while the first list is on its way it is told to ask again,
        // not given an empty list. A list that does not come is an empty one.
        if (!g_view.loaded) {
            status = g_view.on && !g_failing ? 503 : 200;
            snprintf(buf, cap, "%s", status == 503 ? "{\"state\":\"loading\"}" : "{\"friends\":[]}");
        } else if (!nx_friends_game_json(&g_view.list, self, account, buf, cap)) {
            snprintf(buf, cap, "{\"friends\":[]}");
        }
        plat_unlock_shared(&g_lock);
        return status;
    }
    if (!strcmp(method, "GET") && !strcmp(path, "/local/v1/voice")) {   // no relay on this network
        snprintf(buf, cap, "{\"enabled\":false}");
        return 200;
    }
    snprintf(buf, cap, "{}");
    return 404;
}

// ---- the service's thread -----------------------------------------------------------------------------------------
static struct {
    int64_t for_pid;                       // the account the lists are of (0: none)
    NxFriendWatch *watch;
    int failures;
    uint64_t fast_until, wait_until, extras_at, next_poll, polled_at;
    int polled;
    // the presence
    int said, said_status, presence_failures;
    uint64_t presence_next;
    // the lobby count
    int lobby_last, lobby_have, lobby_failures;
    uint64_t lobby_at, lobby_next, lobby_wait_until;
} S;

static int wait_s(NxError e, int retry_s, int failures) {
    int back = nx_backoff_s(failures);
    return e == NXE_LIMITED ? (retry_s > back ? retry_s : back) : e == NXE_SIGNED_OUT || e == NXE_SCOPE ? SIGNED_OUT_WAIT_S : back;
}

// "Players you met": those who can be asked (a friend code), and are not the player, a friend, asked, asking or
// blocked. g_lock held.
static void filter_recent(int64_t self) {
    NxPerson shown[NX_RECENT_SHOWN];
    int n = 0;
    for (int i = 0; i < g_nrecent && n < NX_RECENT_SHOWN; i++) {
        const NxPerson *p = &g_recent[i];
        if (!p->friend_code[0] || p->pid == self || listed(g_view.blocked, g_view.n_blocked, p->pid) ||
            listed(g_view.list.friends, g_view.list.n_friends, p->pid) || listed(g_view.list.incoming, g_view.list.n_incoming, p->pid) ||
            listed(g_view.list.sent, g_view.list.n_sent, p->pid))
            continue;
        shown[n++] = *p;
    }
    if (n != g_view.n_recent || (n && memcmp(shown, g_view.recent, (size_t)n * sizeof shown[0]))) {
        memset(g_view.recent, 0, sizeof g_view.recent);
        if (n) memcpy(g_view.recent, shown, (size_t)n * sizeof shown[0]);
        g_view.n_recent = n;
        g_view.rev++;
    }
}

// Whose pictures the pages show now, the most wanted first: the player, friends, who asked, who was asked, who was
// met. Never a blocked player's.
static void want_avatars(int64_t self) {
    NxAvatarWant *wants = calloc(NX_AVATAR_WANTS, sizeof *wants);
    if (!wants) return;
    int n = 0;
    wants[n].pid = self, wants[n].own = 1, snprintf(wants[n].key, sizeof wants[n].key, "%s", NX_AVATAR_NO_KEY), n++;
    plat_lock_shared(&g_lock);
    const NxPerson *lists[] = {g_view.list.friends, g_view.list.incoming, g_view.list.sent, g_view.recent};
    const int counts[] = {g_view.list.n_friends, g_view.list.n_incoming, g_view.list.n_sent, g_view.n_recent};
    for (int l = 0; l < 4; l++)
        for (int i = 0; i < counts[l] && n < NX_AVATAR_WANTS; i++) {
            wants[n].pid = lists[l][i].pid;
            snprintf(wants[n].key, sizeof wants[n].key, "%s", lists[l][i].look[0] ? lists[l][i].look : NX_AVATAR_NO_KEY);
            n++;
        }
    plat_unlock_shared(&g_lock);
    nx_avatars_want(wants, n);
    free(wants);
}

static int notify_prefs(void) {
    static const char *const kKeys[] = {"notify_online", "notify_playing", "notify_requests"};
    int notify = 0;
    for (int i = 0; i < 3; i++) {
        char v[8] = "";
        online_core_setting_get(kKeys[i], v, sizeof v);
        if (strcmp(v, "0")) notify |= 1 << i;   // on unless turned off
    }
    return notify;
}

// Asks for the list once, shows it, and notifies what is new in it.
static void poll(uint64_t now, int64_t self) {
    if (now < S.wait_until) {   // we were told to wait
        S.next_poll = S.wait_until;
        return;
    }
    char *body = malloc(LIST_BODY);
    NxFriendList *list = calloc(1, sizeof *list);
    int retry = 0;
    NxError e = body && list ? nextendo_call("GET", "/api/friends?images=0", NULL, body, LIST_BODY, NULL, &retry) : NXE_UNREACHABLE;
    if (e == NXE_OK && !nx_friends_parse(body, list)) e = NXE_BAD;
    free(body);
    now = plat_ms();
    S.polled = 1, S.polled_at = now;
    if (e != NXE_OK) {
        int wait = wait_s(e, retry, ++S.failures);
        if (e == NXE_LIMITED) S.wait_until = now + (uint64_t)wait * 1000u;
        S.next_poll = now + (uint64_t)wait * 1000u;
        char buf[200];
        const char *text = nextendo_error_text(e, wait, buf, sizeof buf);
        plat_lock(&g_lock);
        int first = !g_failing;
        g_failing = 1;
        if (!g_view.busy && (!g_view.note[0] || g_note_is_poll)) {
            snprintf(g_view.note, sizeof g_view.note, "%s", text);
            g_view.note_error = 1, g_note_is_poll = 1, g_view.rev++;
        }
        plat_unlock(&g_lock);
        changed();
        if (first && (e == NXE_UNREACHABLE || e == NXE_BAD))
            online_core_log("nextendo: the friends list does not come; trying again later");   // never who is in it
        free(list);
        return;
    }
    S.failures = 0;
    S.next_poll = now + (now < S.fast_until ? FAST_MS : EVERY_MS);
    NxFriendEvent events[EVENTS];
    int n_events = S.watch ? nx_watch_diff(S.watch, list, notify_prefs(), self, now, events, EVENTS) : 0;
    plat_lock(&g_lock);
    g_failing = 0;
    if (!g_view.loaded || memcmp(&g_view.list, list, sizeof *list)) {
        g_view.list = *list;
        g_view.loaded = 1, g_view.rev++;
    }
    filter_recent(self);
    if (g_note_is_poll && !g_view.busy) g_view.note[0] = 0, g_view.note_error = 0, g_note_is_poll = 0, g_view.rev++;   // a problem that went away
    plat_unlock(&g_lock);
    free(list);
    changed();
    for (int i = 0; i < n_events; i++) {
        char title[200], text[120];
        nx_event_text(&events[i], title, sizeof title, text, sizeof text);
        nextendo_notice(0, NULL, title, text);
    }
    want_avatars(self);
}

// The players met lately and the blocked ones: asked when a page opens (at most once a minute), and after a block or
// an unblock.
static void extras(uint64_t now, int force, int64_t self) {
    if (now < S.wait_until || (!force && now < S.extras_at)) return;
    S.extras_at = now + EXTRAS_EVERY_MS;
    char *body = malloc(SMALL_BODY);
    NxPerson *people = calloc(NX_PEOPLE_MAX, sizeof *people);
    if (!body || !people) {
        free(body), free(people);
        return;
    }
    static const struct { const char *path, *key; } kAsk[2] = {{"/api/recent-players", "players"}, {"/api/friends/blocked", "blocked"}};
    for (int i = 0; i < 2; i++) {
        int retry = 0;
        NxError e = nextendo_call("GET", kAsk[i].path, NULL, body, SMALL_BODY, NULL, &retry);
        if (e == NXE_LIMITED) S.wait_until = plat_ms() + (uint64_t)retry * 1000u;
        memset(people, 0, NX_PEOPLE_MAX * sizeof *people);
        int n = e == NXE_OK ? nx_people_parse(body, kAsk[i].key, people, NX_PEOPLE_MAX) : -1;
        if (n < 0) continue;   // it did not come: what was known stays
        plat_lock(&g_lock);
        if (i == 0) {
            memcpy(g_recent, people, sizeof g_recent);
            g_nrecent = n;
        } else if (n != g_view.n_blocked || memcmp(people, g_view.blocked, sizeof g_view.blocked)) {
            memcpy(g_view.blocked, people, sizeof g_view.blocked);
            g_view.n_blocked = n, g_view.rev++;
        }
        filter_recent(self);
        plat_unlock(&g_lock);
    }
    free(body), free(people);
    changed();
    want_avatars(self);
}

// What the network calls someone of the lists in hand; "A player" when it gave no name.
static void name_of(int64_t pid, char *out, size_t cap) {
    snprintf(out, cap, "%s", TR("nx_friends.a_player", "A player"));
    plat_lock_shared(&g_lock);
    const NxPerson *lists[] = {g_view.list.friends, g_view.list.incoming, g_view.list.sent, g_recent, g_view.blocked};
    const int counts[] = {g_view.list.n_friends, g_view.list.n_incoming, g_view.list.n_sent, g_nrecent, g_view.n_blocked};
    for (int l = 0; l < 5; l++)
        for (int i = 0; i < counts[l]; i++)
            if (lists[l][i].pid == pid && lists[l][i].name[0]) {
                snprintf(out, cap, "%s", lists[l][i].name);
                l = 5;
                break;
            }
    plat_unlock_shared(&g_lock);
}

// One action on the friends list, its outcome as the note.
static void run(const Action *a) {
    static const char *const kVerbs[] = {"accept", "decline", "remove", "block", "unblock"};
    const char *const kDone[] = {TR("nx_friends.you_and_are_friends_now", "You and %s are friends now."), TR("nx_friends.the_request_of_was_declined", "The request of %s was declined."), TR("nx_friends.is_no_longer_your_friend", "%s is no longer your friend."),
                                        TR("nx_friends.is_blocked", "%s is blocked."), TR("nx_friends.is_no_longer_blocked", "%s is no longer blocked.")};
    char path[64], json[96], name[100], text[240] = "", *body = malloc(SMALL_BODY);
    int status = 0, retry = 0, error = 0;
    if (!body) return;
    plat_lock(&g_lock);
    g_view.busy = 1, g_view.rev++;
    plat_unlock(&g_lock);
    changed();
    const char *refused = NULL;
    NxError e;
    if (a->kind == 1) {
        snprintf(json, sizeof json, "{\"friend_code\":\"%s\"}", a->code);
        e = nextendo_call("POST", "/api/friends", json, body, SMALL_BODY, &status, &retry);
        refused = status == 404 ? TR("nx_friends.no_player_has_this_friend_code", "No player has this friend code.") : status == 400 ? TR("nx_friends.that_is_your_own_friend_code", "That is your own friend code.")
                : status == 409 ? TR("nx_friends.your_friends_list_is_full", "Your friends list is full.") : status == 500 ? TR("nx_friends.the_request_could_not_be_sent", "The request could not be sent.") : NULL;
        if (e == NXE_OK) {
            NxPerson friend;
            int already = 0;
            const char *v = nxj_value(body);
            nxj_bool(nxj_get(v, "already"), &already);
            snprintf(name, sizeof name, "%s", person(nxj_get(v, "friend"), &friend) && friend.name[0] ? friend.name : a->code);
            snprintf(text, sizeof text, already ? TR("nx_friends.you_and_are_friends_now", "You and %s are friends now.") : TR("nx_friends.friend_request_sent_to", "Friend request sent to %s."), name);
        }
    } else if (a->kind == 2) {
        name_of(a->pid, name, sizeof name);
        snprintf(path, sizeof path, "/api/friends/%s", kVerbs[a->verb]);
        snprintf(json, sizeof json, "{\"pid\":%lld}", (long long)a->pid);
        e = nextendo_call("POST", path, json, body, SMALL_BODY, &status, &retry);
        refused = status == 400 ? TR("nx_friends.that_request_is_no_longer_there", "That request is no longer there.") : NULL;
        if (e == NXE_OK) snprintf(text, sizeof text, kDone[a->verb], name);
    } else {
        snprintf(json, sizeof json, "{\"pid\":%lld,\"favorite\":%s}", (long long)a->pid, a->on ? "true" : "false");
        e = nextendo_call("POST", "/api/friends/favorite", json, body, SMALL_BODY, &status, &retry);
        refused = status == 400 ? TR("nx_friends.that_request_is_no_longer_there", "That request is no longer there.") : NULL;
    }
    free(body);
    if (e != NXE_OK) {
        char buf[200];
        snprintf(text, sizeof text, "%s", refused ? refused : nextendo_error_text(e, retry, buf, sizeof buf));
        error = 1;
    }
    plat_lock(&g_lock);
    g_view.busy = 0, g_view.rev++;
    snprintf(g_view.note, sizeof g_view.note, "%s", text);
    g_view.note_error = error, g_note_is_poll = 0;
    plat_unlock(&g_lock);
    changed();
}

static NxError say(int status, const char *app, const char *detail, int timeout_ms, int *retry) {
    char json[160], out[512];
    snprintf(json, sizeof json, "{\"status\":%d,\"app_id\":\"%s\",\"app_detail\":\"%s\",\"platform\":\"app\"}", status, app, detail);
    return nextendo_call_in(timeout_ms, "POST", "/api/presence", json, out, sizeof out, NULL, retry);
}

// Says what must be said when it is new or due again. want: 0 nothing (offline once when something else was said
// before), 1 online, 2 playing the game. Cheap to call often: most calls ask nothing.
static void presence_step(uint64_t now, int want) {
    if (!want) {
        if (!S.said) return;
        S.said = 0, S.presence_failures = 0, S.presence_next = 0;
        say(0, "", "", GOODBYE_MS, NULL);   // 90 s without a word says the same
        return;
    }
    if (now < S.presence_next && ((S.said && S.said_status == want) || S.presence_failures > 0)) return;   // said and not due yet, or waiting after a failure
    int retry = 0;
    // The line is English and plain: it is shown to other people, in their language's app.
    NxError e = say(want, want == 2 ? NX_TITLE_ID : "", want == 2 ? "Online" : "", 8000, &retry);
    now = plat_ms();
    if (e == NXE_OK) S.said = 1, S.said_status = want, S.presence_failures = 0, S.presence_next = now + PRESENCE_EVERY_MS;
    else S.presence_next = now + (uint64_t)wait_s(e, retry, ++S.presence_failures) * 1000u;
}

static void lobbies_step(uint64_t now) {
    plat_lock_shared(&g_lock);
    int wanted = now < g_lobbies_until;
    plat_unlock_shared(&g_lock);
    int shown = -1;
    if (wanted && now >= S.lobby_next && now >= S.lobby_wait_until) {
        char *body = malloc(SMALL_BODY);
        int retry = 0, players = -1;
        NxError e = body ? nextendo_call("GET", "/api/status/live", NULL, body, SMALL_BODY, NULL, &retry) : NXE_UNREACHABLE;
        if (e == NXE_OK && !nxj_is_array(nxj_get(nxj_value(body), "games"))) e = NXE_BAD;
        if (e == NXE_OK) players = nx_lobby_players(body, NX_TITLE_ID);
        free(body);
        now = plat_ms();
        if (e == NXE_OK) {
            S.lobby_last = players, S.lobby_have = 1, S.lobby_at = now, S.lobby_failures = 0;
            S.lobby_next = now + LOBBIES_EVERY_MS;
        } else {
            int wait = wait_s(e, retry, ++S.lobby_failures);
            if (e == NXE_LIMITED) S.lobby_wait_until = now + (uint64_t)wait * 1000u;
            if (e == NXE_SIGNED_OUT || e == NXE_SCOPE) S.lobby_have = 0;   // no permission: the old number is nobody's
            S.lobby_next = now + (uint64_t)wait * 1000u;
        }
    }
    // a number that cannot be renewed stays for five minutes, then it is not known any more
    if (S.lobby_have && now - S.lobby_at <= LOBBIES_STALE_MS) shown = S.lobby_last;
    plat_lock(&g_lock);
    int moved = g_view.lobby_players != shown;
    if (moved) g_view.lobby_players = shown, g_view.rev++;
    plat_unlock(&g_lock);
    if (moved) changed();
}

void nx_friends_reset(void) {
    nx_watch_free(S.watch);
    memset(&S, 0, sizeof S);
    plat_lock(&g_lock);
    uint32_t rev = g_view.rev;
    memset(&g_view, 0, sizeof g_view);
    g_view.rev = rev + 1, g_view.lobby_players = -1;
    memset(g_recent, 0, sizeof g_recent);
    g_nrecent = g_failing = g_note_is_poll = g_nactions = g_open = 0;
    g_lobbies_until = 0;
    plat_unlock(&g_lock);
}

void nx_friends_goodbye(void) { presence_step(plat_ms(), 0); }

uint32_t nx_friends_service(uint64_t now, const NxView *account, int served) {
    if (!account->mode) {
        // Not on this network any more (signed out, MKWMP servers chosen): nothing of the account's friends stays.
        if (S.for_pid || S.said) {
            if (account->linked) presence_step(now, 0);
            nx_friends_reset();
            changed();
        }
        return 1000;
    }
    if (S.for_pid != account->pid) {   // another account signed in
        nx_friends_reset();
        S.for_pid = account->pid;
        plat_lock(&g_lock);
        g_view.on = 1, g_view.rev++;
        plat_unlock(&g_lock);
        changed();
    }
    if (!S.watch) S.watch = nx_watch_new();
    int64_t self = account->pid;
    Action action = {0};
    plat_lock(&g_lock);
    int open = g_open;
    g_open = 0;
    if (g_nactions) {
        action = g_actions[0];
        memmove(g_actions, g_actions + 1, (size_t)(--g_nactions) * sizeof action);
    }
    plat_unlock(&g_lock);
    if (action.kind) {
        run(&action);
        now = plat_ms();
        S.fast_until = now + FAST_FOR_MS;   // the other side's answer shows soon
        poll(now, self);
        if (action.kind == 2 && (action.verb == NX_VERB_BLOCK || action.verb == NX_VERB_UNBLOCK)) extras(plat_ms(), 1, self);
    } else if (open) {
        S.fast_until = now + FAST_FOR_MS;
        // a page opened and closed in a hurry does not ask each time (the list is kept current anyway)
        if (!S.polled || now - S.polled_at > 3000) poll(now, self);
        extras(plat_ms(), 0, self);
    } else if (now >= S.next_poll) {
        poll(now, self);
    }
    now = plat_ms();
    presence_step(now, !account->show_online ? 0 : served ? 2 : 1);
    lobbies_step(plat_ms());
    now = plat_ms();
    uint64_t next = S.next_poll > now ? S.next_poll - now : 0;
    return next > PRESENCE_TICK_MS ? PRESENCE_TICK_MS : (uint32_t)next;
}
