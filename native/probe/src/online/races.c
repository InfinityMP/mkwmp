// "Previous Races": see races.h. A port of the launcher's RaceHistory (Mkwmp.Core/RaceHistory.cs): the same file, the
// same rule (the last 5 races, 48 hours), the same distrust of what the file holds.
#include "races.h"

#include "../plat.h"
#include "nextendo_auth.h"
#include "nx_json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

// g_io: one reader or writer of the file at a time (held over the file work; never taken by a build). g_cache_lock:
// the copy the pages show (held for copies only).
static PlatLock g_io = PLAT_LOCK_INIT, g_cache_lock = PLAT_LOCK_INIT;
static RaceList g_cache;
static Race g_work[RACES_MAX + 1], g_one;   // g_io held
static int g_save_failed;
static char g_dir[900], g_old[900];
static int g_dir_set;
static int64_t (*g_clock)(void);
static int (*g_data_source)(char *out, size_t cap);

void races_set_clock(int64_t (*now_ms)(void)) { g_clock = now_ms; }
static int64_t now_ms(void) {
    int64_t (*clock)(void) = g_clock;
    return clock ? clock() : lobby_now_ms();
}

void races_set_data_source(int (*fn)(char *out, size_t cap)) { g_data_source = fn; }
void races_set_folder(const char *dir, const char *old) {
    plat_lock(&g_io);
    g_dir_set = dir != NULL;
    snprintf(g_dir, sizeof g_dir, "%s", dir ? dir : "");
    snprintf(g_old, sizeof g_old, "%s", old ? old : "");
    plat_unlock(&g_io);
}

int races_folder(char *dir, size_t cap, char *old, size_t old_cap) {
    char own[900] = "", env[900] = "";
    if (old && old_cap) old[0] = 0;
    if (g_dir_set) {
        if (old) snprintf(old, old_cap, "%s", g_old);
        return snprintf(dir, cap, "%s", g_dir) < (int)cap && dir[0];
    }
    int (*source)(char *, size_t) = g_data_source;
    int named = plat_getenv("MKWMP_DATA_DIR", env, sizeof env) && env[0];   // a folder named by hand wins (tests)
    if (!named && source && source(own, sizeof own - 8) && own[0]) {
#ifdef _WIN32
        for (char *p = own; *p; p++)
            if (*p == '/') *p = '\\';
#endif
        if (old && !nextendo_data_path(old, old_cap, RACES_FOLDER)) old[0] = 0;
        return snprintf(dir, cap, "%s" SEP RACES_FOLDER, own) < (int)cap;
    }
    return nextendo_data_path(dir, cap, RACES_FOLDER);
}

static int file_path(char *out, size_t cap) {
    char dir[900];
    return races_folder(dir, sizeof dir, NULL, 0) && snprintf(out, cap, "%s" SEP RACES_FILE, dir) < (int)cap;
}

int races_is_private(const char *path) {
    if (!path || !path[0]) return 0;
    const char *name = path, *folder = NULL;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') folder = name, name = p + 1;
    size_t n = folder ? (size_t)(name - 1 - folder) : 0;
    char parent[16] = "", lower[64];
    if (folder && n < sizeof parent) memcpy(parent, folder, n), parent[n] = 0;
    snprintf(lower, sizeof lower, "%s", name);
    for (char *p = lower; *p; p++)
        if (*p >= 'A' && *p <= 'Z') *p += 32;
    return lobby_ci_equal(parent, RACES_FOLDER) || !strncmp(lower, RACES_FILE, strlen(RACES_FILE)) ||
           (!strncmp(lower, "lobby-", 6) && strstr(lower, ".json"));
}

// ---- races in memory
int race_renamed(const Race *r) {
    int n = 0;
    for (int i = 0; i < r->n; i++) n += r->players[i].n_names > 1;
    return n;
}

static void player_copy(RacePlayer *to, const RacePlayer *from) {
    memcpy(to, from, offsetof(RacePlayer, names));
    if (to->n_names > 0) memcpy(to->names, from->names, (size_t)to->n_names * sizeof to->names[0]);
}

void race_copy(Race *to, const Race *from) {
    if (to == from) return;
    memcpy(to, from, offsetof(Race, players));
    for (int i = 0; i < from->n; i++) player_copy(&to->players[i], &from->players[i]);
}

// Newest first; the same time: the greater id first.
static int before(const Race *a, const Race *b) {
    return a->time != b->time ? a->time > b->time : strcmp(a->id, b->id) > 0;
}

// r into list (n races, room for RACES_MAX + 1) at its place; one beyond the last RACES_MAX goes. Returns how many
// went (0 or 1).
static int insert(Race *list, int *n, const Race *r) {
    int at = *n;
    while (at > 0 && before(r, &list[at - 1])) at--;
    for (int i = *n; i > at; i--) race_copy(&list[i], &list[i - 1]);
    race_copy(&list[at], r);
    if (++*n <= RACES_MAX) return 0;
    *n = RACES_MAX;
    return 1;
}

static void cache_set(const Race *list, int n) {
    plat_lock(&g_cache_lock);
    int same = g_cache.loaded && g_cache.n == n;
    for (int i = 0; i < n && same; i++) {
        const Race *a = &g_cache.races[i], *b = &list[i];
        same = !strcmp(a->id, b->id) && a->n == b->n;
        for (int p = 0; p < a->n && same; p++)
            same = !strcmp(a->players[p].uid, b->players[p].uid) && !strcmp(a->players[p].name, b->players[p].name) &&
                   a->players[p].n_names == b->players[p].n_names;
    }
    if (!same) {
        g_cache.n = n;
        for (int i = 0; i < n; i++) race_copy(&g_cache.races[i], &list[i]);
        g_cache.rev++;
    }
    g_cache.loaded = 1;
    plat_unlock(&g_cache_lock);
}

uint32_t races_rev(void) {
    plat_lock_shared(&g_cache_lock);
    uint32_t rev = g_cache.rev;
    plat_unlock_shared(&g_cache_lock);
    return rev;
}

void races_cached(RaceList *out) {
    plat_lock_shared(&g_cache_lock);
    out->rev = g_cache.rev, out->loaded = g_cache.loaded, out->n = g_cache.n;
    for (int i = 0; i < g_cache.n; i++) race_copy(&out->races[i], &g_cache.races[i]);
    plat_unlock_shared(&g_cache_lock);
}

int64_t races_next_due(void) {
    int64_t due = 0;
    plat_lock_shared(&g_cache_lock);
    for (int i = 0; i < g_cache.n; i++)
        if (!due || g_cache.races[i].time + RACES_KEEP_MS < due) due = g_cache.races[i].time + RACES_KEEP_MS;
    plat_unlock_shared(&g_cache_lock);
    return due;
}

void races_forget(void) {
    plat_lock(&g_io);
    plat_lock(&g_cache_lock);
    g_cache.n = g_cache.loaded = 0;
    g_cache.rev++;
    plat_unlock(&g_cache_lock);
    g_save_failed = 0;
    plat_unlock(&g_io);
}

// ---- the file: writing
typedef struct Out { char *p; size_t len, cap; int failed; } Out;
static void put(Out *o, const char *s, size_t n) {
    if (o->failed) return;
    if (o->len + n + 1 > o->cap) {
        size_t cap = o->cap ? o->cap * 2 : 8192;
        while (cap < o->len + n + 1) cap *= 2;
        char *p = realloc(o->p, cap);
        if (!p) {
            o->failed = 1;
            return;
        }
        o->p = p, o->cap = cap;
    }
    memcpy(o->p + o->len, s, n);
    o->len += n;
    o->p[o->len] = 0;
}
static void puts_(Out *o, const char *s) { put(o, s, strlen(s)); }
// "key":"value" with value escaped.
static void put_str(Out *o, const char *key, const char *value) {
    char esc[6 * LOBBY_UID_CAP + 1];
    puts_(o, "\"");
    puts_(o, key);
    puts_(o, "\":\"");
    if (value[0] && !nxj_escape(value, esc, sizeof esc)) o->failed = 1;
    else if (value[0]) puts_(o, esc);
    puts_(o, "\"");
}

// 1 when the file holds the races (none: no file). g_io held.
static int save(const Race *list, int n) {
    char path[1000], dir[900], at[28];
    int ok = file_path(path, sizeof path);
    if (ok && n == 0) {
        ok = plat_remove(path);
    } else if (ok) {
        Out o = {0};
        puts_(&o, "{\n  \"v\": 2,\n  \"races\": [");
        for (int i = 0; i < n; i++) {
            const Race *r = &list[i];
            puts_(&o, i ? ",\n    {" : "\n    {");
            put_str(&o, "id", r->id);
            lobby_time_iso(r->time, at);
            puts_(&o, ",");
            put_str(&o, "time", at);
            puts_(&o, ",");
            put_str(&o, "network", r->nextendo ? "nextendo" : "mkwmp");
            puts_(&o, ",");
            put_str(&o, "server", r->server);
            puts_(&o, ",");
            put_str(&o, "key", r->key);
            puts_(&o, ",\"players\":[");
            for (int p = 0; p < r->n; p++) {
                const RacePlayer *pl = &r->players[p];
                puts_(&o, p ? ",\n      {" : "\n      {");
                put_str(&o, "uid", pl->uid);
                puts_(&o, ",");
                put_str(&o, "name", pl->name);
                puts_(&o, pl->local ? ",\"local\":true,\"names\":[" : ",\"local\":false,\"names\":[");
                for (int k = 0; k < pl->n_names; k++) {
                    puts_(&o, k ? ",{" : "{");
                    put_str(&o, "name", pl->names[k].name);
                    lobby_time_iso(pl->names[k].first, at);
                    puts_(&o, ",");
                    put_str(&o, "first", at);
                    puts_(&o, "}");
                }
                puts_(&o, "]}");
            }
            puts_(&o, "]}");
        }
        puts_(&o, "\n  ]\n}\n");
        ok = !o.failed && races_folder(dir, sizeof dir, NULL, 0) && plat_mkdirs(dir) && plat_write_private(path, o.p, o.len);
        free(o.p);
    }
    return ok;
}

// The same, and whether this is the first failure since a write worked.
static int save_said(const Race *list, int n) {
    if (save(list, n)) return g_save_failed = 0;
    int first = !g_save_failed;
    g_save_failed = 1;
    return first;
}

// ---- the file: reading
static int utf8_ok(const unsigned char *s, size_t n) {
    for (size_t i = 0; i < n;) {
        unsigned char c = s[i];
        int k = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
        if (!k || !c || i + (size_t)k > n) return 0;
        uint32_t cp = k == 1 ? c : c & (0xff >> (k + 1));
        for (int j = 1; j < k; j++) {
            if ((s[i + j] & 0xc0) != 0x80) return 0;
            cp = cp << 6 | (s[i + j] & 0x3f);
        }
        if ((k == 2 && cp < 0x80) || (k == 3 && cp < 0x800) || (k == 4 && cp < 0x10000) || cp > 0x10ffff || (cp >= 0xd800 && cp < 0xe000))
            return 0;
        i += (size_t)k;
    }
    return 1;
}

// A JSON string that spells U+0000 (\u0000): nx_json ends its text there, so an id with one must not pass for the
// part before it.
static int has_nul(const char *v) {
    const char *end = nxj_end(v);
    for (const char *p = v + 1; end && p + 5 < end; p++) {
        if (*p != '\\') continue;
        if (p[1] == 'u' && !memcmp(p + 2, "0000", 4)) return 1;
        p++;
    }
    return 0;
}

static int time_of(const char *v, int64_t *out) {
    char text[64];
    return nxj_is_string(v) && nxj_str(v, text, sizeof text) && lobby_time_parse(text, out);
}

static void shown_of(const char *v, char *out, size_t cap) {
    char text[1024];
    out[0] = 0;
    if (nxj_is_string(v) && nxj_text(v, text, sizeof text)) lobby_shown(text, out, cap);
}

static int id_ok(const char *id) {
    size_t n = strlen(id);
    if (id[0] != 'r' || n < 2 || n > 20) return 0;
    for (size_t i = 1; i < n; i++)
        if (id[i] < '0' || id[i] > '9') return 0;
    return 1;
}

// One race of the file into r; 0 when it is not one.
static int parse_race(const char *v, Race *r) {
    if (!nxj_is_object(v)) return 0;
    memset(r, 0, offsetof(Race, players));
    const char *players = nxj_get(v, "players");
    if (!nxj_str(nxj_get(v, "id"), r->id, sizeof r->id) || !id_ok(r->id) || !time_of(nxj_get(v, "time"), &r->time) ||
        !nxj_is_array(players))
        return 0;
    for (const char *p = nxj_first(players); p; p = nxj_next(p)) {
        if (!nxj_is_object(p) || r->n >= RACES_PLAYERS_MAX) continue;
        RacePlayer *pl = &r->players[r->n];
        memset(pl, 0, offsetof(RacePlayer, names));
        const char *uid = nxj_get(p, "uid");
        if (!nxj_is_string(uid) || has_nul(uid) || !nxj_str(uid, pl->uid, sizeof pl->uid) || !lobby_uid_ok(pl->uid)) continue;
        int twice = 0;
        for (int i = 0; i < r->n; i++) twice |= !strcmp(r->players[i].uid, pl->uid);
        if (twice) continue;
        shown_of(nxj_get(p, "name"), pl->name, sizeof pl->name);
        nxj_bool(nxj_get(p, "local"), &pl->local);
        pl->local = pl->local != 0;
        for (const char *n = nxj_first(nxj_get(p, "names")); n; n = nxj_next(n)) {
            LobbyName name = {0};
            shown_of(nxj_get(n, "name"), name.name, sizeof name.name);
            int have = 0;
            for (int i = 0; i < pl->n_names; i++) have |= !strcmp(pl->names[i].name, name.name);
            if (!name.name[0] || have || pl->n_names >= RACES_NAMES_MAX) continue;
            if (!time_of(nxj_get(n, "first"), &name.first) || name.first > r->time) name.first = r->time;
            int at = pl->n_names++;   // oldest first; the same time: as the file has them
            for (; at > 0 && pl->names[at - 1].first > name.first; at--) pl->names[at] = pl->names[at - 1];
            pl->names[at] = name;
        }
        int have = 0;
        for (int i = 0; i < pl->n_names; i++) have |= !strcmp(pl->names[i].name, pl->name);
        if (pl->name[0] && !have && pl->n_names < RACES_NAMES_MAX) {   // the name shown is always one of the names
            LobbyName *last = &pl->names[pl->n_names++];
            snprintf(last->name, sizeof last->name, "%s", pl->name);
            last->first = r->time;
        }
        r->n++;
    }
    if (!r->n) return 0;
    // this console's player first, the others as the file has them
    static RacePlayer hold;   // g_io held
    for (int i = 1; i < r->n; i++) {
        if (!r->players[i].local) continue;
        int at = i;
        while (at > 0 && !r->players[at - 1].local) at--;
        if (at == i) continue;
        player_copy(&hold, &r->players[i]);
        for (int k = i; k > at; k--) player_copy(&r->players[k], &r->players[k - 1]);
        player_copy(&r->players[at], &hold);
    }
    shown_of(nxj_get(v, "server"), r->server, sizeof r->server);
    shown_of(nxj_get(v, "key"), r->key, sizeof r->key);
    char network[16] = "";
    nxj_str(nxj_get(v, "network"), network, sizeof network);
    r->nextendo = !strcmp(network, "nextendo");
    return 1;
}

static int held(const Race *r, int64_t now) { return now - r->time < RACES_KEEP_MS && r->time - now <= RACES_AHEAD_MS; }

// The races of the file at path, held to the rule at now, into list (room for RACES_MAX + 1): how many. *dropped
// counts on with the races that went (old, beyond 5, unreadable); a file that is not ours at all is deleted here and
// counts as one. *rewrite: the file no longer holds what it should. g_io held.
static int load_from(const char *path, int64_t now, Race *list, int *dropped, int *rewrite) {
    size_t cap = 65536;
    char *text = NULL;
    long got = 0;
    int n = 0, before_ = *dropped;
    for (;;) {
        char *more = realloc(text, cap + 1);
        if (!more) {
            free(text);
            return 0;
        }
        text = more;
        got = plat_read_file(path, text, cap);
        if (got < 0) {   // no file (or one that cannot be opened: the next read tries again)
            free(text);
            return 0;
        }
        if ((size_t)got < cap) break;
        if (cap > RACES_FILE_MAX) {   // not ours
            free(text);
            plat_remove(path);
            ++*dropped;
            return 0;
        }
        cap *= 4;
    }
    if (got > RACES_FILE_MAX) {
        free(text);
        plat_remove(path);
        ++*dropped;
        return 0;
    }
    text[got] = 0;
    const char *json = !strncmp(text, "\xEF\xBB\xBF", 3) ? text + 3 : text;
    const char *root = nxj_value(json), *races = nxj_get(root, "races");
    if (!utf8_ok((const unsigned char *)json, (size_t)got - (size_t)(json - text)) || !nxj_is_object(root) || !nxj_end(root) ||
        !nxj_is_array(races)) {
        free(text);
        plat_remove(path);   // malformed: nothing of it can be trusted
        ++*dropped;
        return 0;
    }
    static char seen[64][RACES_ID_CAP];   // g_io held
    int nseen = 0;
    for (const char *v = nxj_first(races); v; v = nxj_next(v)) {
        int twice = 0;
        if (!parse_race(v, &g_one)) {
            ++*dropped;
            continue;
        }
        for (int i = 0; i < nseen; i++) twice |= !strcmp(seen[i], g_one.id);
        if (twice) {
            ++*dropped;
            continue;
        }
        if (nseen < 64) memcpy(seen[nseen++], g_one.id, RACES_ID_CAP);
        if (!held(&g_one, now)) ++*dropped;
        else *dropped += insert(list, &n, &g_one);
    }
    free(text);
    if (*dropped > before_) *rewrite = 1;
    return n;
}

static int load_core(int64_t now, Race *list, int *dropped, int *rewrite) {
    char path[1000];
    return file_path(path, sizeof path) ? load_from(path, now, list, dropped, rewrite) : 0;
}

static void new_id(int64_t now, const Race *list, int n, char out[RACES_ID_CAP]) {
    long long ms = now < 0 ? 0 : (long long)now;
    for (;; ms++) {
        int taken = 0;
        snprintf(out, RACES_ID_CAP, "r%lld", ms);
        for (int i = 0; i < n; i++) taken |= !strcmp(list[i].id, out);
        if (!taken) return;
    }
}

// ---- the calls
void races_record(const LobbyView *lobby, const char *key, RaceOutcome *out) {
    RaceOutcome o = {0};
    char shown_key[LOBBY_KEY_CAP];
    lobby_shown(key, shown_key, sizeof shown_key);
    if (lobby && lobby->in_lobby && lobby->n > 0) {
        plat_lock(&g_io);
        int64_t now = now_ms();
        int rewrite = 0, n = load_core(now, g_work, &o.dropped, &rewrite), same = -1;
        for (int i = 0; i < n && shown_key[0] && same < 0; i++)
            if (!strcmp(g_work[i].key, shown_key) && g_work[i].nextendo == (lobby->nextendo != 0) &&
                lobby_ci_equal(g_work[i].server, lobby->server))
                same = i;
        Race *r = same >= 0 ? &g_work[same] : &g_one;   // said twice: the same match
        if (same < 0) {
            memset(r, 0, offsetof(Race, players));
            new_id(now, g_work, n, r->id);
            r->time = now, r->nextendo = lobby->nextendo != 0;
            snprintf(r->server, sizeof r->server, "%s", lobby->server);
            snprintf(r->key, sizeof r->key, "%s", shown_key);
        }
        r->n = lobby->n < RACES_PLAYERS_MAX ? lobby->n : RACES_PLAYERS_MAX;
        for (int i = 0; i < r->n; i++) {
            const LobbyMember *m = &lobby->members[i];
            RacePlayer *p = &r->players[i];
            memset(p, 0, offsetof(RacePlayer, names));
            snprintf(p->uid, sizeof p->uid, "%s", m->uid);
            snprintf(p->name, sizeof p->name, "%s", m->name);
            p->local = m->local != 0;
            p->n_names = m->n_names < RACES_NAMES_MAX ? m->n_names : RACES_NAMES_MAX;
            if (p->n_names > 0) memcpy(p->names, m->names, (size_t)p->n_names * sizeof p->names[0]);
        }
        o.players = r->n;
        if (same < 0) o.dropped += insert(g_work, &n, r);
        o.saved = 1;
        o.save_failed = save_said(g_work, n);
        if (!g_save_failed) cache_set(g_work, n);
        plat_unlock(&g_io);
    }
    if (out) *out = o;
}

int races_read(RaceList *out, int *dropped) {
    int gone = 0, rewrite = 0;
    plat_lock(&g_io);
    int n = load_core(now_ms(), g_work, &gone, &rewrite);
    if (rewrite) save_said(g_work, n);
    cache_set(g_work, n);
    if (out) {
        out->n = n, out->loaded = 1;
        for (int i = 0; i < n; i++) race_copy(&out->races[i], &g_work[i]);
    }
    plat_unlock(&g_io);
    if (out) out->rev = races_rev();
    if (dropped) *dropped = gone;
    return n;
}

void races_prune(RacePrune *out) {
    RacePrune pr = {0};
    char dir[900], old[900], old_path[1000], probe[1];
    int rewrite = 0, moved = 0;
    plat_lock(&g_io);
    int64_t now = now_ms();
    int n = load_core(now, g_work, &pr.dropped, &rewrite);
    // the folder used before this one: its races join the stored ones (the same match once), all held to the rule, and
    // its file goes
    if (races_folder(dir, sizeof dir, old, sizeof old) && old[0] && strcmp(old, dir) &&
        snprintf(old_path, sizeof old_path, "%s" SEP RACES_FILE, old) < (int)sizeof old_path &&
        plat_read_file(old_path, probe, 0) >= 0) {
        static Race before_[RACES_MAX + 1];   // g_io held
        int moved_dropped = 0, moved_rewrite = 0, m = load_from(old_path, now, before_, &moved_dropped, &moved_rewrite);
        pr.dropped += moved_dropped;
        for (int i = 0; i < m; i++) {
            int have = 0;
            for (int k = 0; k < n; k++)
                have |= !strcmp(g_work[k].id, before_[i].id) ||
                        (before_[i].key[0] && !strcmp(g_work[k].key, before_[i].key) && g_work[k].nextendo == before_[i].nextendo);
            if (have) pr.dropped++;
            else pr.dropped += insert(g_work, &n, &before_[i]);
        }
        rewrite = moved = 1;
    }
    if (rewrite) save_said(g_work, n);
    if (moved && !g_save_failed && plat_remove(old_path)) pr.files++;   // the old file stays until the new one is written
    cache_set(g_work, n);
    pr.kept = n;
    plat_unlock(&g_io);
    if (out) *out = pr;
}

int races_clear(void) {
    char path[1000], tmp[1008];
    int gone = 0, rewrite = 0;
    plat_lock(&g_io);
    int n = load_core(now_ms(), g_work, &gone, &rewrite);
    if (file_path(path, sizeof path)) {
        plat_remove(path);
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        plat_remove(tmp);
    }
    cache_set(g_work, 0);
    plat_unlock(&g_io);
    return n;
}

// ---- a player across the stored races
int races_player(const RaceList *races, const char *uid, RacePlayerHistory *out) {
    memset(out, 0, offsetof(RacePlayerHistory, names));
    snprintf(out->uid, sizeof out->uid, "%s", uid ? uid : "");
    for (int r = 0; r < races->n && uid; r++) {   // newest first
        const Race *race = &races->races[r];
        int at = -1;
        for (int p = 0; p < race->n && at < 0; p++)
            if (!strcmp(race->players[p].uid, uid)) at = p;
        if (at < 0) continue;
        const RacePlayer *player = &race->players[at];
        out->local |= player->local;
        out->sightings[out->n_sightings].race = r, out->sightings[out->n_sightings++].player = at;
        for (int i = 0; i < player->n_names; i++) {
            const LobbyName *name = &player->names[i];
            int64_t shown = !strcmp(player->name, name->name) ? race->time : name->first;
            int have = -1;
            for (int k = 0; k < out->n_names && have < 0; k++)
                if (!strcmp(out->names[k].name, name->name)) have = k;
            if (have < 0 && out->n_names < RACES_HISTORY_NAMES) {
                RaceName *added = &out->names[out->n_names++];
                snprintf(added->name, sizeof added->name, "%s", name->name);
                added->first = name->first, added->last = shown < name->first ? name->first : shown;
            } else if (have >= 0) {
                RaceName *known = &out->names[have];
                if (name->first < known->first) known->first = name->first;
                if (shown > known->last) known->last = shown;
            }
        }
    }
    for (int i = 1; i < out->n_names; i++) {   // oldest first
        RaceName name = out->names[i];
        int at = i;
        for (; at > 0 && out->names[at - 1].first > name.first; at--) out->names[at] = out->names[at - 1];
        out->names[at] = name;
    }
    return out->n_sightings > 0;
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

size_t races_report_text(const RaceList *races, const RacePlayerHistory *player, const char *version, char *out, size_t cap) {
    Txt t = {out, cap, 0};
    char first[28], last[28], network[LOBBY_SERVER_CAP + 32], said[RACES_MAX][LOBBY_SERVER_CAP + 32];
    int nsaid = 0;
    if (!cap) return 0;
    out[0] = 0;
    txt(&t, "MKW online player report (from the MKWRecompMP mod, previous races)\nPlayer ID: %s\nNetwork: ", player->uid);
    for (int i = 0; i < player->n_sightings; i++) {
        const Race *race = &races->races[player->sightings[i].race];
        int have = 0;
        lobby_network_text(race->nextendo, race->server, network, sizeof network);
        for (int k = 0; k < nsaid; k++) have |= !strcmp(said[k], network);
        if (have) continue;
        txt(&t, "%s%s", nsaid ? "; " : "", network);
        memcpy(said[nsaid++], network, sizeof network);
    }
    txt(&t, "\nMod: MKWRecompMP %s\n\nNames shown under this Player ID (%d):\n", version ? version : "", player->n_names);
    for (int i = 0; i < player->n_names; i++) {
        lobby_time_text(player->names[i].first, first);
        lobby_time_text(player->names[i].last, last);
        txt(&t, "- \"%s\": first seen %s, last seen %s\n", player->names[i].name, first, last);
    }
    if (!player->n_names) txt(&t, "- (their game showed no name)\n");
    txt(&t, "\nRaces where this Player ID was seen (%d):\n", player->n_sightings);
    for (int i = 0; i < player->n_sightings; i++) {
        const Race *race = &races->races[player->sightings[i].race];
        const RacePlayer *as = &race->players[player->sightings[i].player];
        lobby_network_text(race->nextendo, race->server, network, sizeof network);
        lobby_time_text(race->time, first);
        if (as->name[0]) txt(&t, "- %s, %s, as \"%s\"", first, network, as->name);
        else txt(&t, "- %s, %s, as (no name)", first, network);
        if (race->key[0]) txt(&t, " (match key %s)", race->key);
        txt(&t, "\n");
    }
    txt(&t, "\nThe Player ID is the id the game server gave this player; the names are what their game showed.\n");
    out[t.len] = 0;
    return lobby_cut_chars(out, (int)cap);   // a cut never leaves half a character
}

size_t races_report_brief(const RacePlayerHistory *player, int max_chars, char *out, size_t cap) {
    Txt t = {out, cap, 0};
    if (!cap) return 0;
    out[0] = 0;
    txt(&t, "Player ID %s. Names used: ", player->uid);
    for (int i = 0; i < player->n_names; i++) txt(&t, "%s%s", i ? ", " : "", player->names[i].name);
    out[t.len] = 0;
    return lobby_cut_chars(out, max_chars < 0 ? 0 : max_chars);
}
