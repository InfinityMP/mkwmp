// The current lobby: see lobby.h. A port of the launcher's CurrentLobby (Mkwmp.Core/Lobby.cs).
#include "lobby.h"

#include "../plat.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// What one online session knows of an id: its handle, its names and flags (m.name and m.local are a roster's).
typedef struct Known {
    LobbyMember m;
    char keys[LOBBY_FLAGS_MAX][LOBBY_KEY_CAP + 12];   // "race|rule|level" of every flag taken
} Known;

static PlatLock g_lock = PLAT_LOCK_INIT;
static Known *g_known[LOBBY_PLAYERS_MAX];
static int g_nknown, g_next_id, g_open, g_nextendo;
static char g_server[LOBBY_SERVER_CAP];
static LobbyView g_view, g_next;
static int64_t (*g_clock)(void);

// ---- time
static int64_t system_ms(void) {
    int64_t t[2];
    plat_realtime(t);
    return t[0] * 1000 + t[1] / 1000000;
}
void lobby_set_clock(int64_t (*now_ms)(void)) { g_clock = now_ms; }
int64_t lobby_now_ms(void) {
    int64_t (*clock)(void) = g_clock;
    return clock ? clock() : system_ms();
}

static int64_t days_from_civil(int64_t y, int m, int d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static void civil(int64_t ms, int *y, int *mo, int *d, int *h, int *mi, int *s, int *milli) {
    int64_t days = ms / 86400000, rest = ms % 86400000;
    if (rest < 0) rest += 86400000, days--;
    int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *mo = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400 + (*mo <= 2));
    *h = (int)(rest / 3600000), *mi = (int)(rest / 60000 % 60), *s = (int)(rest / 1000 % 60), *milli = (int)(rest % 1000);
}

void lobby_time_text(int64_t ms, char out[28]) {
    int y, mo, d, h, mi, s, milli;
    civil(ms, &y, &mo, &d, &h, &mi, &s, &milli);
    snprintf(out, 28, "%04d-%02d-%02d %02d:%02d:%02d UTC", y % 10000, mo, d, h, mi, s);
}

void lobby_time_iso(int64_t ms, char out[28]) {
    int y, mo, d, h, mi, s, milli;
    civil(ms, &y, &mo, &d, &h, &mi, &s, &milli);
    snprintf(out, 28, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", y % 10000, mo, d, h, mi, s, milli);
}

static int digits(const char **p, int n, int *out) {
    int v = 0;
    for (int i = 0; i < n; i++) {
        if ((*p)[i] < '0' || (*p)[i] > '9') return 0;
        v = v * 10 + ((*p)[i] - '0');
    }
    *p += n, *out = v;
    return 1;
}

int lobby_time_parse(const char *text, int64_t *ms) {
    static const int kDays[12] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int y, mo, d, h, mi, s = 0, milli = 0, oh = 0, om = 0, sign = 0;
    const char *p = text;
    if (!p) return 0;
    while (*p == ' ') p++;
    if (!digits(&p, 4, &y) || *p++ != '-' || !digits(&p, 2, &mo) || *p++ != '-' || !digits(&p, 2, &d)) return 0;
    if (*p != 'T' && *p != 't' && *p != ' ') return 0;
    p++;
    if (!digits(&p, 2, &h) || *p++ != ':' || !digits(&p, 2, &mi)) return 0;
    if (*p == ':') {
        p++;
        if (!digits(&p, 2, &s)) return 0;
        if (*p == '.' || *p == ',') {
            int scale = 100, any = 0;
            for (p++; *p >= '0' && *p <= '9'; p++, any = 1) {
                milli += (*p - '0') * scale;
                scale /= 10;
            }
            if (!any) return 0;
        }
    }
    while (*p == ' ') p++;
    if (*p == 'Z' || *p == 'z') p++;
    else if (*p == '+' || *p == '-') {
        sign = *p++ == '-' ? -1 : 1;
        if (!digits(&p, 2, &oh)) return 0;
        if (*p == ':') p++;
        if (*p && !digits(&p, 2, &om)) return 0;
    }
    while (*p == ' ') p++;
    if (*p) return 0;
    int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    if (y < 1 || mo < 1 || mo > 12 || d < 1 || d > kDays[mo - 1] || (mo == 2 && d == 29 && !leap) || h > 23 || mi > 59 ||
        s > 59 || oh > 14 || om > 59)
        return 0;
    *ms = (days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s - sign * (oh * 3600 + om * 60)) * 1000 + milli;
    return 1;
}

// ---- text
// One character of UTF-8 at s: its length and code point; 0 when the bytes there are not one (overlong forms, halves
// of a pair and what is past U+10FFFF included).
static int u8_next(const unsigned char *s, uint32_t *cp) {
    if (s[0] < 0x80) return *cp = s[0], 1;
    int n = (s[0] & 0xe0) == 0xc0 ? 2 : (s[0] & 0xf0) == 0xe0 ? 3 : (s[0] & 0xf8) == 0xf0 ? 4 : 0;
    if (!n) return 0;
    uint32_t c = s[0] & (0xff >> (n + 1));
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xc0) != 0x80) return 0;
        c = c << 6 | (s[i] & 0x3f);
    }
    static const uint32_t kMin[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (c < kMin[n] || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) return 0;
    return *cp = c, n;
}

static int is_control(uint32_t c) { return c < 0x20 || (c >= 0x7f && c < 0xa0); }
static int is_blank(uint32_t c) {
    return c == 0x20 || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) || c == 0x202f || c == 0x205f || c == 0x3000;
}
static int not_shown(uint32_t c) {
    return is_control(c) || c == 0x2028 || c == 0x2029 || (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069) ||
           c == 0xfffd || c == 0xfeff;
}

size_t lobby_shown(const char *text, char *out, size_t cap) {
    size_t k = 0, keep = 0;
    if (!cap) return 0;
    for (const unsigned char *p = (const unsigned char *)(text ? text : ""); *p;) {
        uint32_t c;
        int n = u8_next(p, &c);
        if (!n) {   // not UTF-8: one '?' a byte, as the roster's own escape wrote it for the launcher
            p++;
            if (k + 1 >= cap) break;
            out[k++] = '?', keep = k;
            continue;
        }
        if (not_shown(c)) { p += n; continue; }
        if (k + (size_t)n >= cap) break;
        if (is_blank(c) && !k) { p += n; continue; }   // none at the start
        memcpy(out + k, p, (size_t)n);
        k += (size_t)n, p += n;
        if (!is_blank(c)) keep = k;                     // none at the end
    }
    out[keep] = 0;
    return keep;
}

int lobby_uid_ok(const char *uid) {
    if (!uid || !uid[0]) return 0;
    int seen = 0;
    const unsigned char *p = (const unsigned char *)uid;
    for (; *p;) {
        uint32_t c;
        int n = u8_next(p, &c);
        if (!n || is_control(c)) return 0;
        seen |= !is_blank(c) && c != 0x2028 && c != 0x2029;
        p += n;
    }
    return seen && (size_t)(p - (const unsigned char *)uid) < LOBBY_UID_CAP;
}

int lobby_ci_equal(const char *a, const char *b) {
    for (;; a++, b++) {
        int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : (unsigned char)*a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : (unsigned char)*b;
        if (x != y) return 0;
        if (!x) return 1;
    }
}

size_t lobby_cut_chars(char *out, int max_chars) {
    size_t k = 0;
    for (int chars = 0; out[k]; chars++) {
        uint32_t c;
        int n = u8_next((const unsigned char *)out + k, &c);
        if (chars >= max_chars || !n) break;   // also where a cut left half a character
        k += (size_t)n;
    }
    out[k] = 0;
    return k;
}

typedef struct Txt { char *p; size_t cap, len; } Txt;
static void txt(Txt *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void txt(Txt *t, const char *fmt, ...) {
    if (t->len + 1 >= t->cap) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(t->p + t->len, t->cap - t->len, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    t->len = (size_t)n >= t->cap - t->len ? t->cap - 1 : t->len + (size_t)n;
}
// Cut at cap: never half a character.
static size_t txt_end(Txt *t) {
    if (!t->cap) return 0;
    t->p[t->len] = 0;
    return lobby_cut_chars(t->p, 0x7fffffff);
}

// ---- members
int lobby_flagged(const LobbyMember *m) {
    for (int i = 0; i < m->n_flags; i++)
        if (m->flags[i].high) return 1;
    return 0;
}

int lobby_flags_shown(const LobbyMember *m, int debug) {
    int n = 0;
    for (int i = 0; i < m->n_flags; i++) n += m->flags[i].high || debug;
    return n;
}

// Only what is there: the names and the flags in use.
static void member_copy(LobbyMember *to, const LobbyMember *from) {
    memcpy(to, from, offsetof(LobbyMember, names));
    if (to->n_names > 0) memcpy(to->names, from->names, (size_t)to->n_names * sizeof to->names[0]);
    if (to->n_flags > 0) memcpy(to->flags, from->flags, (size_t)to->n_flags * sizeof to->flags[0]);
}

static void view_copy(LobbyView *to, const LobbyView *from) {
    memcpy(to, from, offsetof(LobbyView, members));
    for (int i = 0; i < from->n; i++) member_copy(&to->members[i], &from->members[i]);
}

static int view_same(const LobbyView *a, const LobbyView *b) {
    if (a->in_lobby != b->in_lobby || a->nextendo != b->nextendo || strcmp(a->server, b->server) || a->n != b->n) return 0;
    for (int i = 0; i < a->n; i++) {
        const LobbyMember *x = &a->members[i], *y = &b->members[i];
        if (strcmp(x->id, y->id) || strcmp(x->name, y->name) || x->local != y->local || x->n_names != y->n_names ||
            x->n_flags != y->n_flags)
            return 0;
    }
    return 1;
}

static Known *known_of(const char *uid) {
    for (int i = 0; i < g_nknown; i++)
        if (!strcmp(g_known[i]->m.uid, uid)) return g_known[i];
    return NULL;
}

// g_lock held.
static int end_core(void) {
    if (!g_open) return 0;
    for (int i = 0; i < g_nknown; i++) free(g_known[i]);
    g_nknown = g_next_id = g_open = 0;
    g_server[0] = 0;
    uint32_t rev = g_view.rev + 1;
    memset(&g_view, 0, offsetof(LobbyView, members));
    g_view.rev = rev;
    return 1;
}

int lobby_end(void) {
    plat_lock(&g_lock);
    int ended = end_core();
    plat_unlock(&g_lock);
    return ended;
}

void lobby_apply(int event, const LobbyRow *rows, int n, int nextendo, const char *server, LobbyOutcome *out) {
    static char uid[LOBBY_UID_CAP + 8];   // g_lock held
    LobbyOutcome o = {0};
    Known *who[LOBBY_MEMBERS_MAX], *loose[LOBBY_MEMBERS_MAX];
    char names[LOBBY_MEMBERS_MAX][LOBBY_NAME_CAP];
    int local[LOBBY_MEMBERS_MAX], count = 0, nloose = 0;
    if (!server) server = "";
    if (n > LOBBY_MEMBERS_MAX) n = LOBBY_MEMBERS_MAX;
    plat_lock(&g_lock);
    if (event == LOBBY_EV_LEFT) {
        o.changed = o.ended = end_core();
        goto done;
    }
    if (g_open && (g_nextendo != (nextendo != 0) || !lobby_ci_equal(g_server, server))) o.ended = end_core();   // another network: another session
    int64_t now = lobby_now_ms();
    for (int r = 0; r < n && rows; r++) {
        // the id as the launcher got it: bytes that are no UTF-8 as '?'; then its rule
        size_t k = 0;
        const unsigned char *p = (const unsigned char *)(rows[r].uid ? rows[r].uid : "");
        while (*p && k + 4 < sizeof uid) {
            uint32_t c;
            int len = u8_next(p, &c);
            if (!len) uid[k++] = '?', p++;
            else memcpy(uid + k, p, (size_t)len), k += (size_t)len, p += len;
        }
        uid[k] = 0;
        if (*p || !lobby_uid_ok(uid)) {
            o.dropped++;
            continue;
        }
        int twice = 0;
        for (int i = 0; i < count; i++) twice |= !strcmp(who[i]->m.uid, uid);
        if (twice) continue;   // said twice: once
        if (!g_open) g_open = 1, g_nextendo = nextendo != 0, snprintf(g_server, sizeof g_server, "%s", server), o.started = 1;
        Known *k_ = known_of(uid);
        if (!k_) {
            k_ = calloc(1, sizeof *k_);
            if (!k_) continue;
            snprintf(k_->m.id, sizeof k_->m.id, "p%d", ++g_next_id);
            memcpy(k_->m.uid, uid, k + 1);
            if (g_nknown < LOBBY_PLAYERS_MAX) g_known[g_nknown++] = k_;
            else loose[nloose++] = k_;   // shown without its older names
        }
        lobby_shown(rows[r].name, names[count], sizeof names[count]);
        const char *name = names[count];
        int seen = 0;
        for (int i = 0; i < k_->m.n_names; i++) seen |= !strcmp(k_->m.names[i].name, name);
        if (name[0] && !seen && k_->m.n_names < LOBBY_NAMES_MAX) {
            if (k_->m.n_names > 0 && !rows[r].local) {   // a name this id did not show before: said at once
                if (o.n_renames < LOBBY_RENAMES_MAX) {
                    snprintf(o.renames[o.n_renames].before, LOBBY_NAME_CAP, "%s", k_->m.names[k_->m.n_names - 1].name);
                    snprintf(o.renames[o.n_renames].now, LOBBY_NAME_CAP, "%s", name);
                }
                o.n_renames++;
            }
            LobbyName *added = &k_->m.names[k_->m.n_names++];
            snprintf(added->name, sizeof added->name, "%s", name);
            added->first = now;
        }
        who[count] = k_, local[count] = rows[r].local != 0;
        count++;
    }
    if (!g_open) {   // nobody with an id: no lobby yet
        o.changed = o.ended;
        goto done;
    }
    g_next.in_lobby = 1, g_next.nextendo = g_nextendo, g_next.n = 0;
    snprintf(g_next.server, sizeof g_next.server, "%s", g_server);
    for (int pass = 1; pass >= 0; pass--)   // this console's player first
        for (int i = 0; i < count; i++) {
            if (local[i] != pass) continue;
            LobbyMember *m = &g_next.members[g_next.n++];
            member_copy(m, &who[i]->m);
            snprintf(m->name, sizeof m->name, "%s", names[i]);
            m->local = local[i];
        }
    o.changed = o.started || o.ended || !view_same(&g_next, &g_view);
    g_next.rev = g_view.rev + (o.changed ? 1 : 0);
    view_copy(&g_view, &g_next);
    o.match = event == LOBBY_EV_MATCH;
    o.members = count;
done:
    plat_unlock(&g_lock);
    for (int i = 0; i < nloose; i++) free(loose[i]);
    if (out) *out = o;
}

uint32_t lobby_rev(void) {
    plat_lock_shared(&g_lock);
    uint32_t rev = g_view.rev;
    plat_unlock_shared(&g_lock);
    return rev;
}

void lobby_view(LobbyView *out) {
    plat_lock_shared(&g_lock);
    view_copy(out, &g_view);
    plat_unlock_shared(&g_lock);
}

int lobby_member(const char *id, LobbyMember *out) {
    int found = 0;
    plat_lock_shared(&g_lock);
    for (int i = 0; i < g_view.n && !found && id; i++)
        if (!strcmp(g_view.members[i].id, id)) {
            if (out) member_copy(out, &g_view.members[i]);
            found = 1;
        }
    plat_unlock_shared(&g_lock);
    return found;
}

int lobby_known(void) {
    plat_lock_shared(&g_lock);
    int n = g_nknown;
    plat_unlock_shared(&g_lock);
    return n;
}

int lobby_flag(const LobbyFlagIn *f, LobbyMember *out) {
    char key[LOBBY_KEY_CAP + 12];
    if (!f || !lobby_uid_ok(f->uid) || !f->rule || !strchr("IST", f->rule[0]) || !f->rule[0] || f->rule[1] < '0' ||
        f->rule[1] > '9' || f->rule[2] || strlen(f->race ? f->race : "") >= LOBBY_KEY_CAP)
        return 0;
    snprintf(key, sizeof key, "%s|%s|%s", f->race ? f->race : "", f->rule, f->high ? "high" : "low");
    int taken = 0;
    plat_lock(&g_lock);
    LobbyMember *m = NULL;
    for (int i = 0; i < g_view.n && g_open; i++)
        if (!strcmp(g_view.members[i].uid, f->uid)) m = &g_view.members[i];
    Known *k = m && !m->local ? known_of(f->uid) : NULL;
    if (k && k->m.n_flags < LOBBY_FLAGS_MAX) {
        int said = 0;
        for (int i = 0; i < k->m.n_flags; i++) said |= !strcmp(k->keys[i], key);
        if (!said) {
            LobbyFlag *flag = &k->m.flags[k->m.n_flags];
            memcpy(k->keys[k->m.n_flags++], key, sizeof key);
            memset(flag, 0, sizeof *flag);
            snprintf(flag->rule, sizeof flag->rule, "%s", f->rule);
            flag->high = f->high != 0, flag->item = f->item, flag->count = f->count, flag->limit = f->limit;
            flag->seconds = f->seconds, flag->speed = f->speed, flag->bound = f->bound;
            lobby_shown(f->detail, flag->detail, sizeof flag->detail);
            flag->at = lobby_now_ms();
            m->flags[m->n_flags] = *flag;
            m->n_flags = k->m.n_flags;
            g_view.rev++;
            if (out) member_copy(out, m);
            taken = 1;
        }
    }
    plat_unlock(&g_lock);
    return taken;
}

// ---- the report a player copies
void lobby_network_text(int nextendo, const char *server, char *out, size_t cap) {
    if (!server) server = "";
    if (nextendo) snprintf(out, cap, server[0] ? "Nextendo Network (%s)" : "Nextendo Network", server);
    else snprintf(out, cap, server[0] ? "MKWRecompMP server %s" : "MKWRecompMP server", server);
}

size_t lobby_report_text(const LobbyView *lobby, const LobbyMember *player, const char *version, int64_t now, char *out,
                         size_t cap) {
    Txt t = {out, cap, 0};
    char at[28], network[LOBBY_SERVER_CAP + 32];
    if (cap) out[0] = 0;
    lobby_network_text(lobby->nextendo, lobby->server, network, sizeof network);
    lobby_time_text(now, at);
    txt(&t, "MKW online player report (from the MKWRecompMP mod, current lobby)\n");
    txt(&t, "Player ID: %s\n", player->uid);
    if (player->name[0]) txt(&t, "Name shown now: \"%s\"\n", player->name);
    else txt(&t, "Name shown now: (no name)\n");
    txt(&t, "Network: %s\nTime of this report: %s\nMod: MKWRecompMP %s\n\n", network, at, version ? version : "");
    txt(&t, "Names shown under this Player ID in this online session (%d):\n", player->n_names);
    for (int i = 0; i < player->n_names; i++) {
        lobby_time_text(player->names[i].first, at);
        txt(&t, "- \"%s\": first seen %s\n", player->names[i].name, at);
    }
    if (!player->n_names) txt(&t, "- (their game showed no name)\n");
    if (lobby_flagged(player)) {
        int high = 0;
        for (int i = 0; i < player->n_flags; i++) high += player->flags[i].high;
        txt(&t, "\nFlagged by the MKWRecompMP mod's cheat checks in this online session (%d):\n", high);
        for (int i = 0; i < player->n_flags; i++) {
            const LobbyFlag *f = &player->flags[i];
            if (!f->high) continue;
            lobby_time_text(f->at, at);
            txt(&t, "- %s: %s (rule %s)\n", at, f->detail[0] ? f->detail : "(no detail)", f->rule);
        }
        txt(&t, "The cheat checks compare what this player's kart did in the race with what the game's own data allows.\n");
    }
    txt(&t, "\nThe Player ID is the id the game server gave this player; the names are what their game showed.\n");
    return txt_end(&t);
}

size_t lobby_report_brief(const LobbyMember *player, int max_chars, char *out, size_t cap) {
    Txt t = {out, cap, 0};
    if (cap) out[0] = 0;
    txt(&t, "Player ID %s. Names used: ", player->uid);
    for (int i = 0; i < player->n_names; i++) txt(&t, "%s%s", i ? ", " : "", player->names[i].name);
    if (lobby_flagged(player)) {
        txt(&t, ". Cheat checks: ");
        for (int i = 0, said = 0; i < player->n_flags; i++)
            if (player->flags[i].high) txt(&t, "%s%s", said++ ? "; " : "", player->flags[i].detail);
    }
    txt_end(&t);
    return lobby_cut_chars(out, max_chars < 0 ? 0 : max_chars);
}
