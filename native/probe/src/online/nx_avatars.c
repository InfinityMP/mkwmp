// See nx_avatars.h. One lock (g_lock) over the entries, the wants and the waits; a fetch runs outside it.
#include "nx_avatars.h"

#include "../plat.h"
#include "../plat_http.h"
#include "core.h"
#include "nextendo_auth.h"
#include "nx_crypto.h"
#include "nx_json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    FRESH_S = 24 * 3600, OWN_FRESH_S = 3600, RETRY_ONE_S = 15 * 60, UNUSED_S = 30 * 24 * 3600, TOUCH_S = 12 * 3600,
    TIMEOUT_MS = 8000, INDEX_MAX = 64 * 1024,
};
static const char kNone[] = "none";
static const char kFolder[] = "nextendo-avatars";

typedef struct {
    char id[21], key[17], content[13];   // content: 12 hex digits of the bytes' hash; "none": this person has no picture
    long long size;
    int64_t at, used, used_saved;        // seconds since 1970
} Entry;

static PlatLock g_lock = PLAT_LOCK_INIT;
static Entry g_entries[NX_AVATAR_ENTRIES];
static int g_n, g_loaded, g_enabled, g_failures;
static NxAvatarWant g_wants[NX_AVATAR_WANTS];
static int64_t g_hold[NX_AVATAR_WANTS];   // per want: left alone until then (a folder that cannot be written)
static int g_nwants;
static int64_t g_wait_until;
static long long g_limit;
static int32_t g_rev;

// ---- pure ---------------------------------------------------------------------------------------------------------
static int is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

int nx_hex_color(const char *text, char out[8]) {
    out[0] = 0;
    if (!text) return 0;
    while (*text == ' ' || *text == '\t') text++;
    size_t n = strlen(text);
    while (n && (text[n - 1] == ' ' || text[n - 1] == '\t')) n--;
    if ((n != 4 && n != 7) || text[0] != '#') return 0;
    for (size_t i = 1; i < n; i++)
        if (!is_hex(text[i])) return 0;
    out[0] = '#';
    for (int i = 0; i < 6; i++) out[1 + i] = lower(n == 4 ? text[1 + i / 2] : text[1 + i]);
    out[7] = 0;
    return 1;
}

void nx_look_of(const char *entry, char color[8], char key[17]) {
    char text[40], *avatar = malloc(4096 + 16);
    nx_hex_color(nxj_text(nxj_get(entry, "color"), text, sizeof text) ? text : "", color);
    if (!avatar) {
        snprintf(key, 17, "%s", NX_AVATAR_NO_KEY);
        return;
    }
    if (!nxj_text(nxj_get(entry, "avatar"), avatar, 4096)) avatar[0] = 0;
    size_t n = strlen(avatar);
    n += (size_t)snprintf(avatar + n, 16, "\n%s", color);
    nx_sha256_hex(avatar, n, key, 16);
    free(avatar);
}

void nx_avatar_id(int64_t pid, char out[21]) {
    char text[64];
    int n = snprintf(text, sizeof text, "mkwmp nextendo avatar %lld", (long long)pid);
    nx_sha256_hex(text, (size_t)n, out, 20);
}

int nx_avatar_is_picture(const void *bytes, size_t n) {
    static const uint8_t kJpeg[] = {0xFF, 0xD8, 0xFF}, kPng[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    return bytes && n >= 16 && (!memcmp(bytes, kJpeg, sizeof kJpeg) || !memcmp(bytes, kPng, sizeof kPng));
}

// ---- the cache (g_lock held) --------------------------------------------------------------------------------------
static int64_t now_s(void) {
    int64_t t[2];
    plat_realtime(t);
    return t[0];
}

static int folder_path(char *out, size_t cap, const char *name) {
    char dir[1000];
    if (!nextendo_data_path(dir, sizeof dir, kFolder) || !plat_mkdirs(dir)) return 0;
#ifdef _WIN32
    return snprintf(out, cap, "%s\\%s", dir, name) < (int)cap;
#else
    return snprintf(out, cap, "%s/%s", dir, name) < (int)cap;
#endif
}

static int entry_path(const Entry *e, char *out, size_t cap) {
    char name[64];
    snprintf(name, sizeof name, "%s-%s-%s.img", e->id, e->key, e->content);
    return folder_path(out, cap, name);
}

static void entry_delete(const Entry *e) {
    char path[1100];
    if (strcmp(e->content, kNone) && entry_path(e, path, sizeof path)) plat_remove(path);
}

static int word_ok(const char *w, size_t most) {
    size_t n = strlen(w);
    if (!n || n > most) return 0;
    for (; *w; w++)
        if (!((*w >= '0' && *w <= '9') || (*w >= 'a' && *w <= 'z') || (*w >= 'A' && *w <= 'Z'))) return 0;
    return 1;
}

static void save(void) {
    char path[1100], *text = malloc(INDEX_MAX);
    if (!text || !folder_path(path, sizeof path, "index.txt")) {
        free(text);
        return;
    }
    size_t k = 0;
    for (int i = 0; i < g_n; i++) {
        Entry *e = &g_entries[i];
        int n = snprintf(text + k, INDEX_MAX - k, "%s %s %s %lld %lld %lld\n", e->id, e->key, e->content, e->size, (long long)e->at,
                         (long long)e->used);
        if (n < 0 || (size_t)n >= INDEX_MAX - k) break;
        k += (size_t)n;
        e->used_saved = e->used;
    }
    plat_write_private(path, text, k);
    free(text);
}

// Once: what the folder holds from before. An entry that is not one of these, too large, a second one of the same
// person, or unused for long is dropped (and its file deleted).
static void load(void) {
    if (g_loaded) return;
    g_loaded = 1;
    g_n = 0;
    char path[1100], *text = malloc(INDEX_MAX);
    long got = text && folder_path(path, sizeof path, "index.txt") ? plat_read_file(path, text, INDEX_MAX - 1) : -1;
    if (got <= 0) {
        free(text);
        return;
    }
    text[got] = 0;
    int64_t now = now_s();
    int dropped = 0;
    for (char *line = text; *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        Entry e = {0};
        char id[40], key[40], content[40];
        long long size = 0, at = 0, used = 0;
        if (sscanf(line, "%39s %39s %39s %lld %lld %lld", id, key, content, &size, &at, &used) == 6 && strlen(id) == 20 &&
            word_ok(id, 20) && word_ok(key, 16) && word_ok(content, 12)) {
            snprintf(e.id, sizeof e.id, "%s", id);
            snprintf(e.key, sizeof e.key, "%s", key);
            snprintf(e.content, sizeof e.content, "%s", content);
            e.size = size, e.at = at, e.used = e.used_saved = used;
            int twice = 0;
            for (int i = 0; i < g_n; i++) twice |= !strcmp(g_entries[i].id, e.id);
            int none = !strcmp(e.content, kNone);
            if (twice || size < 0 || size > NX_AVATAR_MAX_BYTES || (size == 0) != none || now - used > UNUSED_S || g_n == NX_AVATAR_ENTRIES) {
                if (!twice) entry_delete(&e);
                dropped = 1;
            } else g_entries[g_n++] = e;
        }
        if (!end) break;
        line = end + 1;
    }
    free(text);
    if (dropped) save();
}

static Entry *find(const char *id) {
    for (int i = 0; i < g_n; i++)
        if (!strcmp(g_entries[i].id, id)) return &g_entries[i];
    return NULL;
}

static void remove_at(int i) {
    entry_delete(&g_entries[i]);
    g_entries[i] = g_entries[--g_n];
}

// The least recently wanted pictures go until all fit in the limit and in the table (never keep, the one that just came).
static void evict(const char *keep, int need_slot) {
    long long most = g_limit > 0 ? g_limit : NX_AVATAR_MAX_TOTAL;
    for (;;) {
        long long total = 0;
        int oldest = -1;
        for (int i = 0; i < g_n; i++) {
            total += g_entries[i].size;
            if (!strcmp(g_entries[i].id, keep) || (!need_slot && !g_entries[i].size)) continue;
            if (oldest < 0 || g_entries[i].used < g_entries[oldest].used ||
                (g_entries[i].used == g_entries[oldest].used && g_entries[i].at < g_entries[oldest].at))
                oldest = i;
        }
        if (oldest < 0 || (total <= most && !(need_slot && g_n == NX_AVATAR_ENTRIES))) return;
        remove_at(oldest);
        need_slot = 0;
    }
}

// The first wanted picture that must be asked for now: its index in g_wants, -1 when none or while told to wait.
static int next_due(int64_t now) {
    if (now < g_wait_until) return -1;
    for (int i = 0; i < g_nwants; i++) {
        if (now < g_hold[i]) continue;
        char id[21];
        nx_avatar_id(g_wants[i].pid, id);
        const Entry *e = find(id);
        if (!e || (strcmp(g_wants[i].key, NX_AVATAR_NO_KEY) && strcmp(e->key, g_wants[i].key)) ||
            now - e->at >= (g_wants[i].own ? OWN_FRESH_S : FRESH_S) || e->at - now > 300)   // the clock went back: its age is not known
            return i;
    }
    return -1;
}

void nx_avatars_enable(int on) {
    plat_lock(&g_lock);
    g_enabled = on != 0;
    plat_unlock(&g_lock);
}

void nx_avatars_want(const NxAvatarWant *wants, int n) {
    plat_lock(&g_lock);
    if (g_enabled) load();
    int64_t now = now_s();
    int k = 0, touched = 0;
    static int64_t was_pid[NX_AVATAR_WANTS], was_hold[NX_AVATAR_WANTS];   // under the lock
    int was = g_nwants;
    for (int j = 0; j < was; j++) was_pid[j] = g_wants[j].pid, was_hold[j] = g_hold[j];
    for (int i = 0; i < n && k < NX_AVATAR_WANTS; i++) {
        if (wants[i].pid <= 0) continue;
        int twice = 0;
        for (int j = 0; j < k && !twice; j++) twice = g_wants[j].pid == wants[i].pid;
        if (twice) continue;
        // a hold stays with its person
        int64_t hold = 0;
        for (int j = 0; j < was; j++)
            if (was_pid[j] == wants[i].pid) hold = was_hold[j];
        g_wants[k] = wants[i], g_hold[k] = hold;
        if (!g_wants[k].key[0]) snprintf(g_wants[k].key, sizeof g_wants[k].key, "%s", NX_AVATAR_NO_KEY);
        k++;
        if (!g_enabled) continue;
        char id[21];
        nx_avatar_id(wants[i].pid, id);
        Entry *e = find(id);
        if (e) {
            e->used = now;
            touched |= now - e->used_saved >= TOUCH_S || now < e->used_saved;
        }
    }
    g_nwants = k;
    if (touched) save();
    plat_unlock(&g_lock);
}

enum { GOT_PICTURE, GOT_NOTHING, GOT_LIMITED, GOT_FAILED };

// What was fetched becomes the person's file. 1 when what a page shows of them changed.
static int take(int want, int got, const char *bytes, size_t n, int wait_s) {
    int64_t now = now_s();
    if (got == GOT_LIMITED) {
        g_wait_until = now + wait_s;
        return 0;
    }
    if (got == GOT_FAILED) {
        int f = ++g_failures;   // 30 s, 1 min, 2 min, 4 min, then 5 min
        g_wait_until = now + (f <= 1 ? 30 : f >= 5 ? 300 : (30 << (f - 1)) > 300 ? 300 : 30 << (f - 1));
        return 0;
    }
    g_failures = 0;
    Entry e = {0};
    nx_avatar_id(g_wants[want].pid, e.id);
    Entry *old = find(e.id);
    const char *key = strcmp(g_wants[want].key, NX_AVATAR_NO_KEY) ? g_wants[want].key : old ? old->key : NX_AVATAR_NO_KEY;
    snprintf(e.key, sizeof e.key, "%s", key);
    if (got == GOT_PICTURE) nx_sha256_hex(bytes, n, e.content, 12);
    else snprintf(e.content, sizeof e.content, "%s", kNone), n = 0;
    e.size = (long long)n, e.at = e.used = now;
    int same_file = old && !strcmp(old->key, e.key) && !strcmp(old->content, e.content);
    if (got == GOT_PICTURE && !same_file) {
        char path[1100];
        if (!entry_path(&e, path, sizeof path) || !plat_write_private(path, bytes, n)) {
            g_hold[want] = now + RETRY_ONE_S;   // a folder that cannot be written: what was shown stays
            return 0;
        }
    }
    int changed = strcmp(old ? old->content : kNone, e.content) != 0;
    if (old) {
        if (!same_file) entry_delete(old);
        *old = e;
    } else {
        if (g_n == NX_AVATAR_ENTRIES) evict(e.id, 1);
        if (g_n < NX_AVATAR_ENTRIES) g_entries[g_n++] = e;
    }
    evict(e.id, 0);
    save();
    return changed;
}

int nx_avatars_service(void) {
    plat_lock(&g_lock);
    int want = -1;
    int64_t pid = 0;
    if (g_enabled) {
        load();
        want = next_due(now_s());
        if (want >= 0) pid = g_wants[want].pid;
    }
    plat_unlock(&g_lock);
    if (want < 0) return 0;
    // One picture, without the sign-in. Whatever the answers name, the address is the network's own.
    char url[240], *bytes = malloc(NX_AVATAR_MAX_BYTES + 2);
    if (!bytes) return 0;
    snprintf(url, sizeof url, "%s/api/avatar?pid=%lld", nextendo_origin(), (long long)pid);
    PlatHttpRequest q = {.method = "GET", .url = url, .accept = "image/jpeg, image/png", .timeout_ms = TIMEOUT_MS, .no_redirect = 1};
    PlatHttpResult r = plat_http_ex(&q, bytes, NX_AVATAR_MAX_BYTES + 2);
    int got = r.status == 429 ? GOT_LIMITED
            : r.status == 0 || r.status == 408 || r.status >= 500 ? GOT_FAILED
            // no picture at all, somewhere else (a redirect), or too large to be a profile picture: "none", for a day
            : r.status != 200 || r.length > NX_AVATAR_MAX_BYTES || !nx_avatar_is_picture(bytes, r.length) ? GOT_NOTHING
            : GOT_PICTURE;
    plat_lock(&g_lock);
    int changed = 0, first_failure = 0;
    // the wants may have changed meanwhile: the answer is this person's only
    if (want < g_nwants && g_wants[want].pid == pid) {
        changed = take(want, got, bytes, r.length, nextendo_retry_after(r.retry_after));
        first_failure = got == GOT_FAILED && g_failures == 1;
    }
    plat_unlock(&g_lock);
    free(bytes);
    if (first_failure) online_core_log("nextendo: profile pictures do not come (HTTP %d); trying again later", r.status);   // never who
    if (changed) {
        plat_inc(&g_rev);
        online_core_edit(NULL, NULL);
    }
    return got == GOT_PICTURE || got == GOT_NOTHING;
}

int nx_avatars_path(int64_t pid, char *out, size_t cap) {
    char id[21];
    nx_avatar_id(pid, id);
    plat_lock(&g_lock);
    if (g_enabled) load();
    const Entry *e = find(id);
    int have = e && strcmp(e->content, kNone) && entry_path(e, out, cap);
    plat_unlock(&g_lock);
    return have;
}

uint32_t nx_avatars_rev(void) { return (uint32_t)plat_load(&g_rev); }

void nx_avatars_held(int *count, long long *bytes) {
    plat_lock(&g_lock);
    load();
    int n = 0;
    long long total = 0;
    for (int i = 0; i < g_n; i++) n += strcmp(g_entries[i].content, kNone) != 0, total += g_entries[i].size;
    plat_unlock(&g_lock);
    if (count) *count = n;
    if (bytes) *bytes = total;
}

void nx_avatars_clear(void) {
    plat_lock(&g_lock);
    load();
    for (int i = 0; i < g_n; i++) entry_delete(&g_entries[i]);
    char path[1100];
    if (g_n && folder_path(path, sizeof path, "index.txt")) plat_remove(path);
    g_n = g_nwants = g_failures = 0;
    g_wait_until = 0;
    plat_unlock(&g_lock);
    plat_inc(&g_rev);
}

void nx_avatars_set_limit(long long most_bytes) {
    plat_lock(&g_lock);
    g_limit = most_bytes;
    plat_unlock(&g_lock);
}

void nx_avatars_forget(void) {
    plat_lock(&g_lock);
    g_loaded = g_n = g_nwants = g_failures = 0;
    g_wait_until = 0;
    plat_unlock(&g_lock);
}
