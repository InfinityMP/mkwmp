// Notifications for friends on an MKWMP server: "Ana is online", "Ana is playing", "Bia wants to be your friend"
// (docs/native-ui/PHASE3-MOD-ONLINE.md, work package M4). A port of the launcher's FriendWatch.cs, pure: successive
// friends lists are compared; the first list after a start is only remembered (friends already online then do not
// notify), each kind has its switch, and each (friend, kind) notifies at most once per FRIENDWATCH_DEBOUNCE_MS: a
// friend with a flaky connection would otherwise toast all evening.
#ifndef MKWMP_ONLINE_FRIENDWATCH_H
#define MKWMP_ONLINE_FRIENDWATCH_H

#include "../seatapi.h"

#include <stdint.h>

enum { FRIENDWATCH_DEBOUNCE_MS = 5 * 60 * 1000 };
enum { FRIEND_EV_ONLINE = 1, FRIEND_EV_PLAYING, FRIEND_EV_REQUEST };
// The player's switches (the mod's settings notify_online, notify_playing, notify_requests: on unless "0").
enum { FRIEND_NOTIFY_ONLINE = 1, FRIEND_NOTIFY_PLAYING = 2, FRIEND_NOTIFY_REQUESTS = 4, FRIEND_NOTIFY_ALL = 7 };

typedef struct FriendEvent {
    int kind;                          // FRIEND_EV_*
    char name[SEATAPI_NAME_MAX + 1];
    char game[SEATAPI_GAME_MAX + 1], game_name[SEATAPI_GAME_NAME_MAX + 1];   // FRIEND_EV_PLAYING: as SeatApiFriend's
} FriendEvent;

enum { FRIENDWATCH_SENT_MAX = 256, FRIENDWATCH_EVENTS_MAX = SEATAPI_FRIENDS_MAX + SEATAPI_REQUESTS_MAX };

// Zero is a watch that has seen no list.
typedef struct FriendWatch {
    int have;                                             // a list was seen: the next one is compared with it
    int nstates, nincoming, nsent;
    SeatApiFriend states[SEATAPI_FRIENDS_MAX];            // each name once, as the last list had it
    char incoming[SEATAPI_REQUESTS_MAX][SEATAPI_NAME_MAX + 1];
    struct {
        char name[SEATAPI_NAME_MAX + 1];                  // lower case
        int kind;
        char game[SEATAPI_GAME_MAX + 1];              // FRIEND_EV_PLAYING: which one
        uint64_t at;
    } sent[FRIENDWATCH_SENT_MAX];                         // when each (friend, kind, game) last notified
} FriendWatch;

void friendwatch_reset(FriendWatch *w);   // another account or server: nothing was seen
// The events between the list before and this one, filtered by notify (FRIEND_NOTIFY_* bits) and the debounce,
// ordered by name. now_ms: any clock that only goes forward. Returns how many were written to out (at most cap).
int friendwatch_diff(FriendWatch *w, const SeatApiFriends *list, int notify, uint64_t now_ms, FriendEvent *out, int cap);

#endif
