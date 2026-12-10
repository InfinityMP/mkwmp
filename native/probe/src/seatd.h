// The MKWMP launcher's local API (docs/contracts/LAUNCHER_API.md), answered inside the game when no launcher runs: the
// plugin build with the account the MKWMP launcher wrote into the mod's settings. seat.c, friends.c and voice.c keep asking
// /local/v1/... through launcher.c, which hands the requests here instead of to a socket (launcher_set_direct), and
// this file calls the seat server itself (seatapi.c).
#ifndef MKWMP_SEATD_H
#define MKWMP_SEATD_H

#include <stddef.h>

typedef struct {
    char server[256];   // the seat server's base URL (seatapi_base)
    char accounts[300]; // where the account is (seatapi_accounts_base): the server, or the Identity Provider it names
    char name[17];      // the registered name the player plays as
    char pin[7];
    int voice;          // voice chat on
    // The mod's settings (MkwPluginApi.setting_get / setting_set): the players muted in game are kept there, across
    // games (keys mutes.1..mutes.3, account ids). NULL: kept for this game only.
    int (*setting_get)(const char *key, char *out, size_t cap);
    int (*setting_set)(const char *key, const char *value);
    int watch_friends;   // a thread follows the friends list (long poll) and logs a line per change (notify.c)
    int lang_pt;         // those lines in Brazilian Portuguese (the menu language)
} SeatdConfig;

enum { SEATD_MUTES_MAX = 64 };
typedef struct {
    unsigned long long account;
    char name[40];   // "" when the game did not say
} SeatdMute;

// Starts answering with this account. The lobby CA the server publishes is written to <home>/mkwmp-lobby-ca.pem.
void seatd_start(const SeatdConfig *cfg);
// The friends watcher of watch_friends, started later (once): a config started without it gets it now. In native
// mode it is never started: the mod's own friends service (online/friendsvc.h) holds the presence and the list.
// Nothing before seatd_start.
void seatd_watch_friends(void);

// The seat as the player sees it, after every answer of the seat server to /local/v1/seat (the game's Online Play,
// the queue's wait, the heartbeat) and when the game ends (SEATD_SEAT_NONE).
enum { SEATD_SEAT_NONE, SEATD_SEAT_SEATED, SEATD_SEAT_QUEUED, SEATD_SEAT_REFUSED, SEATD_SEAT_UNAVAILABLE };
typedef struct {
    int state;             // SEATD_SEAT_*
    int position, total;   // queued: the place in line; both: the server's seats
    int room_players;      // seated: the players of the room the lobby put the seat in (0: in none)
    char code[48];         // refused, unavailable: the server's error code ("PIN_WRONG", "OFFLINE"...)
    char message[200];     // ... and its own words
} SeatdSeat;
// sink is called on the thread that asked (the game's, the keepalive's) with seatd's lock held: it must return at
// once and call nothing of seatd. NULL: nobody is told. Native mode: the Online tab's status and the queue's toast.
void seatd_on_seat(void (*sink)(const SeatdSeat *seat));
// Native mode: asked before every new join (not a heartbeat) with the seat server's address; non-zero refuses the seat
// with why (online/update.h update_online_gate: a mod too old for this server to play online). NULL: nothing is asked.
void seatd_on_join(int (*gate)(const char *server, char *why, size_t cap));
// launcher.c's direct handler: the same contract as its HTTP answers (status, body in buf).
int seatd_request(const char *method, const char *path, const char *json, char *buf, size_t cap, const char **body);
// The device list the voice engine last reported
// ({"inputs":[{"id","name"}],"outputs":[...]}; 0 until it did), the players muted, and unmuting one (voice.c reads
// the list back at its next poll).
int seatd_devices_json(char *out, size_t cap);
int seatd_mutes(SeatdMute *out, int max);
void seatd_unmute(unsigned long long account);

// The game ends (MkwPluginApi.on_exit): free the seat and end the presence at once, so friends see the player leave
// and the seat goes to the next in line now, not after the server's 60 s timeout. Short timeouts; best effort.
void seatd_stop(void);

#endif
