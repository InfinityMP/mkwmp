// Friend notifications: see friendwatch.h.
#include "friendwatch.h"

#include <stdio.h>
#include <string.h>

enum { OFFLINE, ONLINE, PLAYING };

static int state_of(const char *state) {
    return !strcmp(state, "playing") ? PLAYING : !strcmp(state, "online") ? ONLINE : OFFLINE;
}

void friendwatch_reset(FriendWatch *w) { memset(w, 0, sizeof *w); }

static void lower(const char *name, char out[SEATAPI_NAME_MAX + 1]) {
    size_t i = 0;
    for (; name[i] && i < SEATAPI_NAME_MAX; i++) out[i] = name[i] >= 'A' && name[i] <= 'Z' ? (char)(name[i] + 32) : name[i];
    out[i] = 0;
}

// A server that does not say the game ("") tells no game from another.
static int same_game(const char *a, const char *b) { return !*a || !*b || !strcmp(a, b); }

// 1 when (name, kind, game) notified less than the debounce ago; else it is noted as notifying now.
static int debounced(FriendWatch *w, const char *name, int kind, const char *game, uint64_t now) {
    char key[SEATAPI_NAME_MAX + 1];
    lower(name, key);
    int oldest = 0;
    for (int i = 0; i < w->nsent; i++) {
        if (w->sent[i].kind == kind && !strcmp(w->sent[i].name, key) && same_game(w->sent[i].game, game)) {
            if (now - w->sent[i].at < FRIENDWATCH_DEBOUNCE_MS) return 1;
            w->sent[i].at = now;
            snprintf(w->sent[i].game, sizeof w->sent[i].game, "%s", game);
            return 0;
        }
        if (w->sent[i].at < w->sent[oldest].at) oldest = i;
    }
    int at = w->nsent < FRIENDWATCH_SENT_MAX ? w->nsent++ : oldest;   // full: the one longest ago goes
    memcpy(w->sent[at].name, key, sizeof key);
    snprintf(w->sent[at].game, sizeof w->sent[at].game, "%s", game);
    w->sent[at].kind = kind, w->sent[at].at = now;
    return 0;
}

int friendwatch_diff(FriendWatch *w, const SeatApiFriends *list, int notify, uint64_t now_ms, FriendEvent *out, int cap) {
    static _Thread_local FriendEvent events[FRIENDWATCH_EVENTS_MAX];
    static _Thread_local SeatApiFriend states[SEATAPI_FRIENDS_MAX];
    int n = 0, nstates = 0;
    int nfriends = list->nfriends < SEATAPI_FRIENDS_MAX ? list->nfriends : SEATAPI_FRIENDS_MAX;
    int nincoming = list->nincoming < SEATAPI_REQUESTS_MAX ? list->nincoming : SEATAPI_REQUESTS_MAX;
    for (int i = 0; i < nfriends; i++) {   // each name once: the first entry counts
        int seen = 0;
        for (int k = 0; k < nstates && !seen; k++) seen = !strcmp(states[k].name, list->friends[i].name);
        if (!seen) states[nstates++] = list->friends[i];
    }
    if (w->have) {
        for (int i = 0; i < nstates; i++) {
            int before = OFFLINE, now = state_of(states[i].state), moved = 0;
            for (int k = 0; k < w->nstates; k++)
                if (!strcmp(w->states[k].name, states[i].name)) {
                    before = state_of(w->states[k].state);
                    moved = !same_game(w->states[k].game, states[i].game);
                    break;
                }
            int kind = now == PLAYING && (before != PLAYING || moved) ? FRIEND_EV_PLAYING
                     : now == ONLINE && before == OFFLINE ? FRIEND_EV_ONLINE : 0;
            if (!kind) continue;
            memset(&events[n], 0, sizeof events[n]);
            events[n].kind = kind;
            memcpy(events[n].name, states[i].name, sizeof events[n].name);
            if (kind == FRIEND_EV_PLAYING) {
                memcpy(events[n].game, states[i].game, sizeof events[n].game);
                memcpy(events[n].game_name, states[i].game_name, sizeof events[n].game_name);
            }
            n++;
        }
        for (int i = 0; i < nincoming; i++) {
            int was = 0;
            for (int k = 0; k < w->nincoming && !was; k++) was = !strcmp(w->incoming[k], list->incoming[i].name);
            for (int k = 0; k < i && !was; k++) was = !strcmp(list->incoming[k].name, list->incoming[i].name);
            if (was) continue;
            memset(&events[n], 0, sizeof events[n]);
            events[n].kind = FRIEND_EV_REQUEST;
            memcpy(events[n++].name, list->incoming[i].name, sizeof events[0].name);
        }
    }
    // this list is the one the next is compared with
    w->have = 1;
    memcpy(w->states, states, (size_t)nstates * sizeof states[0]);
    w->nstates = nstates;
    for (int i = 0; i < nincoming; i++) memcpy(w->incoming[i], list->incoming[i].name, sizeof w->incoming[0]);
    w->nincoming = nincoming;

    // the player's switches, then the debounce (a kind that is switched off never starts its five minutes)
    int kept = 0;
    for (int i = 0; i < n; i++) {
        int bit = events[i].kind == FRIEND_EV_ONLINE ? FRIEND_NOTIFY_ONLINE
                : events[i].kind == FRIEND_EV_PLAYING ? FRIEND_NOTIFY_PLAYING : FRIEND_NOTIFY_REQUESTS;
        if (!(notify & bit) || debounced(w, events[i].name, events[i].kind, events[i].game, now_ms)) continue;
        events[kept++] = events[i];
    }
    for (int i = 1; i < kept; i++) {   // by name, bytewise; equal names keep their order
        FriendEvent e = events[i];
        int k = i;
        for (; k > 0 && strcmp(events[k - 1].name, e.name) > 0; k--) events[k] = events[k - 1];
        events[k] = e;
    }
    if (kept > cap) kept = cap < 0 ? 0 : cap;
    if (kept) memcpy(out, events, (size_t)kept * sizeof events[0]);
    return kept;
}
