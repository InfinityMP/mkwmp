// See nextendo_auth.h. Three locks, never nested the other way round:
//   g_life   orders the service's start and stop (held over the join);
//   g_gate   guards the tokens (A): held over a refresh, the game token, the online check and the network answer, so
//            one call at a time renews anything; never taken by a page;
//   g_vlock  guards what a page shows and what the player asked for (copies only).
#include "../ui/strings.h"
#include "nextendo_auth.h"

#include "../plat_net.h"   // before plat.h: Winsock comes before windows.h

#include "../plat_http.h"
#include "core.h"
#include "nx_avatars.h"
#include "nx_crypto.h"
#include "nx_friends.h"
#include "nx_json.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The sign-in's answer comes to 127.0.0.1, for this device's own browser (the console's too). Built with
// MKWMP_NX_LAN_SIGN_IN=1 on the console (the PS5 build), it comes to the console's network address instead and
// the page shows that address as a QR code (ui/page_nextendo.c), for a phone on the same network: off by default.
#if defined(MKWMP_BUILTIN) && !defined(_WIN32) && defined(MKWMP_NX_LAN_SIGN_IN) && MKWMP_NX_LAN_SIGN_IN
#define NX_LAN_SIGN_IN 1
#include <ifaddrs.h>
#include <net/if.h>
#else
#define NX_LAN_SIGN_IN 0
#endif

enum {
    FG_TIMEOUT_MS = 10000,            // what the player waits for
    GAME_TIMEOUT_MS = 5000,           // what the game's thread waits for, per answer (as for the launcher's)
    BG_TIMEOUT_MS = 8000,             // polls: the service's stop waits for one at most
    LINK_PATIENCE_MS = 5 * 60 * 1000, // how long a sign-in waits for the browser
    HEAD_MAX = 8192, CLIENTS = 4, CLIENT_IDLE_MS = 5000,
    RENEW_ACCESS_MS = 60 * 1000,      // an access token this close to its end is replaced first
    RENEW_GAME_MS = 60 * 60 * 1000,   // the game is never handed a token with less than this left
    ONLINE_FOR_MS = 60 * 1000,        // how long an answer of the online check stands
};
static const char kPurpose[] = "mkwmp/nextendo/refresh-token/v1";   // the launcher's: its nextendo.dat reads as it is
static const char kCaFile[] = "nextendo-ca.pem";

// ---- pure ---------------------------------------------------------------------------------------------------------
static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

// Percent-decodes [s, end) into out. 1 when it fit whole and every escape was two hex digits.
static int url_decode(const char *s, const char *end, char *out, size_t cap) {
    size_t k = 0;
    for (; s < end; s++) {
        char c = *s;
        if (c == '+') c = ' ';
        else if (c == '%') {
            if (end - s < 3 || hex_digit(s[1]) < 0 || hex_digit(s[2]) < 0) return 0;
            c = (char)(hex_digit(s[1]) << 4 | hex_digit(s[2]));
            s += 2;
        }
        if (k + 1 >= cap) return 0;
        out[k++] = c;
    }
    out[k] = 0;
    return 1;
}

NxCallback nextendo_callback_parse(const char *target, const char *state, char *value, size_t cap) {
    if (cap) value[0] = 0;
    if (!target || !state || !state[0] || !cap) return NX_CB_IGNORED;
    const char *mark = strchr(target, '?');
    size_t n = sizeof NX_CALLBACK_PATH - 1;
    if (!mark || (size_t)(mark - target) != n || memcmp(target, NX_CALLBACK_PATH, n)) return NX_CB_IGNORED;
    char got_state[96] = "", error[96] = "", key[24];
    char *code = malloc(HEAD_MAX);
    if (!code) return NX_CB_IGNORED;
    int has_state = 0, has_code = 0, bad = 0;
    code[0] = 0;
    for (const char *p = mark + 1; *p && !bad;) {
        const char *amp = strchr(p, '&'), *end = amp ? amp : p + strlen(p);
        const char *eq = memchr(p, '=', (size_t)(end - p));
        if (eq && url_decode(p, eq, key, sizeof key)) {
            if (!strcmp(key, "state")) has_state = url_decode(eq + 1, end, got_state, sizeof got_state), bad = !has_state;
            else if (!strcmp(key, "code")) has_code = url_decode(eq + 1, end, code, HEAD_MAX), bad = !has_code;
            else if (!strcmp(key, "error") && !url_decode(eq + 1, end, error, sizeof error)) error[0] = 0;
        }
        p = amp ? amp + 1 : end;
    }
    NxCallback kind = NX_CB_IGNORED;
    if (!bad && has_state && nx_same_text(got_state, state)) {
        if (has_code && code[0]) {
            if (strlen(code) < cap) memcpy(value, code, strlen(code) + 1), kind = NX_CB_CODE;
        } else {
            snprintf(value, cap, "%s", error);
            kind = NX_CB_DENIED;
        }
    }
    nx_wipe(code, HEAD_MAX);
    free(code);
    return kind;
}

int nextendo_redirect_uri(char *out, size_t cap, int port) {
    return nextendo_redirect_uri_at(out, cap, "127.0.0.1", port);
}

int nextendo_redirect_uri_at(char *out, size_t cap, const char *host, int port) {
    int dots = 0;
    for (const char *p = host; p && *p; p++) {   // a dotted IPv4 address and nothing else goes into the address
        if (*p == '.') dots++;
        else if (*p < '0' || *p > '9') return 0;
    }
    return host && dots == 3 && port > 0 && port < 65536 &&
           snprintf(out, cap, "http://%s:%d" NX_CALLBACK_PATH, host, port) < (int)cap;
}

size_t nextendo_form_encode(char *out, size_t cap, const char *const *pairs, int n_pairs) {
    static const char kHex[] = "0123456789ABCDEF";
    size_t k = 0;
    for (int i = 0; i < n_pairs * 2; i++) {
        if (i && k + 1 < cap) out[k++] = i % 2 ? '=' : '&';
        for (const unsigned char *p = (const unsigned char *)pairs[i]; *p; p++) {
            int plain = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '.' ||
                        *p == '_' || *p == '~';
            if (k + 4 >= cap) {
                if (cap) out[0] = 0;
                return 0;
            }
            if (plain) out[k++] = (char)*p;
            else out[k++] = '%', out[k++] = kHex[*p >> 4], out[k++] = kHex[*p & 15];
        }
    }
    if (k >= cap) {
        if (cap) out[0] = 0;
        return 0;
    }
    out[k] = 0;
    return k;
}

int nextendo_authorize_url(char *out, size_t cap, const char *origin, const char *redirect_uri, const char *challenge,
                           const char *state) {
    const char *pairs[] = {"response_type", "code", "client_id", NX_CLIENT_ID, "redirect_uri", redirect_uri,
                           "code_challenge", challenge, "code_challenge_method", "S256", "scope", NX_SCOPES, "state", state};
    int n = snprintf(out, cap, "%s/api/oauth/authorize?", origin);
    return n > 0 && (size_t)n < cap && nextendo_form_encode(out + n, cap - (size_t)n, pairs, 7) > 0;
}

NxError nextendo_status_error(int http_status, int access) {
    if (http_status >= 200 && http_status < 300) return NXE_OK;
    if (http_status == 0) return NXE_UNREACHABLE;
    if (http_status == 401) return NXE_SIGNED_OUT;
    if (http_status == 403 && access) return NXE_SCOPE;
    if (http_status == 429) return NXE_LIMITED;
    return http_status >= 500 ? NXE_UNREACHABLE : NXE_BAD;
}

int nextendo_retry_after(int header_seconds) {
    return header_seconds <= 0 ? 60 : header_seconds > 3600 ? 3600 : header_seconds;
}

const char *nextendo_error_text(NxError e, int seconds, char *buf, size_t cap) {
    switch (e) {
    case NXE_OK: return "";
    case NXE_SIGNED_OUT: return TR("nx_auth.the_sign_in_is_no_longer_good_sign", "The link is no longer good. Link your Nextendo account again.");
    case NXE_SCOPE: return TR("nx_auth.the_sign_in_lacks_a_permission", "The link lacks a permission MKWMP needs. Link your Nextendo account again.");
    case NXE_LIMITED:
        snprintf(buf, cap, TR("nx_auth.too_many_requests_to_nextendo", "Too many requests to Nextendo Network. Try again in %d s."), seconds > 0 ? seconds : 60);
        return buf;
    case NXE_BAD: return TR("nx_auth.nextendo_network_gave_an_answer", "Nextendo Network gave an answer MKWMP does not understand.");
    case NXE_REFUSED: return TR("nx_auth.nextendo_network_refused_that", "Nextendo Network refused that.");
    default: return TR("nx_auth.nextendo_network_cannot_be_reached", "Nextendo Network cannot be reached right now.");
    }
}

const char *nextendo_refusal_text(const char *reason) {
    if (!strcmp(reason, "disabled")) return TR("nx_auth.online_play_is_turned_off_for_this", "Online play is turned off for this Nextendo account.");
    if (!strcmp(reason, "suspended")) return TR("nx_auth.this_nextendo_account_is_suspended", "This Nextendo account is suspended.");
    if (!strcmp(reason, "unverified")) return TR("nx_auth.confirm_the_e_mail_address_of_your", "Confirm the e-mail address of your Nextendo account on nextendo.network first.");
    if (!strcmp(reason, "discord_unlinked")) return TR("nx_auth.link_a_discord_account_to_your", "Link a Discord account to your Nextendo account on nextendo.network first.");
    if (!strcmp(reason, "elsewhere")) return TR("nx_auth.this_nextendo_account_is_online", "This Nextendo account is online somewhere else.");
    if (!strcmp(reason, "unlinked")) return TR("nx_auth.sign_in_to_nextendo_network_to", "Link your Nextendo account to play online on Nextendo Network.");
    if (!strcmp(reason, "scope")) return TR("nx_auth.the_sign_in_lacks_a_permission", "The link lacks a permission MKWMP needs. Link your Nextendo account again.");
    return TR("nx_auth.this_nextendo_account_cannot_go", "This Nextendo account cannot go online right now.");
}

// Plain printable text without quotes or backslashes: it goes into a header and into a JSON string as it is.
static int token_ok(const char *t) {
    if (!t[0]) return 0;
    for (; *t; t++)
        if (*t <= 0x20 || *t >= 0x7f || *t == '"' || *t == '\\') return 0;
    return 1;
}

static int host_ok(const char *h) {
    if (!h[0]) return 0;
    for (; *h; h++)
        if (!((*h >= 'a' && *h <= 'z') || (*h >= 'A' && *h <= 'Z') || (*h >= '0' && *h <= '9') || *h == '.' || *h == '-')) return 0;
    return 1;
}

static int line_ok(const char *s) {   // one line of someone's text: no control characters
    if (!s[0]) return 0;
    for (; *s; s++)
        if ((unsigned char)*s < 0x20 || *s == 0x7f) return 0;
    return 1;
}

int nextendo_parse_tokens(const char *body, const char *keep_refresh, NxTokens *out) {
    memset(out, 0, sizeof *out);
    const char *v = nxj_value(body);
    if (!nxj_str(nxj_get(v, "access_token"), out->access, sizeof out->access) || !token_ok(out->access)) return 0;
    // The refresh token rotates: the newest one is the one to keep. A server that sends none left the old one good.
    if (!nxj_str(nxj_get(v, "refresh_token"), out->refresh, sizeof out->refresh) || !out->refresh[0]) {
        if (!keep_refresh || strlen(keep_refresh) >= sizeof out->refresh) return 0;
        strcpy(out->refresh, keep_refresh);
    }
    if (!token_ok(out->refresh)) return 0;
    int64_t n = 3600;
    nxj_int(nxj_get(v, "expires_in"), &n);
    out->expires_in = n < 1 ? 1 : n > 86400 ? 86400 : (int)n;
    return 1;
}

int nextendo_account_hex(const char *object, char out[17]) {
    static const char *const kKeys[] = {"nsa", "npln_account_id", "account_hex"};
    out[0] = 0;
    for (size_t i = 0; i < sizeof kKeys / sizeof kKeys[0]; i++) {
        char text[20];
        if (!nxj_str(nxj_get(object, kKeys[i]), text, sizeof text)) continue;
        size_t n = strlen(text);
        int zero = 1, hex = n >= 1 && n <= 16;
        for (size_t k = 0; hex && k < n; k++) {
            if (hex_digit(text[k]) < 0) hex = 0;
            else if (text[k] != '0') zero = 0;
        }
        if (!hex || zero) continue;
        memset(out, '0', 16);
        for (size_t k = 0; k < n; k++) out[16 - n + k] = text[k] >= 'A' && text[k] <= 'F' ? (char)(text[k] + 32) : text[k];
        out[16] = 0;
        return 1;
    }
    return 0;
}

static int parse_who(const char *v, NxUser *out) {
    memset(out, 0, sizeof *out);
    if (!nxj_id(nxj_get(v, "pid"), &out->pid) || out->pid <= 0) return 0;
    if (!nxj_str(nxj_get(v, "username"), out->username, sizeof out->username) || !line_ok(out->username)) return 0;
    nxj_text(nxj_get(v, "friend_code"), out->friend_code, sizeof out->friend_code);
    if (out->friend_code[0] && !line_ok(out->friend_code)) out->friend_code[0] = 0;
    nextendo_account_hex(v, out->account);
    return 1;
}

int nextendo_parse_user(const char *body, NxUser *out) {
    const char *v = nxj_value(body);
    if (!parse_who(v, out)) return 0;
    if (!nxj_text(nxj_get(v, "display_name"), out->display_name, sizeof out->display_name) || !line_ok(out->display_name))
        snprintf(out->display_name, sizeof out->display_name, "%s", out->username);
    return 1;
}

int nextendo_parse_game_token(const char *body, NxGameToken *out) {
    memset(out, 0, sizeof *out);
    const char *v = nxj_value(body);
    if (!nxj_str(nxj_get(v, "nex_token"), out->token, sizeof out->token) || strncmp(out->token, "nx2", 3) || !token_ok(out->token) ||
        !parse_who(v, &out->user)) {
        nx_wipe(out, sizeof *out);
        return 0;
    }
    int64_t n = 86400;
    nxj_int(nxj_get(v, "expires_in"), &n);
    out->expires_in = n < 1 ? 1 : n > 7 * 86400 ? 7 * 86400 : (int)n;
    return 1;
}

int nextendo_parse_network(const char *body, NxNetwork *out) {
    const char *v = nxj_value(body);
    char *pem = out->ca_pem;
    out->server_host[0] = out->nat_host[0] = 0;
    if (!pem) return 0;
    pem[0] = 0;
    if (!nxj_str(nxj_get(v, "server_host"), out->server_host, sizeof out->server_host) || !host_ok(out->server_host) ||
        !nxj_str(nxj_get(v, "nat_host"), out->nat_host, sizeof out->nat_host) || !host_ok(out->nat_host) ||
        !nxj_str(nxj_get(v, "ca_pem"), pem, NX_CA_MAX - 2) || !strstr(pem, "-----BEGIN CERTIFICATE-----") ||
        !strstr(pem, "-----END CERTIFICATE-----")) {
        pem[0] = 0;
        return 0;
    }
    // line ends as \n, nothing around it, one \n at the end
    size_t k = 0;
    const char *p = pem;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    for (; *p; p++) {
        if (*p == '\r') {
            if (p[1] != '\n') pem[k++] = '\n';
        } else pem[k++] = *p;
    }
    while (k && (pem[k - 1] == ' ' || pem[k - 1] == '\t' || pem[k - 1] == '\n')) k--;
    pem[k++] = '\n';
    pem[k] = 0;
    return 1;
}

int nextendo_parse_online(const char *body, int *allow, char *reason, size_t cap) {
    const char *v = nxj_value(body);
    if (cap) reason[0] = 0;
    if (!nxj_bool(nxj_get(v, "allow"), allow)) return 0;
    if (!*allow && (!nxj_text(nxj_get(v, "reason"), reason, cap) || !reason[0])) snprintf(reason, cap, "unknown");
    if (*allow && cap) reason[0] = 0;
    return 1;
}

int nextendo_play_on(const char *play_on, const char *server, const char *pin) {
    if (play_on && !strcmp(play_on, "nextendo")) return NX_PLAY_NEXTENDO;
    if (play_on && !strcmp(play_on, "mkwmp")) return NX_PLAY_MKWMP;
    (void)server;
    // unset: Nextendo Network is the default provider, except for a player who already signed in on an MKWMP server
    // (a PIN is kept: the launcher's players who moved to the mod), who stays there until they choose
    return pin && pin[0] ? NX_PLAY_MKWMP : NX_PLAY_NEXTENDO;
}

int nextendo_mode_of(const char *play_on, const char *nx_pid, const char *server, const char *pin) {
    return nx_pid && strtoll(nx_pid, NULL, 10) > 0 && nextendo_play_on(play_on, server, pin) == NX_PLAY_NEXTENDO;
}

int nextendo_provider(void) {
    char play[16] = "", server[8] = "", pin[16] = "";
    online_core_setting_get("play_on", play, sizeof play);
    online_core_setting_get("pin", pin, sizeof pin);
    return nextendo_play_on(play, server, pin);
}

// ---- the state ----------------------------------------------------------------------------------------------------
static PlatLock g_life = PLAT_LOCK_INIT, g_gate = PLAT_LOCK_INIT, g_vlock = PLAT_LOCK_INIT;
static NxView g_view;
static struct { int sign_in, cancel, sign_out, check, play_on, show; } g_cmd = {.play_on = -1, .show = -1};
static PlatThread *g_thread;
static PlatEvent *g_wake;
static int32_t g_threads, g_quit, g_on, g_crash_after_save, g_hold, g_held;
static NxNotice g_notice;
static char g_origin[160], g_data_dir[900];
static int (*g_browser)(const char *url);
// How long a call made under g_gate waits for its answer (set under it): the player's patience, or the game's thread's.
static int g_fg_ms = FG_TIMEOUT_MS;

// The tokens: under g_gate.
static struct {
    char refresh[NX_REFRESH_MAX];
    char access[NX_TOKEN_MAX];
    uint64_t access_until;            // plat_ms; 0: none
    NxGameToken grant;
    int have_grant;
    uint64_t grant_until, grant_retry_at;
    int64_t grant_expires_unix_ms;
    char server_host[128], nat_host[128];
    int have_network, ca_written;
    int have_online, allow;
    char reason[24];
    uint64_t online_at;
    int64_t own_pid;
    char own_account[17];             // the account's id on the game's servers, as last told
    int served;                       // the game of this process already got a session
    int asked_who;                    // who the account is was asked for the session (its id on the game's servers)
    char toasted[24];                 // the refusal last told to the player
} A;

// What a page shows changes: v is the view, under its lock; the runtime is told to build again.
#define VIEW(...)                                                                \
    do {                                                                         \
        plat_lock(&g_vlock);                                                     \
        NxView *v = &g_view;                                                     \
        __VA_ARGS__;                                                             \
        v->mode = v->linked && v->play_on == NX_PLAY_NEXTENDO;                   \
        v->rev++;                                                                \
        plat_unlock(&g_vlock);                                                   \
        online_core_edit(NULL, NULL);                                            \
    } while (0)

void nextendo_view(NxView *out) {
    plat_lock_shared(&g_vlock);
    *out = g_view;
    plat_unlock_shared(&g_vlock);
}

static void note(const char *text, int error) { VIEW(snprintf(v->note, sizeof v->note, "%s", text ? text : ""), v->note_error = error); }

static int64_t self_pid(void) {
    plat_lock_shared(&g_vlock);
    int64_t pid = g_view.linked ? g_view.pid : 0;
    plat_unlock_shared(&g_vlock);
    return pid;
}

int64_t nextendo_self(char account[17]) {
    int64_t pid = self_pid();
    if (account) {
        account[0] = 0;
        plat_lock_shared(&g_gate);
        if (pid && A.own_pid == pid) memcpy(account, A.own_account, 17);
        plat_unlock_shared(&g_gate);
    }
    return pid;
}

int nextendo_served(void) {
    plat_lock_shared(&g_gate);
    int served = A.served;
    plat_unlock_shared(&g_gate);
    return served;
}

const char *nextendo_origin(void) { return g_origin[0] ? g_origin : NX_ORIGIN; }
void nextendo_auth_set_origin(const char *origin) { snprintf(g_origin, sizeof g_origin, "%s", origin ? origin : ""); }
void nextendo_auth_set_data_dir(const char *dir) { snprintf(g_data_dir, sizeof g_data_dir, "%s", dir ? dir : ""); }
void nextendo_auth_set_browser(int (*open)(const char *url)) { g_browser = open; }
void nextendo_auth_crash_after_save(int on) { plat_store(&g_crash_after_save, on); }
void nextendo_on_notice(NxNotice fn) { g_notice = fn; }

void nextendo_notice(int tone, const char *id, const char *title, const char *text) {
    NxNotice fn = g_notice;
    if (fn) fn(tone, id, title, text);
}

static uint64_t unix_ms(void) {
    int64_t t[2];
    plat_realtime(t);
    return (uint64_t)t[0] * 1000u + (uint64_t)t[1] / 1000000u;
}

// ---- files --------------------------------------------------------------------------------------------------------
int nextendo_data_path(char *out, size_t cap, const char *name) {
    char dir[900];
    if (g_data_dir[0]) snprintf(dir, sizeof dir, "%s", g_data_dir);
    else if (!plat_getenv("MKWMP_DATA_DIR", dir, sizeof dir) || !dir[0]) {
        if (!plat_user_data_dir(dir, sizeof dir, "mkwmp")) return 0;
    }
    size_t n = strlen(dir);
    while (n > 1 && (dir[n - 1] == '/' || dir[n - 1] == '\\')) dir[--n] = 0;
    if (!plat_mkdirs(dir)) return 0;
#ifdef _WIN32
    return snprintf(out, cap, "%s\\%s", dir, name) < (int)cap;
#else
    return snprintf(out, cap, "%s/%s", dir, name) < (int)cap;
#endif
}

// One file per account, named by a hash of its pid (no pid on disk): the mod's data folder is shared by every player
// profile of the runtime. "nextendo.dat" is the launcher's file, as the installer brings it over: read when the
// account has no file of its own yet.
static int vault_path(int64_t pid, char *out, size_t cap) {
    char key[64], id[17], name[48];
    int n = snprintf(key, sizeof key, "mkwmp nextendo vault %lld", (long long)pid);
    nx_sha256_hex(key, (size_t)n, id, 16);
    snprintf(name, sizeof name, "nextendo-%s.dat", id);
    return nextendo_data_path(out, cap, name);
}

static int vault_load(int64_t pid, char out[NX_REFRESH_MAX]) {
    char path[1024];
    long n = vault_path(pid, path, sizeof path) ? plat_secret_get(path, kPurpose, out, NX_REFRESH_MAX - 1) : -1;
    if (n <= 0 && nextendo_data_path(path, sizeof path, "nextendo.dat")) n = plat_secret_get(path, kPurpose, out, NX_REFRESH_MAX - 1);
    if (n <= 0) {
        out[0] = 0;
        return 0;
    }
    out[n] = 0;
    if (!token_ok(out)) nx_wipe(out, NX_REFRESH_MAX);
    return out[0] != 0;
}

static int vault_save(int64_t pid, const char *refresh) {
    char path[1024];
    return vault_path(pid, path, sizeof path) && plat_secret_set(path, kPurpose, refresh, strlen(refresh));
}

static void vault_clear(int64_t pid) {
    char path[1024];
    if (vault_path(pid, path, sizeof path)) plat_secret_clear(path);
    if (nextendo_data_path(path, sizeof path, "nextendo.dat")) plat_secret_clear(path);
}

// ---- HTTP ---------------------------------------------------------------------------------------------------------
// What one operation needs beside the stack (a game thread's stack is small): bodies, tokens, forms.
typedef struct {
    char body[NX_CA_MAX + 8192];
    char ca[NX_CA_MAX];
    char form[NX_TOKEN_MAX + NX_REFRESH_MAX + 512];
    char access[NX_TOKEN_MAX];
    NxTokens tokens;
    NxGameToken game;
} Scratch;

static Scratch *scratch_new(void) { return calloc(1, sizeof(Scratch)); }
static void scratch_free(Scratch *s) {
    if (!s) return;
    nx_wipe(s, sizeof *s);
    free(s);
}

static NxError http(const char *method, const char *path, const char *bearer, int access, const char *body, const char *type,
                    char *out, size_t cap, int timeout_ms, int *status, int *retry_after) {
    char url[400];
    if (cap) out[0] = 0;
    if (snprintf(url, sizeof url, "%s%s", nextendo_origin(), path) >= (int)sizeof url) return NXE_BAD;
    PlatHttpRequest q = {.method = method, .url = url, .bearer = bearer, .body = body, .body_len = body ? strlen(body) : 0,
                         .content_type = type, .accept = "application/json", .timeout_ms = timeout_ms, .no_redirect = 1};
    PlatHttpResult r = plat_http_ex(&q, out, cap);
    if (status) *status = r.status;
    NxError e = nextendo_status_error(r.status, access);
    if (retry_after) *retry_after = e == NXE_LIMITED ? nextendo_retry_after(r.retry_after) : 0;
    if (!r.status) {
        static int32_t told;   // once per run: the reason is the system's, never an address with a token
        if (plat_cas(&told, 1, 0) == 0) online_core_log("nextendo: no answer (%s)", plat_http_error());
    }
    return e;
}

// The token endpoint, with s->form. The tokens are in s->tokens on NXE_OK.
static NxError token_call(Scratch *s, const char *keep_refresh, int timeout_ms) {
    int status = 0;
    NxError e = http("POST", "/api/oauth/token", NULL, 0, s->form, "application/x-www-form-urlencoded", s->body, sizeof s->body,
                     timeout_ms, &status, NULL);
    nx_wipe(s->form, sizeof s->form);
    if (e == NXE_OK) return nextendo_parse_tokens(s->body, keep_refresh, &s->tokens) ? NXE_OK : NXE_BAD;
    // invalid_grant and its kin: the code or the refresh token is not (or no longer) good
    return status == 400 || status == 401 || status == 403 ? NXE_SIGNED_OUT : e;
}

// ---- the tokens (g_gate held by the caller) -----------------------------------------------------------------------
static void drop(void) {
    int served = A.served;
    nx_wipe(&A, sizeof A);
    A.served = served;   // the process's game is the same one
}

// The tokens of a refresh or a first exchange become the account's: the refresh token is on disk before the access
// token is used for anything. 1 when it could be kept there (0: it lasts this run).
static int keep(const NxTokens *t, int64_t pid, int *crashed) {
    snprintf(A.refresh, sizeof A.refresh, "%s", t->refresh);
    int kept = vault_save(pid, A.refresh);
    if (plat_xchg(&g_crash_after_save, 0)) {   // a test's crash: the process "dies" here
        drop();
        *crashed = 1;
        return kept;
    }
    snprintf(A.access, sizeof A.access, "%s", t->access);
    A.access_until = plat_ms() + (uint64_t)t->expires_in * 1000u;
    return kept;
}

static NxError refresh_once(Scratch *s, int64_t pid) {
    const char *pairs[] = {"grant_type", "refresh_token", "refresh_token", A.refresh, "client_id", NX_CLIENT_ID};
    if (!nextendo_form_encode(s->form, sizeof s->form, pairs, 3)) return NXE_BAD;
    NxError e = token_call(s, A.refresh, g_fg_ms);
    if (e != NXE_OK) return e;
    int crashed = 0;
    keep(&s->tokens, pid, &crashed);
    nx_wipe(&s->tokens, sizeof s->tokens);
    return crashed ? NXE_UNREACHABLE : NXE_OK;
}

// An access token with at least a minute left in A.access; a new one (and the refresh token it rotates to) when not.
static NxError access_locked(Scratch *s, int fresh) {
    if (!fresh && A.access[0] && A.access_until > plat_ms() + RENEW_ACCESS_MS) return NXE_OK;
    int64_t pid = self_pid();
    if (!pid) return NXE_SIGNED_OUT;
    if (!A.refresh[0] && !vault_load(pid, A.refresh)) return NXE_SIGNED_OUT;
    A.access[0] = 0, A.access_until = 0;
    NxError e = refresh_once(s, pid);
    if (e == NXE_SIGNED_OUT) {
        // refused: the other process of the mod (the start screen, the game) may have renewed it since this one read it
        char disk[NX_REFRESH_MAX];
        if (vault_load(pid, disk) && strcmp(disk, A.refresh)) {
            memcpy(A.refresh, disk, sizeof disk);
            e = refresh_once(s, pid);
        }
        nx_wipe(disk, sizeof disk);
    }
    return e;
}

// A call with the access token; one that is refused as no longer good is made once more with a new one.
static NxError with_access(Scratch *s, const char *method, const char *path, int *retry_after) {
    NxError e = access_locked(s, 0);
    if (e != NXE_OK) return e;
    e = http(method, path, A.access, 1, NULL, NULL, s->body, sizeof s->body, g_fg_ms, NULL, retry_after);
    if (e == NXE_SIGNED_OUT && (e = access_locked(s, 1)) == NXE_OK)
        e = http(method, path, A.access, 1, NULL, NULL, s->body, sizeof s->body, g_fg_ms, NULL, retry_after);
    return e;
}

static void keep_account(const NxUser *u) {
    if (u->account[0]) A.own_pid = u->pid, memcpy(A.own_account, u->account, 17);
}

// The game token, with at least an hour left whenever one is given.
static NxError grant_locked(Scratch *s, int *retry_s) {
    uint64_t now = plat_ms();
    if (A.have_grant && A.grant_until > now + RENEW_GAME_MS) return NXE_OK;
    // Less than an hour left (or none): a new one, unless we were told to wait and the one in hand still works.
    int usable = A.have_grant && A.grant_until > now;
    if (now < A.grant_retry_at) {
        if (retry_s) *retry_s = (int)((A.grant_retry_at - now + 999) / 1000);
        return usable ? NXE_OK : NXE_LIMITED;
    }
    int retry = 0;
    NxError e = with_access(s, "POST", "/api/nex-token", &retry);
    if (e == NXE_OK && !nextendo_parse_game_token(s->body, &s->game)) e = NXE_BAD;
    nx_wipe(s->body, sizeof s->body);
    if (e == NXE_OK) {
        A.grant = s->game;
        nx_wipe(&s->game, sizeof s->game);
        A.have_grant = 1;
        A.grant_until = plat_ms() + (uint64_t)A.grant.expires_in * 1000u;
        A.grant_expires_unix_ms = (int64_t)unix_ms() + (int64_t)A.grant.expires_in * 1000;
        A.have_online = 0;   // asked with the old token
        keep_account(&A.grant.user);
        return NXE_OK;
    }
    if (e == NXE_LIMITED) {
        A.grant_retry_at = plat_ms() + (uint64_t)retry * 1000u;
        if (retry_s) *retry_s = retry;
    }
    return usable && (e == NXE_LIMITED || e == NXE_UNREACHABLE) ? NXE_OK : e;
}

// Whether the account may go online now; the last answer stands for a minute unless fresh. Asked with the game token.
static NxError online_locked(Scratch *s, int fresh, int *retry_s) {
    uint64_t now = plat_ms();
    if (!fresh && A.have_online && now - A.online_at < ONLINE_FOR_MS) return NXE_OK;
    NxError e = grant_locked(s, retry_s);
    if (e != NXE_OK) return e;
    e = http("GET", "/api/online-status", A.grant.token, 0, NULL, NULL, s->body, sizeof s->body, g_fg_ms, NULL, retry_s);
    if (e == NXE_SIGNED_OUT) {   // the game token itself was refused: a new one, once
        A.have_grant = 0;
        if ((e = grant_locked(s, retry_s)) != NXE_OK) return e;
        e = http("GET", "/api/online-status", A.grant.token, 0, NULL, NULL, s->body, sizeof s->body, g_fg_ms, NULL, retry_s);
    }
    if (e != NXE_OK) return e;
    int allow = 0;
    char reason[sizeof A.reason];
    if (!nextendo_parse_online(s->body, &allow, reason, sizeof reason)) return NXE_BAD;
    A.have_online = 1, A.allow = allow, A.online_at = plat_ms();
    memcpy(A.reason, reason, sizeof reason);
    return NXE_OK;
}

// Where the game connects and the certificate it trusts (written into the mod's folder when write_ca).
static NxError network_locked(Scratch *s, int fresh, int write_ca) {
    if (!fresh && A.have_network && (!write_ca || A.ca_written)) return NXE_OK;
    NxError e = with_access(s, "GET", "/api/developers/network-config", NULL);
    if (e != NXE_OK) return e;
    NxNetwork net = {.ca_pem = s->ca};
    if (!nextendo_parse_network(s->body, &net)) return NXE_BAD;
    memcpy(A.server_host, net.server_host, sizeof A.server_host);
    memcpy(A.nat_host, net.nat_host, sizeof A.nat_host);
    A.have_network = 1;
    if (write_ca) {
        char path[1024];
        A.ca_written = plat_home_path(path, sizeof path, kCaFile) && plat_write_private(path, s->ca, strlen(s->ca));
        if (!A.ca_written) online_core_log("nextendo: the certificate could not be written into the mod's folder (error %lu)", plat_last_error());
    }
    return NXE_OK;
}

NxError nextendo_call(const char *method, const char *path, const char *json, char *out, size_t cap, int *status,
                      int *retry_after) {
    return nextendo_call_in(BG_TIMEOUT_MS, method, path, json, out, cap, status, retry_after);
}

NxError nextendo_call_in(int timeout_ms, const char *method, const char *path, const char *json, char *out, size_t cap,
                         int *status, int *retry_after) {
    Scratch *s = scratch_new();
    if (cap) out[0] = 0;
    if (status) *status = 0;
    if (retry_after) *retry_after = 0;
    if (!s) return NXE_UNREACHABLE;
    plat_lock(&g_gate);
    NxError e = access_locked(s, 0);
    if (e == NXE_OK) memcpy(s->access, A.access, sizeof s->access);
    plat_unlock(&g_gate);
    if (e == NXE_OK) {
        // not under the gate: the friends list and the presence never keep the game waiting for its token
        e = http(method, path, s->access, 1, json, NULL, out, cap, timeout_ms, status, retry_after);
        if (e == NXE_SIGNED_OUT) {
            plat_lock(&g_gate);
            e = access_locked(s, !strcmp(A.access, s->access));   // another call may have renewed it meanwhile
            if (e == NXE_OK) memcpy(s->access, A.access, sizeof s->access);
            plat_unlock(&g_gate);
            if (e == NXE_OK) e = http(method, path, s->access, 1, json, NULL, out, cap, timeout_ms, status, retry_after);
        }
    }
    scratch_free(s);
    return e;
}

void nextendo_auth_expire_access(void) {
    plat_lock(&g_gate);
    A.access_until = 0;
    plat_unlock(&g_gate);
}

void nextendo_auth_expire_game_token(void) {
    plat_lock(&g_gate);
    A.have_grant = 0, A.have_online = 0;
    plat_unlock(&g_gate);
}

void nextendo_auth_hold(int on) {
    plat_store(&g_hold, on != 0);
    nextendo_service_wake();
    while (on && plat_load(&g_on) && !plat_load(&g_held)) plat_sleep_ms(2);   // what it was doing has ended
}

// ---- the settings (the service's thread, or the game's) -----------------------------------------------------------
static void load_link(void) {
    char pid[24] = "", name[64] = "", code[32] = "", play[16] = "", server[256] = "", pin[16] = "", show[8] = "";
    online_core_setting_get("nx_pid", pid, sizeof pid);
    online_core_setting_get("nx_username", name, sizeof name);
    online_core_setting_get("nx_friend_code", code, sizeof code);
    online_core_setting_get("play_on", play, sizeof play);
    online_core_setting_get("server", server, sizeof server);
    online_core_setting_get("pin", pin, sizeof pin);
    online_core_setting_get("nx_show_online", show, sizeof show);
    OnlineSnapshot core;
    online_core_snapshot(&core);
    long long n = strtoll(pid, NULL, 10);
    VIEW(v->linked = n > 0 && line_ok(name), v->pid = v->linked ? n : 0,
         snprintf(v->username, sizeof v->username, "%s", v->linked ? name : ""),
         snprintf(v->friend_code, sizeof v->friend_code, "%s", v->linked ? code : ""),
         v->play_on = nextendo_play_on(play, server, pin), v->show_online = strcmp(show, "0") != 0,
         v->in_game = core.where == ONLINE_HOST_GAME, v->loaded = 1);
}

// Who the account is, into the settings and the view (the name or the friend code changed there, or a sign-in).
static void follow_account(const NxUser *u, int choose_nextendo) {
    char pid[24];
    snprintf(pid, sizeof pid, "%lld", (long long)u->pid);
    online_core_setting_set("nx_pid", pid);
    online_core_setting_set("nx_username", u->username);
    online_core_setting_set("nx_friend_code", u->friend_code);
    if (choose_nextendo) online_core_setting_set("play_on", "nextendo");
    VIEW(v->linked = 1, v->pid = u->pid, snprintf(v->username, sizeof v->username, "%s", u->username),
         snprintf(v->friend_code, sizeof v->friend_code, "%s", u->friend_code),
         v->play_on = choose_nextendo ? NX_PLAY_NEXTENDO : v->play_on);
}

static void standing(int kind, const char *reason, const char *text) {
    VIEW(v->standing = kind, snprintf(v->standing_reason, sizeof v->standing_reason, "%s", reason ? reason : ""),
         snprintf(v->standing_text, sizeof v->standing_text, "%s", text ? text : ""), v->checking = 0);
}

static void problem(NxError e, int retry_s) {
    char buf[200];
    standing(NX_STANDING_PROBLEM, "", nextendo_error_text(e, retry_s, buf, sizeof buf));
}

// ---- the session the game asks for --------------------------------------------------------------------------------
static void refuse(NxSession *out, NxState state, const char *reason, const char *message) {
    memset(out, 0, sizeof *out);
    out->state = state;
    snprintf(out->reason, sizeof out->reason, "%s", reason);
    snprintf(out->message, sizeof out->message, "%s", message);
}

void nextendo_auth_session(NxSession *out) {
    memset(out, 0, sizeof *out);
    out->state = NX_UNAVAILABLE;
    for (int i = 0; i < 40; i++) {   // the service reads the settings when it starts: a moment at most
        plat_lock_shared(&g_vlock);
        int loaded = g_view.loaded;
        plat_unlock_shared(&g_vlock);
        if (loaded || !plat_load(&g_on)) break;
        plat_sleep_ms(50);
    }
    plat_lock_shared(&g_vlock);
    int mode = g_view.mode;
    plat_unlock_shared(&g_vlock);
    if (!mode) {
        refuse(out, NX_REFUSED, "unlinked", nextendo_refusal_text("unlinked"));
        return;
    }
    Scratch *s = scratch_new();
    if (!s) return;
    char why[200] = "", reason[24] = "", told[24] = "";
    int retry = 0;
    plat_lock(&g_gate);
    g_fg_ms = GAME_TIMEOUT_MS;   // the game's thread waits here: as long as it waited for the launcher, per answer
    NxError e = online_locked(s, 0, &retry);
    // Once this game is online with the account, "online somewhere else" is the game itself asking again.
    if (e == NXE_OK && !A.allow && !(A.served && !strcmp(A.reason, "elsewhere"))) {
        memcpy(reason, A.reason, sizeof reason);
        e = NXE_REFUSED;
    }
    if (e == NXE_OK) e = grant_locked(s, &retry);
    if (e == NXE_OK && !A.asked_who && !(A.own_pid == A.grant.user.pid && A.own_account[0])) {
        // The account's id on the game's servers came neither with the game token nor (this process never asked)
        // with who the account is: asked once. Without it the hook derives one from the pid, as before.
        NxUser who;
        A.asked_who = 1;
        if (with_access(s, "GET", "/api/oauth/userinfo", NULL) == NXE_OK && nextendo_parse_user(s->body, &who)) keep_account(&who);
    }
    if (e == NXE_OK) e = network_locked(s, !A.served, 1);
    if (e == NXE_OK && !A.ca_written) e = NXE_UNREACHABLE;
    if (e == NXE_OK) {
        out->state = NX_READY;
        memcpy(out->token, A.grant.token, sizeof out->token);
        out->expires_at = (uint64_t)A.grant_expires_unix_ms;
        out->pid = (uint64_t)A.grant.user.pid;
        snprintf(out->username, sizeof out->username, "%s", A.grant.user.username);
        snprintf(out->friend_code, sizeof out->friend_code, "%s", A.grant.user.friend_code);
        snprintf(out->server_host, sizeof out->server_host, "%s", A.server_host);
        snprintf(out->nat_host, sizeof out->nat_host, "%s", A.nat_host);
        snprintf(out->ca_file, sizeof out->ca_file, "%s", kCaFile);
        // the account's id on the game's servers, only when it was told (else the hook derives one from the pid)
        if (A.own_pid == A.grant.user.pid && A.own_account[0]) out->account_id = strtoull(A.own_account, NULL, 16);
        A.served = 1;
        A.toasted[0] = 0;
    } else {
        if (e == NXE_SIGNED_OUT) snprintf(reason, sizeof reason, "unlinked");
        if (e == NXE_SCOPE) snprintf(reason, sizeof reason, "scope");
        if (reason[0] && strcmp(A.toasted, reason)) {   // said once per reason (the game asks again and again)
            memcpy(A.toasted, reason, sizeof reason);
            memcpy(told, reason, sizeof reason);
        }
    }
    g_fg_ms = FG_TIMEOUT_MS;
    plat_unlock(&g_gate);
    scratch_free(s);
    if (e == NXE_OK) {
        standing(NX_STANDING_ALLOWED, "", "");
        nextendo_service_wake();   // the presence: playing
        return;
    }
    if (e == NXE_REFUSED) {
        snprintf(why, sizeof why, "%s", nextendo_refusal_text(reason));
        standing(NX_STANDING_REFUSED, reason, why);
    } else {
        char buf[200];
        snprintf(why, sizeof why, "%s", nextendo_error_text(e, retry, buf, sizeof buf));
        standing(NX_STANDING_PROBLEM, "", why);
    }
    if (told[0]) {
        online_core_log("nextendo: the game stays offline (%s)", told);
        nextendo_notice(1, "nx-session", "Nextendo Network", why);
    }
    refuse(out, reason[0] ? NX_REFUSED : NX_UNAVAILABLE, reason, why);
}

// ---- the sign-in: the browser's answer on 127.0.0.1 ---------------------------------------------------------------
typedef struct {
    PlatSock sock;
    uint64_t until;
    int have;
    char head[HEAD_MAX];
} Client;

// The page the player sees in the browser once it came back: two lines, no script, nothing from the request.
static void answer(PlatSock sock, int status, const char *title, const char *text) {
    char page[900] = "", all[1300];
    if (title)
        snprintf(page, sizeof page,
                 "<!doctype html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,"
                 "initial-scale=1\"><title>MKWMP</title></head><body style=\"font-family:system-ui,sans-serif;text-align:center;"
                 "margin-top:18vh\"><h1>%s</h1><p>%s</p></body></html>",
                 title, text);
    const char *reason = status == 200 ? "OK" : status == 400 ? "Bad Request" : status == 404 ? "Not Found" : status == 405 ? "Method Not Allowed" : "Error";
    int n = snprintf(all, sizeof all,
                     "HTTP/1.1 %d %s\r\ncontent-type: text/html; charset=utf-8\r\ncontent-length: %u\r\ncache-control: no-store\r\n"
                     "referrer-policy: no-referrer\r\nconnection: close\r\n\r\n%s",
                     status, reason, (unsigned)strlen(page), page);
    for (int sent = 0; sent < n;) {
        int k = (int)send(sock, all + sent, n - sent, 0);
        if (k <= 0) break;   // the tab was closed before its page arrived: the answer itself is here
        sent += k;
    }
}

// One request whose head is whole. The answer of the sign-in, or NX_CB_IGNORED (answered 4xx: the wait goes on).
static NxCallback serve(Client *c, const char *state, char *value, size_t cap) {
    static const char kDone[] = "You are signed in", kDoneText[] = "You can close this tab and go back to the game.";
    static const char kFailed[] = "The sign-in did not work", kFailedText[] = "Go back to the game and try again.";
    char *sp1 = strchr(c->head, ' '), *sp2 = sp1 ? strchr(sp1 + 1, ' ') : NULL, *eol = strstr(c->head, "\r\n");
    if (!sp1 || !sp2 || !eol || sp2 > eol) {
        answer(c->sock, 400, NULL, NULL);
        return NX_CB_IGNORED;
    }
    if ((size_t)(sp1 - c->head) != 3 || memcmp(c->head, "GET", 3)) {
        answer(c->sock, 405, NULL, NULL);
        return NX_CB_IGNORED;
    }
    *sp2 = 0;
    const char *target = sp1 + 1;
    NxCallback kind = nextendo_callback_parse(target, state, value, cap);
    size_t n = sizeof NX_CALLBACK_PATH - 1;
    int on_path = !strncmp(target, NX_CALLBACK_PATH, n) && (!target[n] || target[n] == '?');
    if (kind == NX_CB_CODE) answer(c->sock, 200, kDone, kDoneText);
    else if (kind == NX_CB_DENIED) answer(c->sock, 200, kFailed, kFailedText);
    else if (on_path) answer(c->sock, 400, kFailed, kFailedText);
    else answer(c->sock, 404, NULL, NULL);
    return kind;
}

static void client_close(Client *c) {
    if (c->sock == PLAT_NO_SOCK) return;
    plat_sock_shutdown(c->sock);
    plat_sock_close(c->sock);
    nx_wipe(c->head, sizeof c->head);   // a code was in it
    c->sock = PLAT_NO_SOCK, c->have = 0;
}

static int cancelled(void) {
    plat_lock(&g_vlock);
    int stop = g_cmd.cancel;
    plat_unlock(&g_vlock);
    return stop || plat_load(&g_quit);
}

enum { CB_WAIT_CODE, CB_WAIT_DENIED, CB_WAIT_TIMEOUT, CB_WAIT_CANCELLED };

// The socket error number, for the log (what each step of the browser's answer met: never the request itself)
static int sock_errno(void) {
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

// Waits for the browser's answer to this sign-in on the listener. Each connection on its own: a browser that opens
// one and says nothing on it does not hold up the answer.
static int wait_callback(PlatSock listener, const char *state, char *code, size_t cap) {
    Client *clients = calloc(CLIENTS, sizeof(Client));
    if (!clients) return CB_WAIT_TIMEOUT;
    for (int i = 0; i < CLIENTS; i++) clients[i].sock = PLAT_NO_SOCK;
    uint64_t until = plat_ms() + LINK_PATIENCE_MS;
    int result = CB_WAIT_TIMEOUT, poll_said = 0;
    for (int done = 0; !done;) {
        if (cancelled()) {
            result = CB_WAIT_CANCELLED;
            break;
        }
        uint64_t now = plat_ms();
        if (now >= until) break;
        PlatPollFd fds[1 + CLIENTS];
        int map[1 + CLIENTS], n = 0;
        fds[n].fd = listener, fds[n].events = PLAT_POLLIN, fds[n].revents = 0, map[n++] = -1;
        for (int i = 0; i < CLIENTS; i++) {
            if (clients[i].sock == PLAT_NO_SOCK) continue;
            if (now >= clients[i].until) {   // said nothing for five seconds
                online_core_log("nextendo: a browser connection said nothing for %d ms (%d bytes): closed", CLIENT_IDLE_MS,
                                clients[i].have);
                client_close(&clients[i]);
                continue;
            }
            fds[n].fd = clients[i].sock, fds[n].events = PLAT_POLLIN, fds[n].revents = 0, map[n++] = i;
        }
        int ready = plat_poll(fds, n, 100);
        if (ready < 0 && poll_said++ < 3) online_core_log("nextendo: waiting for the browser: poll failed (error %d)", sock_errno());
        if (ready <= 0) continue;
        for (int f = 0; f < n && !done; f++) {
            if (!fds[f].revents) continue;
            if (map[f] < 0) {
                PlatSock s = accept(listener, NULL, NULL);
                if (s == PLAT_NO_SOCK) {
                    online_core_log("nextendo: the browser's connection could not be taken (error %d, events 0x%x)", sock_errno(),
                                    (unsigned)fds[f].revents);
                    continue;
                }
                int slot = -1;
                for (int i = 0; i < CLIENTS && slot < 0; i++)
                    if (clients[i].sock == PLAT_NO_SOCK) slot = i;
                if (slot < 0) {   // four wait already: this one tries again
                    online_core_log("nextendo: a browser connection turned away: %d already wait", CLIENTS);
                    plat_sock_close(s);
                    continue;
                }
                // poll says when it has bytes, so a socket left blocking is read only when it will not wait
                if (plat_sock_nonblock(s)) online_core_log("nextendo: a browser connection stays blocking (error %d)", sock_errno());
                online_core_log("nextendo: the browser connected (slot %d)", slot);
                clients[slot].sock = s, clients[slot].have = 0, clients[slot].until = now + CLIENT_IDLE_MS;
                continue;
            }
            Client *c = &clients[map[f]];
            int k = (int)recv(c->sock, c->head + c->have, HEAD_MAX - 1 - c->have, 0);
            if (k <= 0) {
                if (k < 0 && plat_net_error() == PLAT_NET_WOULDBLOCK) continue;
                online_core_log("nextendo: a browser connection ended before its request was whole (%s, error %d, %d bytes, events 0x%x)",
                                k ? "read failed" : "closed", k ? sock_errno() : 0, c->have, (unsigned)fds[f].revents);
                client_close(c);
                continue;
            }
            c->have += k;
            c->head[c->have] = 0;
            if (!strstr(c->head, "\r\n\r\n")) {
                if (c->have >= HEAD_MAX - 1) answer(c->sock, 431, NULL, NULL), client_close(c);
                continue;
            }
            NxCallback kind = serve(c, state, code, cap);
            online_core_log("nextendo: the browser's request answered (%s)", kind == NX_CB_CODE ? "the sign-in's answer"
                                                                             : kind == NX_CB_DENIED ? "the sign-in refused"
                                                                                                    : "not the sign-in's answer");
            client_close(c);
            if (kind == NX_CB_CODE) result = CB_WAIT_CODE, done = 1;
            else if (kind == NX_CB_DENIED) result = CB_WAIT_DENIED, done = 1;
        }
    }
    for (int i = 0; i < CLIENTS; i++) client_close(&clients[i]);
    free(clients);
    return result;
}

#if NX_LAN_SIGN_IN
// This device's IPv4 address on its network: the first interface that is up, not the loopback, a private range first
// (the home network the phone is on). 1 when there is one.
static int lan_ipv4(char out[16]) {
    struct ifaddrs *all = NULL;
    if (getifaddrs(&all) || !all) return 0;
    uint32_t best = 0;
    int best_rank = 0;
    for (struct ifaddrs *i = all; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK))
            continue;
        uint32_t a = ntohl(((const struct sockaddr_in *)(const void *)i->ifa_addr)->sin_addr.s_addr);
        if (!a || (a >> 24) == 127 || (a >> 16) == 0xa9fe) continue;   // none, loopback, link-local
        int rank = (a >> 24) == 10 || (a >> 20) == 0xac1 || (a >> 16) == 0xc0a8 ? 2 : 1;   // 10/8, 172.16/12, 192.168/16
        if (rank > best_rank) best = a, best_rank = rank;
    }
    freeifaddrs(all);
    if (!best) return 0;
    snprintf(out, 16, "%u.%u.%u.%u", best >> 24, best >> 16 & 255, best >> 8 & 255, best & 255);
    return 1;
}
#endif

// any: every interface (a LAN sign-in: the answer may come from a phone), else the loopback address only.
static PlatSock listen_on(int *port, int any) {
    plat_net_init();
    PlatSock s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == PLAT_NO_SOCK) return s;
#ifdef _WIN32
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&one, sizeof one);
#endif
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    // the loopback address only (nothing outside this device reaches it), or every interface for a LAN sign-in: open
    // for that sign-in alone, and only an answer that carries its state counts (nextendo_callback_parse)
    sa.sin_addr.s_addr = htonl(any ? INADDR_ANY : INADDR_LOOPBACK);
    plat_socklen_t len = sizeof sa;
    if (bind(s, (struct sockaddr *)&sa, sizeof sa) || listen(s, CLIENTS) || getsockname(s, (struct sockaddr *)&sa, &len)) {
        plat_sock_close(s);
        return PLAT_NO_SOCK;
    }
    *port = ntohs(sa.sin_port);
    return s;
}

static void do_check(void);

static void do_sign_in(void) {
    int port = 0;
    char verifier[NX_PKCE_VERIFIER], challenge[NX_PKCE_CHALLENGE], state[NX_PKCE_STATE], redirect[64], url[sizeof g_view.link_url];
    char lan[16] = "";
#if NX_LAN_SIGN_IN
    if (!lan_ipv4(lan)) online_core_log("nextendo: no network address found: the sign-in's answer stays on 127.0.0.1");
#endif
    PlatSock listener = listen_on(&port, lan[0] != 0);
    if (listener == PLAT_NO_SOCK) {
        online_core_log("nextendo: no port for the sign-in's answer");
        note(TR("nx_auth.the_sign_in_could_not_start_on", "Linking could not start on this device."), 1);
        return;
    }
    if (!nx_pkce_verifier(verifier) || !nx_pkce_state(state) || !(lan[0] ? nextendo_redirect_uri_at(redirect, sizeof redirect, lan, port)
                                                                     : nextendo_redirect_uri(redirect, sizeof redirect, port))) {
        plat_sock_close(listener);
        online_core_log("nextendo: the system gave no random bytes: no sign-in");
        note(TR("nx_auth.the_sign_in_could_not_start_on", "Linking could not start on this device."), 1);
        return;
    }
    nx_pkce_challenge(verifier, challenge);
    if (!nextendo_authorize_url(url, sizeof url, nextendo_origin(), redirect, challenge, state)) {
        plat_sock_close(listener);
        return;
    }
    int was_linked = self_pid() != 0;
    VIEW(v->linking = 1, v->browser_opened = 0, v->lan = lan[0] != 0, memcpy(v->link_url, url, sizeof url), v->note[0] = 0,
         v->note_error = 0);
    if (lan[0]) online_core_log("nextendo: the sign-in's answer on the network, port %d (this device's browser or a phone)", port);
    else online_core_log("nextendo: the sign-in's answer on 127.0.0.1, port %d", port);
    int opened = g_browser ? g_browser(url) : plat_open_url(url);
    VIEW(v->browser_opened = opened);
    if (!opened) online_core_log("nextendo: no browser could be opened here: the address is shown to open by hand");

    Scratch *s = scratch_new();
    char *code = malloc(HEAD_MAX);
    const char *text = TR("nx_auth.the_sign_in_could_not_start_on", "Linking could not start on this device.");
    int error = 1, linked = 0;
    int got = s && code ? wait_callback(listener, state, code, HEAD_MAX) : CB_WAIT_TIMEOUT;
    plat_sock_close(listener);
    online_core_log("nextendo: the wait for the browser ended: %s", got == CB_WAIT_CODE ? "the answer came" : got == CB_WAIT_DENIED ? "refused"
                                                                   : got == CB_WAIT_CANCELLED ? "cancelled" : "nothing in time");
    char buf[200];
    if (got == CB_WAIT_TIMEOUT) text = TR("nx_auth.nothing_came_back_from_the_browser", "Nothing came back from the browser in time. Try again.");
    else if (got == CB_WAIT_CANCELLED) text = TR("nx_auth.sign_in_cancelled", "Linking cancelled."), error = 0;
    else if (got == CB_WAIT_DENIED) text = TR("nx_auth.the_sign_in_was_not_allowed_on", "Linking was not allowed on nextendo.network.");
    else {
        const char *pairs[] = {"grant_type", "authorization_code", "code", code, "redirect_uri", redirect,
                               "client_id", NX_CLIENT_ID, "code_verifier", verifier};
        NxError e = nextendo_form_encode(s->form, sizeof s->form, pairs, 5) ? token_call(s, NULL, FG_TIMEOUT_MS) : NXE_BAD;
        NxUser user = {0};
        if (e == NXE_OK) {
            e = http("GET", "/api/oauth/userinfo", s->tokens.access, 1, NULL, NULL, s->body, sizeof s->body, FG_TIMEOUT_MS, NULL, NULL);
            if (e == NXE_OK && !nextendo_parse_user(s->body, &user)) e = NXE_BAD;
        }
        if (e == NXE_OK) {
            int crashed = 0;
            plat_lock(&g_gate);
            drop();   // whoever was signed in before
            int kept = keep(&s->tokens, user.pid, &crashed);
            keep_account(&user);
            plat_unlock(&g_gate);
            // A first sign-in is the choice of Nextendo Network; signing in again keeps the choice.
            follow_account(&user, !was_linked);
            online_core_log("nextendo: account linked; the link stays on this device");   // never who: logs go into reports
            linked = 1;
            if (kept) snprintf(buf, sizeof buf, TR("nx_auth.signed_in_as", "Signed in as %s."), user.username), text = buf, error = 0;
            else text = TR("nx_auth.signed_in_but_the_sign_in_could", "Linked, but the link could not be kept on this device: it lasts until the game closes.");
        } else {
            text = e == NXE_SIGNED_OUT ? TR("nx_auth.nextendo_network_did_not_accept", "Nextendo Network did not accept the link. Try again.")
                                       : nextendo_error_text(e, 0, buf, sizeof buf);
        }
    }
    nx_wipe(verifier, sizeof verifier);
    if (code) nx_wipe(code, HEAD_MAX);
    free(code);
    scratch_free(s);
    VIEW(v->linking = 0, v->link_url[0] = 0, snprintf(v->note, sizeof v->note, "%s", text), v->note_error = error,
         v->standing = linked ? NX_STANDING_NONE : v->standing);
    if (linked) {
        nx_friends_reset();   // another account, perhaps
        do_check();
    }
}

static void do_sign_out(void) {
    int64_t pid = self_pid();
    if (!pid) return;
    // Friends see the player offline first (it takes the sign-in), then the account is forgotten here (the choice of
    // network stays), then revoked there when it can be reached.
    nx_friends_goodbye();
    Scratch *s = scratch_new();
    char refresh[NX_REFRESH_MAX] = "";
    plat_lock(&g_gate);
    if (A.refresh[0]) memcpy(refresh, A.refresh, sizeof refresh);
    else vault_load(pid, refresh);
    drop();
    A.served = 0;
    vault_clear(pid);
    plat_unlock(&g_gate);
    online_core_setting_set("nx_pid", "");
    online_core_setting_set("nx_username", "");
    online_core_setting_set("nx_friend_code", "");
    VIEW(v->linked = 0, v->pid = 0, v->username[0] = 0, v->friend_code[0] = 0, v->standing = NX_STANDING_NONE,
         v->standing_text[0] = 0, v->standing_reason[0] = 0, snprintf(v->note, sizeof v->note, "%s", TR("nx_auth.signed_out", "Unlinked.")), v->note_error = 0);
    nx_friends_reset();
    nx_avatars_clear();   // no picture of anyone the account knew stays on this device
    online_core_log("nextendo: account unlinked");
    if (s && refresh[0]) {
        const char *pairs[] = {"token", refresh};
        NxError e = NXE_BAD;
        if (nextendo_form_encode(s->form, sizeof s->form, pairs, 1))
            e = http("POST", "/api/oauth/revoke", NULL, 0, s->form, "application/x-www-form-urlencoded", s->body, sizeof s->body,
                     BG_TIMEOUT_MS, NULL, NULL);
        if (e != NXE_OK) online_core_log("nextendo: the sign-in could not be revoked there now (forgotten on this device)");
    }
    nx_wipe(refresh, sizeof refresh);
    scratch_free(s);
}

// Who the account is, as the network says now, and (while PLAY goes there) whether it may go online.
static void do_check(void) {
    if (!self_pid()) return;
    VIEW(v->checking = 1);
    Scratch *s = scratch_new();
    if (!s) {
        VIEW(v->checking = 0);
        return;
    }
    int retry = 0, allow = 1;
    char reason[24] = "";
    NxUser user = {0};
    plat_lock(&g_gate);
    NxError e = with_access(s, "GET", "/api/oauth/userinfo", &retry);
    if (e == NXE_OK && !nextendo_parse_user(s->body, &user)) e = NXE_BAD;
    if (e == NXE_OK) keep_account(&user);
    plat_unlock(&g_gate);
    if (e == NXE_OK) {
        NxView now;
        nextendo_view(&now);
        // the same account under a new name or friend code; another account's tokens are not this profile's
        if (now.linked && user.pid == now.pid && (strcmp(now.username, user.username) || strcmp(now.friend_code, user.friend_code)))
            follow_account(&user, 0);
        if (now.mode) {   // asked with a game token: only while PLAY goes there
            plat_lock(&g_gate);
            e = online_locked(s, 0, &retry);
            if (e == NXE_OK) allow = A.allow, memcpy(reason, A.reason, sizeof reason);
            plat_unlock(&g_gate);
        }
    }
    scratch_free(s);
    if (e != NXE_OK) problem(e, retry);
    else if (!allow) standing(NX_STANDING_REFUSED, reason, nextendo_refusal_text(reason));
    else standing(NX_STANDING_ALLOWED, "", "");
}

// ---- what the player asks for -------------------------------------------------------------------------------------
void nextendo_service_wake(void) {
    if (g_wake) plat_event_set(g_wake);
}

int nextendo_sign_in(void) {
    plat_lock(&g_vlock);
    int ok = plat_load(&g_on) && !online_core_setup_locked() && !g_view.linking && !g_cmd.sign_in;
    if (ok) g_cmd.sign_in = 1, g_cmd.cancel = 0;
    plat_unlock(&g_vlock);
    if (ok) nextendo_service_wake();
    return ok;
}

void nextendo_sign_in_cancel(void) {
    plat_lock(&g_vlock);
    if (g_view.linking || g_cmd.sign_in) g_cmd.cancel = 1;
    plat_unlock(&g_vlock);
}

int nextendo_sign_out(void) {
    plat_lock(&g_vlock);
    int ok = plat_load(&g_on) && !online_core_setup_locked() && g_view.linked;
    if (ok) g_cmd.sign_out = 1, g_cmd.cancel = 1;
    plat_unlock(&g_vlock);
    if (ok) nextendo_service_wake();
    return ok;
}

int nextendo_set_play_on(int network) {
    plat_lock(&g_vlock);
    int ok = plat_load(&g_on) && !online_core_setup_locked() && (network == NX_PLAY_NEXTENDO || network == NX_PLAY_MKWMP);
    if (ok) g_cmd.play_on = network;
    plat_unlock(&g_vlock);
    if (ok) nextendo_service_wake();
    return ok;
}

void nextendo_set_show_online(int on) {
    plat_lock(&g_vlock);
    g_cmd.show = on != 0;
    plat_unlock(&g_vlock);
    nextendo_service_wake();
}

int nextendo_check(void) {
    plat_lock(&g_vlock);
    int ok = plat_load(&g_on) && g_view.linked && !g_view.checking;
    if (ok) g_cmd.check = 1;
    plat_unlock(&g_vlock);
    if (ok) nextendo_service_wake();
    return ok;
}

int nextendo_open_register(void) {
    char url[240];
    snprintf(url, sizeof url, "%s" NX_REGISTER_PATH, nextendo_origin());
    return g_browser ? g_browser(url) : plat_open_url(url);
}

// ---- the service's thread -----------------------------------------------------------------------------------------
static void service(void *arg) {
    (void)arg;
    load_link();
    int first = 1;
    while (!plat_load(&g_quit)) {
        if (plat_load(&g_hold)) {   // a test wants the tokens to itself
            plat_store(&g_held, 1);
            plat_event_wait(g_wake, 20);
            continue;
        }
        plat_store(&g_held, 0);
        plat_lock(&g_vlock);
        typeof(g_cmd) cmd = g_cmd;
        g_cmd.sign_in = g_cmd.sign_out = g_cmd.check = 0;
        g_cmd.play_on = g_cmd.show = -1;
        g_cmd.cancel = 0;   // it was for the sign-in that just ended, or for one taken here and not started
        plat_unlock(&g_vlock);

        if (cmd.sign_out) do_sign_out();
        if (cmd.sign_in && !cmd.sign_out && !cmd.cancel) do_sign_in();
        if (cmd.play_on >= 0) {
            online_core_setting_set("play_on", cmd.play_on == NX_PLAY_NEXTENDO ? "nextendo" : "mkwmp");
            VIEW(v->play_on = cmd.play_on, v->note[0] = 0, v->standing = NX_STANDING_NONE);
            online_core_log(cmd.play_on == NX_PLAY_NEXTENDO ? "online: Nextendo Network (no MKWMP server is contacted)" : "online: MKWMP servers");
            if (cmd.play_on == NX_PLAY_NEXTENDO) cmd.check = 1;
        }
        if (cmd.show >= 0) {
            online_core_setting_set("nx_show_online", cmd.show ? "1" : "0");
            VIEW(v->show_online = cmd.show);
        }
        NxView now;
        nextendo_view(&now);
        // In the start screen the account is looked at once per start, and when the player asks; the game asks for
        // its session itself.
        if (cmd.check || (first && now.mode && !now.in_game)) do_check();
        first = 0;
        if (plat_load(&g_quit)) break;
        nextendo_view(&now);
        uint32_t wait = nx_friends_service(plat_ms(), &now, nextendo_served());
        if (now.mode && nx_avatars_service()) wait = 250;   // the pause between two pictures
        if (wait > 1000) wait = 1000;
        plat_event_wait(g_wake, wait ? wait : 1);
    }
    // The game ends: friends see the player offline at once when that can be said in time. The start screen says
    // nothing: the game's process is next, and a presence lapses by itself after 90 s.
    NxView last;
    nextendo_view(&last);
    if (last.in_game && last.mode) nx_friends_goodbye();
    plat_add(&g_threads, -1);
}

int nextendo_service_threads(void) { return (int)plat_load(&g_threads); }

void nextendo_service_stop(void) {
    plat_lock(&g_life);
    if (plat_load(&g_on)) {
        plat_store(&g_quit, 1);
        plat_event_set(g_wake);
        plat_thread_join(g_thread);
        g_thread = NULL;
        plat_store(&g_on, 0);
        // nothing of the account stays in memory: the next start (and the other process meanwhile) reads the file
        plat_lock(&g_gate);
        drop();
        plat_unlock(&g_gate);
        nx_friends_reset();
        plat_lock(&g_vlock);
        memset(&g_cmd, 0, sizeof g_cmd);
        g_cmd.play_on = g_cmd.show = -1;
        uint32_t rev = g_view.rev;
        memset(&g_view, 0, sizeof g_view);
        g_view.rev = rev + 1;
        plat_unlock(&g_vlock);
    }
    plat_unlock(&g_life);
}

int nextendo_service_start(void) {
    plat_lock(&g_life);
    int on = plat_load(&g_on);
    if (!on && online_core_running() && online_core_on_stop(nextendo_service_stop)) {
        if (!g_wake) g_wake = plat_event_new(0);
        if (g_wake) {
            plat_store(&g_quit, 0);
            plat_store(&g_on, 1);
            plat_inc(&g_threads);
            g_thread = plat_thread_new(service, NULL);
            if (g_thread) on = 1;
            else {
                plat_add(&g_threads, -1);
                plat_store(&g_on, 0);
            }
        }
    }
    plat_unlock(&g_life);
    return on;
}
