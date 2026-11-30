// Friends on Nextendo Network (docs/contracts/NEXTENDO_API.md, sections 4 and 6): while PLAY goes there with a linked
// account, the mod keeps that account's friends list current, tells the player what is new in it, manages it (add by
// friend code, accept, decline, remove, block, unblock, favourite), says on the network that the player is online or
// playing, and knows how many players are in the game's lobbies. A port of the MKWMP launcher's NextendoFriends,
// NextendoRoster, NextendoPresence, NextendoFriendWatch and NextendoLobbies.
//
// The network has no push channel: the list is asked for every 30 s (every 10 s for a minute after the player did
// something or opened a page that shows it), slower and slower while it fails (30 s to 5 min), and a 429's Retry-After
// is obeyed: nothing is asked before it is over. The presence is said every 60 s (it is forgotten there after 90 s).
// Nothing of this reaches an MKWMP server or a log: no friend's name, pid, friend code or id is ever written to one.
//
// This is the data and its actions: the Friends page (work package M4) draws NxFriendsView in its Nextendo variant
// and calls the actions; ui/page_nextendo.c draws the blocked players. Everything a page calls returns at once.
#ifndef MKWMP_NX_FRIENDS_H
#define MKWMP_NX_FRIENDS_H

#include "nextendo_auth.h"

#include <stddef.h>
#include <stdint.h>

enum { NX_STATE_OFFLINE = 0, NX_STATE_ONLINE = 1, NX_STATE_PLAYING = 2 };
enum { NX_FRIENDS_MAX = 300, NX_PEOPLE_MAX = 100, NX_RECENT_SHOWN = 8, NX_GAME_FRIENDS = 100, NX_GAME_NAME = 20 };

typedef struct NxPerson {
    int64_t pid;
    char name[100];         // one line, at most 64 characters; "" when the network gave none
    char friend_code[36];
    char account[17];       // the id on the game's servers (16 lowercase hex digits); "" while it is not told
    char color[8];          // "#rrggbb" behind their picture; "" when none
    char look[17];          // changes when their picture does (nx_avatars.h)
    // a friend only:
    int state;              // NX_STATE_*; a closed account is offline
    char game[76];          // playing: "MKW" for the game, another game's title, or ""
    char detail[100];       // playing: the game's own line ("Online")
    int favorite, banned;
} NxPerson;

// What GET /api/friends answers.
typedef struct NxFriendList {
    int n_friends, n_incoming, n_sent;
    NxPerson friends[NX_FRIENDS_MAX], incoming[NX_PEOPLE_MAX], sent[NX_PEOPLE_MAX];
} NxFriendList;

// ---- pure ---------------------------------------------------------------------------------------------------------
// {friends:[...], requests:[...], sent:[...]}; 0 when it is not that. "sent" may be missing: none then. Entries
// without a usable pid are skipped, and nobody is listed twice in a list.
int nx_friends_parse(const char *body, NxFriendList *out);
// The array under key as people (an entry may be an object, or a bare pid). The count, -1 when there is no such array.
int nx_people_parse(const char *body, const char *key, NxPerson *out, int cap);
// The friends the game can know, for GET /local/v1/friends: those whose id on the game's servers was told, never the
// player, nobody twice; who plays, who is online, then who is offline, by name in each. The count written to order
// (indices into list->friends).
int nx_friends_for_game(const NxFriendList *list, int64_t self, const char *self_account, int *order, int cap);
// {"friends":[{"name":..,"online":..,"account":..},...]} of that. The length, 0 when it does not fit.
size_t nx_friends_game_json(const NxFriendList *list, int64_t self, const char *self_account, char *out, size_t cap);
// The code as the network writes it ("SW-1234-5678-9012"), from what was typed or pasted ("sw 1234 5678 9012",
// "123456789012"); 0 when that is not a friend code.
int nx_friend_code(const char *typed, char out[20]);
// The wait after the n-th failure in a row, in seconds: 30, 60, 120, 240, then 300.
int nx_backoff_s(int failures);
// The players in the lobbies of the title in a live status ({games:[{titles,lobbies:[{count}],roomsAvailable}]}):
// 0 when it lists no game of that id, -1 when it is no live status or the rooms of that game are not known now.
int nx_lobby_players(const char *body, const char *title_id);

// Notifications from successive lists. The first list says one thing at most (counts); after it a friend who comes
// online, who starts playing, a new request, someone who accepted the player's own: each (person, kind) at most once
// per 5 minutes, and more than 3 arrivals in one list become one count. Never anything about the player themself.
enum { NX_EV_ONLINE = 1, NX_EV_PLAYING, NX_EV_REQUEST, NX_EV_ACCEPTED, NX_EV_SUMMARY };
typedef struct {
    int kind;
    char name[100], game[76];
    int online, requests;   // NX_EV_SUMMARY
} NxFriendEvent;
typedef struct NxFriendWatch NxFriendWatch;
NxFriendWatch *nx_watch_new(void);
void nx_watch_free(NxFriendWatch *w);
enum { NX_NOTIFY_ONLINE = 1, NX_NOTIFY_PLAYING = 2, NX_NOTIFY_REQUESTS = 4 };
// now_ms: any clock that only goes forward. The count written to out (at most cap).
int nx_watch_diff(NxFriendWatch *w, const NxFriendList *list, int notify, int64_t self, uint64_t now_ms, NxFriendEvent *out,
                  int cap);
// The notification's two lines for an event.
void nx_event_text(const NxFriendEvent *e, char *title, size_t title_cap, char *text, size_t text_cap);

// ---- what a page shows --------------------------------------------------------------------------------------------
typedef struct NxFriendsView {
    uint32_t rev;         // counts the changes: a page copies again only when it moved
    int on;               // PLAY goes to Nextendo Network with a linked account
    int loaded;           // the first list came
    int busy;             // something the player asked for is under way
    char note[200];       // how it ended, or why the list does not come; "" for nothing
    int note_error;
    int lobby_players;    // in the game's lobbies now; -1: not known
    int n_recent, n_blocked;
    NxFriendList list;
    NxPerson recent[NX_RECENT_SHOWN];    // players met who can be asked: not the player, a friend, asked, asking or blocked
    NxPerson blocked[NX_PEOPLE_MAX];
} NxFriendsView;
uint32_t nx_friends_rev(void);
void nx_friends_view(NxFriendsView *out);                    // a copy (some 200 KB: not onto a small stack)
void nx_friends_counts(int *online, int *requests);          // for a badge: friends online or playing, requests waiting
int nx_friends_total(void);                                  // the friends in the list
int nx_friends_blocked(NxPerson *out, int cap, char *note, size_t note_cap, int *note_error, int *busy);
// The pid of the friend, request, sent request or player met whose id on the game's servers is account (16 hex digits,
// any case), 0 when the lists do not know them: how a lobby's player gets a picture.
int64_t nx_friends_pid_of_account(const char *account);
int nx_friends_lobby_players(void);                          // in the game's lobbies now; -1: not known

// ---- what the player asks for (any thread; each returns at once) ---------------------------------------------------
void nx_friends_open(void);            // a page that shows the lists came on screen: asked sooner, and the extras
void nx_friends_want_lobbies(void);    // the lobby count is on screen: asked for every 45 s for the next minute
int nx_friends_add(const char *typed_code);
typedef enum { NX_VERB_ACCEPT, NX_VERB_DECLINE, NX_VERB_REMOVE, NX_VERB_BLOCK, NX_VERB_UNBLOCK } NxVerb;
int nx_friends_act(NxVerb verb, int64_t pid);
int nx_friends_favorite(int64_t pid, int on);

// ---- the game ------------------------------------------------------------------------------------------------------
// launcher.c's direct handler in native Nextendo mode (launcher_set_direct): GET /local/v1/friends answers the friends
// the game can know (503 {"state":"loading"} while the first list is on its way), /local/v1/voice says it is off,
// anything else is 404. The same contract as the launcher's HTTP answers (status, body in buf).
int nx_local_request(const char *method, const char *path, const char *json, char *buf, size_t cap, const char **body);

// ---- the service (nextendo_auth.c's thread) ------------------------------------------------------------------------
// One step: what is due is asked (the list, an action, the extras, the presence, the lobby count). served: the game
// of this process is online there (the presence says "playing"). Returns the milliseconds until it wants to run again.
uint32_t nx_friends_service(uint64_t now_ms, const NxView *account, int served);
void nx_friends_goodbye(void);   // says "offline" once when something else was said before (3 s at most)
void nx_friends_reset(void);     // another account, or none: nothing of the last one stays in memory

#endif
