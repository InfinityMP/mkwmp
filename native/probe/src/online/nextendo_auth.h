// The player's Nextendo Network account, held by the mod itself (docs/native-ui/PHASE3-MOD-ONLINE.md, section 4.13;
// docs/contracts/NEXTENDO_API.md, sections 1, 2 and 4): the sign-in in the browser (OAuth 2.0 with PKCE, the answer
// on 127.0.0.1), the tokens kept current, the game token, where the game connects, whether the account may go
// online, and the session the game asks for. A port of the MKWMP launcher's NextendoApi, NextendoAccount,
// NextendoLoopback and NextendoVault.
//
// What is kept where:
//   - the refresh token (rotating, 30 days): one protected file (plat.h plat_secret_*: the data protection API on
//     Windows, a file of mode 0600 elsewhere), replaced in one step BEFORE the access token it came with is used, so a
//     crash between the two leaves the newest token on disk. Never in the mod's settings, a log or a page;
//   - the access token (an hour) and the game token (a day): memory only;
//   - who the account is and where PLAY goes online: the mod's settings of the player (mkwmp.ini): nx_pid,
//     nx_username, nx_friend_code, play_on ("nextendo" or "mkwmp"), nx_show_online.
// Nothing of it is sent to an MKWMP server. No token, name, pid or friend code is ever logged.
//
// Threads: the service is one thread of its own beside the online core's worker (a sign-in waits minutes for the
// browser). It starts with nextendo_service_start and is stopped and joined by the core's stop (online_core_on_stop).
// A page's build callback only copies nextendo_view and queues what the player asked for; nothing here waits on the
// UI thread. nextendo_auth_session and nextendo_call block (on the game's thread and the service's).
#ifndef MKWMP_NEXTENDO_AUTH_H
#define MKWMP_NEXTENDO_AUTH_H

#include "../nextendo.h"

#include <stddef.h>
#include <stdint.h>

#define NX_CLIENT_ID "nxc_n38IaT09cMAh"   // a public client: PKCE S256, no secret
#define NX_SCOPES "identity friends presence game.matchmaking"
#define NX_ORIGIN "https://nextendo.network"
#define NX_REGISTER_PATH "/register.html"
#define NX_CALLBACK_PATH "/callback"
#define NX_TITLE_ID "0400c3f00006e000"    // the game's title id, as its own files name it

// ---- pure ---------------------------------------------------------------------------------------------------------
typedef enum { NX_CB_IGNORED = 0, NX_CB_CODE, NX_CB_DENIED } NxCallback;
// Reads a request target ("/callback?code=...&state=..."). Only an answer that carries this sign-in's state counts:
// anything else on that port is not from the page the mod opened. value gets the code (NX_CB_CODE) or the error
// (NX_CB_DENIED), percent-decoded; a code that does not fit is NX_CB_IGNORED.
NxCallback nextendo_callback_parse(const char *target, const char *state, char *value, size_t cap);
// "http://127.0.0.1:<port>/callback": the loopback address itself, never "localhost". 1 when it fits.
int nextendo_redirect_uri(char *out, size_t cap, int port);
// "http://<host>:<port>/callback": host an IPv4 address of this device on its network (the console's sign-in, whose
// answer may come from a phone that scanned the page's QR code; Nextendo accepts the LAN address for the mod's client).
// 1 when it fits and host is a dotted IPv4 address.
int nextendo_redirect_uri_at(char *out, size_t cap, const char *host, int port);
// The page the browser opens to sign in and allow the mod. 1 when it fits.
int nextendo_authorize_url(char *out, size_t cap, const char *origin, const char *redirect_uri, const char *challenge,
                           const char *state);
// key=value&... with both percent-encoded (RFC 3986 unreserved characters kept), for a form body or a query.
// pairs: n_pairs keys each followed by its value. The length, 0 when it does not fit.
size_t nextendo_form_encode(char *out, size_t cap, const char *const *pairs, int n_pairs);

typedef enum {
    NXE_OK = 0,
    NXE_UNREACHABLE,   // network trouble, or the service is failing: later
    NXE_SIGNED_OUT,    // the sign-in is no longer good (revoked, 30 days unused): sign in again
    NXE_SCOPE,         // the sign-in lacks a permission the mod needs (403 with the access token): sign in again
    NXE_LIMITED,       // too many requests: wait as told
    NXE_BAD,           // an answer that is not what the contract says
    NXE_REFUSED,       // this one thing was refused (an unknown friend code...): the caller says which
} NxError;
// What a status means for a call with a bearer. access: the bearer is the access token (403 is then its scope).
NxError nextendo_status_error(int http_status, int access);
// How long a 429 asks to wait, in seconds: Retry-After (0: it said none, a minute then), 1 s to 1 h.
int nextendo_retry_after(int header_seconds);
// The text the player reads for a failed call (English until the catalogs). seconds: NXE_LIMITED's wait.
const char *nextendo_error_text(NxError e, int seconds, char *buf, size_t cap);
// The text for a reason of the online check ("unverified", "elsewhere"...).
const char *nextendo_refusal_text(const char *reason);

enum { NX_REFRESH_MAX = 1024 };
typedef struct {
    char access[NX_TOKEN_MAX], refresh[NX_REFRESH_MAX];
    int expires_in;   // seconds, 1 to 86400 (3600 when not said)
} NxTokens;
// The token endpoint's answer. keep_refresh: the token that was used (a server that sends no new one left it good);
// NULL for a first exchange, which must bring one. 1 when it is usable.
int nextendo_parse_tokens(const char *body, const char *keep_refresh, NxTokens *out);

typedef struct {
    int64_t pid;
    char username[64], friend_code[32], display_name[68];
    char account[17];   // the account's id on the game's servers, 16 lowercase hex digits; "" while it is not told
} NxUser;
int nextendo_parse_user(const char *body, NxUser *out);
typedef struct {
    char token[NX_TOKEN_MAX];   // "nx2..."
    NxUser user;                // display_name is not part of this answer
    int expires_in;             // seconds, 1 to 7 days (a day when not said)
} NxGameToken;
int nextendo_parse_game_token(const char *body, NxGameToken *out);
enum { NX_CA_MAX = 64 * 1024 };
typedef struct {
    char server_host[128], nat_host[128];
    char *ca_pem;   // NX_CA_MAX bytes of the caller's: the certificate, line ends as \n, one at the end
} NxNetwork;
int nextendo_parse_network(const char *body, NxNetwork *out);
// {allow, reason}: 1 when it is that; reason is "" when allowed, "unknown" when refused without one.
int nextendo_parse_online(const char *body, int *allow, char *reason, size_t cap);
// The id an account has on the game's servers, from an entry's "nsa", else "npln_account_id", else "account_hex": a
// string of 1 to 16 hex digits in either case, not zero, as 16 lowercase digits. 0 and "" when the entry has none.
int nextendo_account_hex(const char *object, char out[17]);

enum { NX_PLAY_NEXTENDO = 0, NX_PLAY_MKWMP = 1 };
// Where PLAY goes online, from the settings' play_on: "nextendo" and "mkwmp" as they are; anything else, unset
// included, Nextendo Network (the default provider), unless a PIN is kept (signed in on an MKWMP server before): MKWMP.
int nextendo_play_on(const char *play_on, const char *server, const char *pin);
// The same from the core's settings now (the UI thread's way to know what was chosen, before the account's thread
// has updated its view).
int nextendo_provider(void);
// 1 when the game goes online on Nextendo Network with these settings: chosen, and an account is linked.
int nextendo_mode_of(const char *play_on, const char *nx_pid, const char *server, const char *pin);

// ---- what a page shows --------------------------------------------------------------------------------------------
enum { NX_STANDING_NONE = 0, NX_STANDING_ALLOWED, NX_STANDING_REFUSED, NX_STANDING_PROBLEM };
typedef struct {
    uint32_t rev;              // counts the changes
    int loaded;                // the settings were read since the service started
    int in_game;               // the service runs in the game's process: the network and the account are fixed there
    int linked;
    int64_t pid;
    char username[64], friend_code[32];
    int play_on;               // NX_PLAY_*
    int mode;                  // linked and Nextendo Network chosen: the game goes online there
    int show_online;           // friends see the player online while the mod's pages are open
    int linking;               // a sign-in waits for the browser
    int browser_opened;        // the system took the address (0: the player opens it by hand)
    int lan;                   // the answer comes to this device's network address: a phone may open link_url (QR code)
    char link_url[900];        // while linking: the address to open, on this device
    int checking;
    int standing;              // NX_STANDING_*
    char standing_reason[24];  // REFUSED: the online check's reason
    char standing_text[200];   // REFUSED and PROBLEM: what the player reads
    char note[200];            // how the last thing the player asked for ended; "" for nothing
    int note_error;
} NxView;
void nextendo_view(NxView *out);   // any thread; waits for nothing but a copy

// ---- what the player asks for (any thread; each returns at once, the service does it) -----------------------------
int nextendo_sign_in(void);              // 1 asked. Not in the game's process, not while one waits.
void nextendo_sign_in_cancel(void);
int nextendo_sign_out(void);             // forgets the account here, then revokes the sign-in there
int nextendo_set_play_on(int network);   // NX_PLAY_*; not in the game's process
void nextendo_set_show_online(int on);
int nextendo_check(void);                // asks who the account is and whether it may go online, again
int nextendo_open_register(void);        // the page where an account is made, in the browser; 1 when it was taken

// ---- the service --------------------------------------------------------------------------------------------------
// Starts the thread on a running online core (its settings and log) and registers the stop with it. 1 when it runs.
int nextendo_service_start(void);
void nextendo_service_stop(void);       // joined; the tokens in memory are dropped (the file stays)
int nextendo_service_threads(void);     // 0 after the stop
void nextendo_service_wake(void);
// A notice for the player (a refused session, a friend who came online): tone 0 info, 1 warning. Set once by the UI.
typedef void (*NxNotice)(int tone, const char *id, const char *title, const char *text);
void nextendo_on_notice(NxNotice fn);
void nextendo_notice(int tone, const char *id, const char *title, const char *text);

// ---- calls with the account (blocking: the service's thread, the game's) -----------------------------------------
// One call with the access token (renewed first when it is about to end; one refused as no longer good is made once
// more with a new one). json: a request body or NULL. out gets the answer's body. *status the HTTP status,
// *retry_after the seconds to wait for NXE_LIMITED (both may be NULL).
NxError nextendo_call(const char *method, const char *path, const char *json, char *out, size_t cap, int *status,
                      int *retry_after);
NxError nextendo_call_in(int timeout_ms, const char *method, const char *path, const char *json, char *out, size_t cap,
                         int *status, int *retry_after);   // the same, waiting at most this long for the answer
const char *nextendo_origin(void);   // where every call goes: NX_ORIGIN (a test's fake provider)
// <the mod's data folder>/name, the folder made: MKWMP_DATA_DIR, else plat_user_data_dir("mkwmp") (the "ui"
// extension gives the mod no folder of its own yet). 1 on success.
int nextendo_data_path(char *out, size_t cap, const char *name);
// The id of the linked account on the game's servers ("" while it is not told), and its pid (0: none).
int64_t nextendo_self(char account[17]);

// ---- the game (native mode: no launcher answers /local/v1/nextendo/session) ---------------------------------------
// nextendo.c's source of sessions (nextendo_set_source): the game token with at least an hour left, who it is for,
// where the game connects, and the certificate written as "nextendo-ca.pem" into the mod's folder (plat_home_path).
// The online check is asked again (at most once a minute); a refusal is told to the player once.
void nextendo_auth_session(NxSession *out);
int nextendo_served(void);   // a session was handed to this process's game

// ---- for tests ----------------------------------------------------------------------------------------------------
void nextendo_auth_set_origin(const char *origin);                 // NULL: NX_ORIGIN
void nextendo_auth_set_data_dir(const char *dir);                  // NULL: the default
void nextendo_auth_set_browser(int (*open)(const char *url));      // NULL: plat_open_url
// 1: the next refresh "crashes" right after the new refresh token is on disk: everything in memory is dropped and
// the call fails, as a process that died there. The next call starts from the file.
void nextendo_auth_crash_after_save(int on);
void nextendo_auth_expire_access(void);                            // the access token in memory counts as ended
void nextendo_auth_expire_game_token(void);                        // so does the game token
// 1: the service's thread does nothing from when this returns (what it was doing has ended), so a test's own calls
// are the only ones that renew a token; 0: it goes on.
void nextendo_auth_hold(int on);

#endif
