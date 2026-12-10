// The voice library seen from the mod's pages: see voicedev.h.
#include "voicedev.h"

#include "../../../voice/src/mkwmp_voice.h"
#include "../plat.h"
#include "../seatapi.h"
#include "../uuid5.h"
#include "account.h"
#include "core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static PlatLock g_lock = PLAT_LOCK_INIT;
static struct {
    char dir[1024];
    VoiceDevFns test_fns;   // tests: used in place of the file
    int use_test;
    int lib;                // VOICEDEV_LIB_*
    int listed, listing, test_api;
    VoiceDevice in[VOICEDEV_MAX], out[VOICEDEV_MAX];
    int n_in, n_out;
    int mic_wanted, hear_wanted, test_gen, test_job, test_busy;
    int lib_stop_hooked;
    VoiceMute mutes[VOICEDEV_MUTES_MAX];
    int n_mutes, mutes_job;
    uint32_t rev;
} S;

// The library's functions, written once by the worker before g_ready says so (read without the lock after).
static VoiceDevFns g_fns;
static int32_t g_ready;

static void noop_edit(OnlineSnapshot *s, void *arg) { (void)s, (void)arg; }
// The state changed: the shown page builds again. Not with g_lock held.
static void changed(void) {
    plat_lock(&g_lock);
    S.rev++;
    plat_unlock(&g_lock);
    online_core_edit(noop_edit, NULL);
}

void voicedev_set_dir(const char *dir) {
    plat_lock(&g_lock);
    snprintf(S.dir, sizeof S.dir, "%s", dir ? dir : "");
    plat_unlock(&g_lock);
}

void voicedev_test_library(const VoiceDevFns *fns) {
    plat_lock(&g_lock);
    S.use_test = fns != NULL;
    if (fns) S.test_fns = *fns;
    memset(&g_fns, 0, sizeof g_fns);
    plat_store(&g_ready, 0);
    S.lib = VOICEDEV_LIB_UNKNOWN, S.listed = S.listing = S.test_api = S.n_in = S.n_out = 0;
    S.mic_wanted = S.hear_wanted = S.test_busy = S.test_job = 0;
    plat_unlock(&g_lock);
}

// ---- loading (the worker)
// 1 when the library is there and g_fns is complete.
static int load(void) {
    if (plat_load(&g_ready)) return 1;
    plat_lock(&g_lock);
    int use_test = S.use_test;
    VoiceDevFns fns = S.test_fns;
    char dir[sizeof S.dir];
    memcpy(dir, S.dir, sizeof dir);
    plat_unlock(&g_lock);
    if (use_test) {
        g_fns = fns;
    } else {
        char path[1200];
        if (dir[0]) {
            size_t n = strlen(dir);
            snprintf(path, sizeof path, "%s%s%s", dir, dir[n - 1] == '/' || dir[n - 1] == '\\' ? "" : "/", PLAT_VOICE_LIB);
        } else if (!plat_home_path(path, sizeof path, PLAT_VOICE_LIB)) {
            return 0;
        }
        void *m = plat_dl_open(path);
        if (!m) {
            online_core_log("voice: %s not found (error %lu): no device lists or tests", PLAT_VOICE_LIB, plat_last_error());
            return 0;
        }
        mkwmp_voice_abi_fn abi = (mkwmp_voice_abi_fn)plat_dl_sym(m, "mkwmp_voice_abi");
        if (!abi || abi() != MKWMP_VOICE_ABI) {
            online_core_log("voice: %s has ABI %d, want %d: no device lists or tests", PLAT_VOICE_LIB, abi ? abi() : -1, MKWMP_VOICE_ABI);
            plat_dl_close(m);
            return 0;
        }
        memset(&fns, 0, sizeof fns);
#define SYM(f, name) *(void **)&fns.f = plat_dl_sym(m, name)
        SYM(abi, "mkwmp_voice_abi");
        SYM(devices_json, "mkwmp_voice_devices_json");
        SYM(test_api, "mkwmp_voice_test_api");
        SYM(test_mic, "mkwmp_voice_test_mic");
        SYM(test_chime, "mkwmp_voice_test_chime");
        SYM(test_level, "mkwmp_voice_test_level");
        SYM(test_status, "mkwmp_voice_test_status");
        SYM(test_stop, "mkwmp_voice_test_stop");
        SYM(peers, "mkwmp_voice_peers");
        SYM(room_state, "mkwmp_voice_room_state");
        SYM(status, "mkwmp_voice_status");
#undef SYM
        if (!fns.devices_json) {
            online_core_log("voice: %s lacks mkwmp_voice_devices_json: no device lists or tests", PLAT_VOICE_LIB);
            plat_dl_close(m);
            return 0;
        }
        g_fns = fns;
    }
    int tests = g_fns.test_api && g_fns.test_api() >= 1 && g_fns.test_mic && g_fns.test_chime && g_fns.test_level &&
                g_fns.test_status && g_fns.test_stop;
    plat_lock(&g_lock);
    S.test_api = tests;
    plat_unlock(&g_lock);
    online_core_log("voice: library loaded (%s)", tests ? "with device tests" : "an older one: no device tests");
    plat_store(&g_ready, 1);
    return 1;
}

// ---- the device lists
// A JSON string at p (its opening quote) into dst; \" \\ \/ \n \t and \uXXXX (UTF-8). Returns after the closing quote.
static const char *json_str(const char *p, char *dst, size_t cap) {
    size_t k = 0;
    if (cap) dst[0] = 0;
    if (!p || *p != '"') return p;
    for (p++; *p && *p != '"'; p++) {
        unsigned c = (unsigned char)*p;
        if (c == '\\' && p[1]) {
            p++;
            if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
                char hex[5] = {p[1], p[2], p[3], p[4], 0};
                c = (unsigned)strtoul(hex, NULL, 16);
                p += 4;
            } else {
                c = *p == 'n' ? '\n' : *p == 't' ? '\t' : (unsigned char)*p;
            }
        }
        if (c < 0x80) {
            if (k + 1 < cap) dst[k++] = (char)c;
        } else if (c < 0x800) {
            if (k + 2 < cap) dst[k++] = (char)(0xC0 | c >> 6), dst[k++] = (char)(0x80 | (c & 0x3F));
        } else if (k + 3 < cap) {
            dst[k++] = (char)(0xE0 | c >> 12), dst[k++] = (char)(0x80 | ((c >> 6) & 0x3F)), dst[k++] = (char)(0x80 | (c & 0x3F));
        }
    }
    if (cap) dst[k < cap ? k : cap - 1] = 0;
    return *p == '"' ? p + 1 : p;
}

// The list after `"key":[` as VoiceDevice entries. Returns how many.
int voicedev_parse_list(const char *json, const char *key, VoiceDevice *dst, int max) {
    char pat[24];
    snprintf(pat, sizeof pat, "\"%s\":[", key);
    const char *p = strstr(json, pat);
    int n = 0;
    if (!p) return 0;
    p += strlen(pat);
    while (*p && *p != ']' && n < max) {
        if (*p != '{') { p++; continue; }
        VoiceDevice d = {0};
        for (p++; *p && *p != '}';) {
            if (*p != '"') { p++; continue; }
            char k[16];
            p = json_str(p, k, sizeof k);
            while (*p == ' ' || *p == ':') p++;
            if (!strcmp(k, "id")) p = json_str(p, d.id, sizeof d.id);
            else if (!strcmp(k, "name")) p = json_str(p, d.name, sizeof d.name);
            else if (*p == '"') { char skip[8]; p = json_str(p, skip, sizeof skip); }
        }
        if (*p == '}') p++;
        if (d.id[0]) {
            if (!d.name[0]) snprintf(d.name, sizeof d.name, "%s", d.id);
            dst[n++] = d;
        }
    }
    return n;
}

static void job_refresh(void *arg) {
    (void)arg;
    static char json[24576];
    int ok = load();
    int n = ok ? g_fns.devices_json(json, (int)sizeof json) : -1;
    plat_lock(&g_lock);
    S.listing = 0;
    if (!ok) {
        S.lib = VOICEDEV_LIB_MISSING;
    } else {
        S.lib = VOICEDEV_LIB_READY;
        if (n > 0) {
            S.n_in = voicedev_parse_list(json, "inputs", S.in, VOICEDEV_MAX);
            S.n_out = voicedev_parse_list(json, "outputs", S.out, VOICEDEV_MAX);
            S.listed = 1;
        }
    }
    plat_unlock(&g_lock);
    changed();
}

static void on_core_stop(void);

int voicedev_refresh(void) {
    plat_lock(&g_lock);
    if (S.listing) { plat_unlock(&g_lock); return 1; }
    S.listing = 1;
    if (S.lib == VOICEDEV_LIB_UNKNOWN) S.lib = VOICEDEV_LIB_LOADING;
    int hook = !S.lib_stop_hooked;
    S.lib_stop_hooked = 1;
    plat_unlock(&g_lock);
    if (hook) online_core_on_stop(on_core_stop);
    if (online_core_post(job_refresh, NULL)) return 1;
    plat_lock(&g_lock);
    S.listing = 0;
    plat_unlock(&g_lock);
    return 0;
}

void voicedev_view(VoiceDevView *out) {
    plat_lock_shared(&g_lock);
    *out = (VoiceDevView){.lib = S.lib, .listed = S.listed, .listing = S.listing, .n_in = S.n_in, .n_out = S.n_out,
                          .test_api = S.test_api, .mic_wanted = S.mic_wanted, .hear_wanted = S.hear_wanted,
                          .test_busy = S.test_job, .n_mutes = S.n_mutes, .rev = S.rev};
    plat_unlock_shared(&g_lock);
}

int voicedev_device(int input, int i, VoiceDevice *out) {
    int ok = 0;
    plat_lock_shared(&g_lock);
    if (i >= 0 && i < (input ? S.n_in : S.n_out)) {
        *out = input ? S.in[i] : S.out[i];
        ok = 1;
    }
    plat_unlock_shared(&g_lock);
    return ok;
}

// ---- the tests
static int gain_setting(const char *key) {
    char v[16] = "";
    if (!online_core_setting_get(key, v, sizeof v) || !v[0]) return 100;
    int g = atoi(v);
    return g < 1 ? 1 : g > 100 ? 100 : g;
}

static void job_test(void *arg) {
    (void)arg;
    for (;;) {
        plat_lock(&g_lock);
        int gen = S.test_gen, mic = S.mic_wanted, hear = S.hear_wanted;
        plat_unlock(&g_lock);
        char in[VOICEDEV_ID] = "", out[VOICEDEV_ID] = "";
        online_core_setting_get("voice_input", in, sizeof in);
        online_core_setting_get("voice_output", out, sizeof out);
        int ig = gain_setting("voice_in_gain"), og = gain_setting("voice_out_gain");
        int ok = load() && plat_load(&g_ready) && g_fns.test_mic != NULL;
        int refused = 0;
        if (ok && mic) refused = !g_fns.test_mic(1, hear != 0, in, out, ig, og);
        else if (ok) g_fns.test_stop();
        plat_lock(&g_lock);
        if (!ok || refused) S.mic_wanted = S.hear_wanted = 0;   // the page shows the library's status of why
        int again = S.test_gen != gen;
        if (!again) S.test_job = 0;
        plat_unlock(&g_lock);
        changed();
        if (!again) return;
    }
}

static int queue_test(void) {
    plat_lock(&g_lock);
    S.test_gen++;
    int post = !S.test_job;
    S.test_job = 1;
    plat_unlock(&g_lock);
    if (!post) return 1;
    if (online_core_post(job_test, NULL)) return 1;
    plat_lock(&g_lock);
    S.test_job = 0;
    S.mic_wanted = S.hear_wanted = 0;
    plat_unlock(&g_lock);
    return 0;
}

int voicedev_mic_test(int on, int hear) {
    plat_lock(&g_lock);
    S.mic_wanted = on || hear;
    S.hear_wanted = on || hear ? hear != 0 : 0;
    plat_unlock(&g_lock);
    changed();
    return queue_test();
}

int voicedev_test_apply(void) {
    plat_lock(&g_lock);
    int on = S.mic_wanted;
    plat_unlock(&g_lock);
    return on ? queue_test() : 1;
}

static void job_chime(void *arg) {
    (void)arg;
    if (!load() || !g_fns.test_chime) return;
    char out[VOICEDEV_ID] = "";
    online_core_setting_get("voice_output", out, sizeof out);
    if (!g_fns.test_chime(out, gain_setting("voice_out_gain"))) { changed(); return; }
    // the engine the chime started keeps the microphone open: closed again once the chime is over, unless a test wants it
    for (int i = 0; i < 60 && (g_fns.test_status() & MKWMP_VOICE_TEST_CHIME); i++) plat_sleep_ms(50);
    plat_lock(&g_lock);
    int keep = S.mic_wanted || S.test_job;
    plat_unlock(&g_lock);
    if (!keep) g_fns.test_stop();
    changed();
}

int voicedev_chime(void) { return online_core_post(job_chime, NULL); }

int voicedev_test_status(void) {
    if (!plat_load(&g_ready) || !g_fns.test_status) return 0;
    return g_fns.test_status();
}

int voicedev_test_level(void) {
    if (!plat_load(&g_ready) || !g_fns.test_level) return 0;
    return g_fns.test_level();
}

void voicedev_test_end(void) {
    plat_lock(&g_lock);
    int was = S.mic_wanted || S.hear_wanted;
    S.mic_wanted = S.hear_wanted = 0;
    plat_unlock(&g_lock);
    if (plat_load(&g_ready) && g_fns.test_stop) g_fns.test_stop();   // at once: the microphone is not held for the queue
    if (was) queue_test();
}

static void on_core_stop(void) {
    plat_lock(&g_lock);
    S.mic_wanted = S.hear_wanted = 0;
    S.test_job = 0;
    S.listing = 0;
    plat_unlock(&g_lock);
    if (plat_load(&g_ready) && g_fns.test_stop) g_fns.test_stop();
}

// ---- the voice room
void voicedev_room(VoiceRoom *out) {
    memset(out, 0, sizeof *out);
    if (!plat_load(&g_ready)) return;
    if (g_fns.status) {
        int st = g_fns.status();
        out->subscribed = (st & MKWMP_VOICE_SUBSCRIBED) != 0, out->running = (st & MKWMP_VOICE_RUNNING) != 0;
        out->sending = (st & MKWMP_VOICE_SENDING) != 0, out->listen_only = (st & MKWMP_VOICE_LISTEN_ONLY) != 0;
    }
    if (g_fns.room_state) {
        mkwmp_voice_room room;
        if (g_fns.room_state(&room)) {
            out->known = 1;
            out->relay = room.relay;
            out->room_id = room.room_id;
        }
    }
    if (g_fns.peers) {
        mkwmp_voice_peer peers[VOICEDEV_PEERS_MAX];
        int n = g_fns.peers(peers, VOICEDEV_PEERS_MAX);
        if (n > VOICEDEV_PEERS_MAX) n = VOICEDEV_PEERS_MAX;
        for (int i = 0; i < n; i++)
            out->peer[out->n++] = (VoicePeer){.account = peers[i].account, .talking = peers[i].talking, .muted = peers[i].muted,
                                              .self = peers[i].self};
    }
}

// ---- mutes
enum { MUTE_KEYS = 3, PER_KEY = 22 };   // seatd.c's layout: 64 of "id:name" in settings of at most 1024 bytes

int voicedev_mutes(VoiceMute *out, int max) {
    plat_lock_shared(&g_lock);
    int n = S.n_mutes < max ? S.n_mutes : max;
    memcpy(out, S.mutes, (size_t)n * sizeof *out);
    plat_unlock_shared(&g_lock);
    return n;
}

int voicedev_is_muted(uint64_t account) {
    int found = 0;
    plat_lock_shared(&g_lock);
    for (int i = 0; i < S.n_mutes; i++) found |= S.mutes[i].account == account;
    plat_unlock_shared(&g_lock);
    return found;
}

static void job_mutes_read(void *arg) {
    (void)arg;
    VoiceMute list[VOICEDEV_MUTES_MAX];
    int n = 0;
    for (int k = 1; k <= MUTE_KEYS; k++) {
        char key[16], text[1100];
        snprintf(key, sizeof key, "mutes.%d", k);
        if (!online_core_setting_get(key, text, sizeof text)) continue;
        for (char *t = text, *next; t && *t && n < VOICEDEV_MUTES_MAX; t = next) {
            next = strchr(t, ',');
            if (next) *next++ = 0;
            char *colon = strchr(t, ':');
            if (colon) *colon++ = 0;
            unsigned long long id = strtoull(t, NULL, 10);
            if (!id) continue;
            list[n].account = id;
            snprintf(list[n++].name, sizeof list[0].name, "%s", colon && seatapi_name_ok(colon) ? colon : "");
        }
    }
    plat_lock(&g_lock);
    if (!S.mutes_job) {   // a write waiting is newer than the file
        memcpy(S.mutes, list, (size_t)n * sizeof list[0]);
        S.n_mutes = n;
    }
    plat_unlock(&g_lock);
    changed();
}

void voicedev_mutes_reload(void) { online_core_post(job_mutes_read, NULL); }

static void job_mutes_write(void *arg) {
    (void)arg;
    VoiceMute list[VOICEDEV_MUTES_MAX];
    plat_lock(&g_lock);
    int n = S.n_mutes;
    memcpy(list, S.mutes, (size_t)n * sizeof list[0]);
    S.mutes_job = 0;
    plat_unlock(&g_lock);
    for (int k = 0; k < MUTE_KEYS; k++) {
        char key[16], text[PER_KEY * 40 + 1] = "";
        size_t at = 0;
        for (int i = k * PER_KEY; i < n && i < (k + 1) * PER_KEY; i++)
            at += (size_t)snprintf(text + at, sizeof text - at, "%s%llu%s%s", at ? "," : "", (unsigned long long)list[i].account,
                                   list[i].name[0] ? ":" : "", list[i].name);
        snprintf(key, sizeof key, "mutes.%d", k + 1);
        online_core_setting_set(key, at ? text : NULL);
    }
}

static void job_mutes_forget(void *arg) {
    (void)arg;
    OnlineSnapshot s;
    online_core_snapshot(&s);
    if (s.acct.result != ACCOUNT_DELETED) return;   // the server refused, or could not be reached: everything stays
    plat_lock(&g_lock);
    S.n_mutes = 0;
    plat_unlock(&g_lock);
    job_mutes_write(NULL);
    changed();
}

void voicedev_mutes_forget(void) { online_core_post(job_mutes_forget, NULL); }

int voicedev_mute(uint64_t account, const char *name, int muted) {
    if (!account) return 0;
    plat_lock(&g_lock);
    int at = -1;
    for (int i = 0; i < S.n_mutes; i++)
        if (S.mutes[i].account == account) at = i;
    int ok = 1;
    if (muted && at < 0) {
        if (S.n_mutes == VOICEDEV_MUTES_MAX) ok = 0;
        else {
            S.mutes[S.n_mutes].account = account;
            snprintf(S.mutes[S.n_mutes].name, sizeof S.mutes[0].name, "%s", name && seatapi_name_ok(name) ? name : "");
            S.n_mutes++;
        }
    } else if (!muted && at >= 0) {
        S.mutes[at] = S.mutes[--S.n_mutes];
    } else {
        ok = 0;   // no change
    }
    int post = ok && !S.mutes_job;
    if (ok) S.mutes_job = 1;
    plat_unlock(&g_lock);
    if (!ok) return (at >= 0) == (muted != 0);   // already so counts as done
    changed();
    if (post && !online_core_post(job_mutes_write, NULL)) {
        plat_lock(&g_lock);
        S.mutes_job = 0;
        plat_unlock(&g_lock);
        return 0;
    }
    return 1;
}

// ---- accounts
uint64_t voicedev_account_of(const char *name) {
    char key[11 + 4 * SEATAPI_NAME_MAX + 1] = "mkwmp-user/";
    size_t n = 11;
    for (; name && *name && n < sizeof key; name++) key[n++] = *name >= 'A' && *name <= 'Z' ? (char)(*name + 32) : *name;
    uint8_t id[16];
    uuid5(kUuidNamespaceUrl, key, n, id);
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = v << 8 | id[i];
    v &= 0x7fffffffffffffffull;
    return v ? v : 1;
}
