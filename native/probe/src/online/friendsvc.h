// Friends on an MKWMP server without a launcher (docs/native-ui/PHASE3-MOD-ONLINE.md, section 4.6, work package M4):
// the presence ("online" for friends), the friends list kept current by the server's long poll, and the actions on it
// (ask, accept, decline, cancel, remove). A port of the launcher's FriendsLoopAsync and FriendActionAsync
// (Launcher.Profile.cs), in both hosts: the start screen holds a presence while it is open and ends it when it closes,
// the game's process signs in again.
//
// Who: the account in the mod's settings (server, pin_name, pin, consent18), read by the service's own thread. Nothing
// is asked of any server while there is no account, no consent, or PLAY goes to the other network (play_on).
//
// Threads: one thread of its own beside the online core's worker, because it waits on the server for up to 25 s at a
// time; an action runs on the core's worker, one at a time. Stopped and joined by the core's stop
// (online_core_on_stop), which ends the presence first: the server then answers the held poll at once. A page's build
// only copies friendsvc_view and queues what the player asked for.
//
// Limits honoured (SEAT_API.md 2a): one sign-in per start and after a 401; a 429's Retry-After (up to 900 s); 60 s
// after a refusal; 5 s doubling to 120 s while the server does not answer; never more than one poll a second.
#ifndef MKWMP_ONLINE_FRIENDSVC_H
#define MKWMP_ONLINE_FRIENDSVC_H

#include "../seatapi.h"
#include "friendwatch.h"

#include <stddef.h>
#include <stdint.h>

enum {
    FRIENDSVC_OFF = 0,          // the service does not run
    FRIENDSVC_NO_ACCOUNT,       // no server, name or PIN in the settings
    FRIENDSVC_NO_CONSENT,       // an account, but the privacy policy is not accepted (consent18)
    FRIENDSVC_OTHER_NETWORK,    // PLAY goes to Nextendo Network: no MKWMP server is contacted
    FRIENDSVC_SIGNING_IN,
    FRIENDSVC_ON,               // signed in: the list is asked for (loaded says whether one came)
    FRIENDSVC_WAITING,          // something failed: tried again later (note says what)
};

// What the page says in its one message line: how the last action ended, or why the list does not come.
typedef enum FriendsNote {
    FRIENDS_NOTE_NONE,
    FRIENDS_NOW,                // "You and {name} are friends now."
    FRIENDS_REQUEST_SENT,
    FRIENDS_REQUEST_DECLINED,
    FRIENDS_REQUEST_CANCELLED,
    FRIENDS_REMOVED,

    FRIENDS_E_FIRST = 32,
    FRIENDS_E_UNREACHABLE = FRIENDS_E_FIRST,   // no answer, a server in trouble, or no sign-in yet
    FRIENDS_E_NAME_INVALID,     // not 3-16 of [A-Za-z0-9_-]
    FRIENDS_E_UNKNOWN,          // FRIEND_UNKNOWN: nobody has that name on this server
    FRIENDS_E_SELF,             // FRIEND_SELF
    FRIENDS_E_EXISTS,           // FRIEND_EXISTS: friends already
    FRIENDS_E_PENDING,          // FRIEND_PENDING: asked already
    FRIENDS_E_LIMIT,            // FRIEND_LIMIT: 100 friends, 50 requests waiting
    FRIENDS_E_REQUEST_GONE,     // REQUEST_NOT_FOUND
    FRIENDS_E_RATE_LIMITED,     // 429: note_seconds
    FRIENDS_E_PRIVACY,          // PRIVACY_REQUIRED: the server wants the consent to its policy
    FRIENDS_E_PIN_WRONG,        // the saved PIN is not the name's (sign-in)
    FRIENDS_E_NOT_REGISTERED,   // the name is not on this server (sign-in; a purged profile could not be restored)
    FRIENDS_E_BANNED,
    FRIENDS_E_REFUSED,          // another refusal: note_detail has the server's own words
} FriendsNote;
static inline int friends_note_failed(int note) { return note >= FRIENDS_E_FIRST; }

enum { FRIENDS_ADD = 1, FRIENDS_ACCEPT, FRIENDS_DECLINE, FRIENDS_CANCEL, FRIENDS_REMOVE };

// The note an answer means. action: FRIENDS_* (0: the sign-in or the list). accepted: FRIENDS_ADD's answer said the
// other one had asked first, so the two are friends now. Pure.
FriendsNote friendsvc_note_of(int action, const SeatApiResult *r, int accepted);

typedef struct FriendsvcView {
    uint32_t rev;           // counts the changes
    int state;              // FRIENDSVC_*
    int loaded;             // the first list of this account came
    int busy;               // an action is queued or runs
    int note;               // FriendsNote
    int note_seconds;       // FRIENDS_E_RATE_LIMITED
    char note_name[SEATAPI_NAME_MAX + 1];   // who an action's note is about
    char note_detail[200];  // FRIENDS_E_REFUSED
    int online;             // friends online or playing
    char name[SEATAPI_NAME_MAX + 1];        // the account the list is of ("" when none)
    SeatApiFriends list;    // as the server orders it: playing, online, offline, by name in each
} FriendsvcView;

void friendsvc_view(FriendsvcView *out);                // any thread; waits for nothing but a copy (some 21 KB: keep it off small stacks)
uint32_t friendsvc_rev(void);
void friendsvc_counts(int *online, int *requests);      // for a badge
int friendsvc_total(void);                               // the friends in the list (0 before it is loaded)
// What the player asks for: 1 queued on the core's worker; 0 when another action runs or the core does not. How it
// ended is the view's note.
int friendsvc_act(int action, const char *name);
// The page says something of its own in the message line's place, or the player moved on: the note goes.
void friendsvc_note_clear(void);
// The account in the settings may have changed (a page opened, the player signed in or out): looked at now, and a
// presence of an account that is no longer the one in use is ended. Returns at once.
void friendsvc_wake(void);
// The player has a seat on the server in use (1) or not any more (0): an Identity Provider is told what is played and
// where, which is how friends see "playing" (a server with its own accounts knows by itself). Returns at once.
void friendsvc_playing(int on);
// The sign-in in use, for another caller of the same account's routes (online/report.c: one presence, not two): the
// accounts address (seatapi.h: the server's, or its Identity Provider's, tagged) and the presence token. 1 with both filled; 0 while there is no sign-in.
int friendsvc_presence(char *base, size_t base_cap, char *token, size_t token_cap);
// The server answered 401 to that token: forgotten when it is still the one in use, and the service signs in again.
void friendsvc_presence_lapsed(const char *token);

// ---- seams (set once, before friendsvc_start; called on the service's thread, no lock held)
typedef void (*FriendsvcEvents)(const FriendEvent *events, int n);
void friendsvc_on_events(FriendsvcEvents fn);           // the notifications of a new list (ui/page_friends.c: toasts)
// After every change of the view, and every 2 s or so while the service has nothing to wait for on a server.
void friendsvc_on_changed(void (*fn)(void));

// ---- the game's own friend list (friends.c in native mode, instead of GET /local/v1/friends): 200 with
// {"friends":[{"name":"Ana","online":true},...]} of the last list, 503 {"state":"loading"} before the first one.
// The same contract as launcher_request's answers (the status; the body in buf).
int friendsvc_local_request(char *buf, size_t cap, const char **body);

// ---- the service
int friendsvc_start(void);      // on a running online core; 1 when it runs
void friendsvc_stop(void);      // the presence ended (1.5 s at most to say so), the thread joined
int friendsvc_threads(void);    // 0 after the stop
// For tests: the least time between two polls (default 1000 ms), and the waits after a failure in milliseconds per
// second (default 1000).
void friendsvc_set_pace(int min_gap_ms, int ms_per_second);

#endif
