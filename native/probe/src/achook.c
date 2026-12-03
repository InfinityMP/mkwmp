#include "achook.h"

#include "anticheat.h"
#include "config.h"
#include "guesthook.h"
#include "kartrace.h"
#include "launcher.h"
#include "log.h"
#include "plat.h"
#include "roster.h"
#include "rosterhook.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

enum {
    KARTS = 32,
    FULL_MS = 1000,     // a controller is decoded in full (player, kart, actor, player table) this often
    GAP_MS = 5000,      // no kart updated for this long: the race is over
    MATCH_MS = 200,     // the match marker is looked at this often
    MAP_MS = 1000,      // race players without a member are looked up this often
    DEBUG_MS = 10000,   // Debug mode: a "now" line per kart this often
    HOLD = 16,          // flags waiting for their player's member
    QUEUE = 16,         // flags waiting for the sender
    MISSING_MAX = 3,    // this many 404s: a launcher without the route, nothing more is sent
    STATIONS_MAX = 64,
    KEY_EARLY = 600,    // a match marker this early in a race names it; later, the next one
};
enum { WHO_UNKNOWN, WHO_MEMBER, WHO_NONE };

static const struct game_addrs *g_a;
static int g_debug;
static uint64_t g_orig_use, g_orig_owner;

// ---- the race: the game's threads try for it, never wait --------------------------------------------------------
static volatile int32_t g_lock;
static int lock_try(void) { return plat_cas(&g_lock, 1, 0) == 0; }
static int lock_spin(void) {
    for (int i = 0; i < 4000; i++)
        if (lock_try()) return 1;
    return 0;
}
static void unlock(void) { plat_xchg(&g_lock, 0); }

static struct ac_race g_race;
static struct kart_rd g_rd = {.fn = plat_mem_readable};
static struct slot {
    uint64_t ctrl, kart, actor, full_ms, seen_ms, debug_ms;
    int32_t player;
    int8_t lap;
    uint8_t local, said;
} g_k[KARTS];
static struct who {
    uint8_t state, local;
    char uid[ROSTER_UID_CAP];
    char name[ROSTER_NAME_CAP];
} g_who[AC_PLAYERS];
static struct ac_flag g_hold[HOLD];
static int g_nhold, g_dropped;
static uint64_t g_last_ms, g_next_map, g_next_match;
static uint32_t g_seq, g_races;
static volatile int32_t g_lost_items;
static char g_key[ROSTER_KEY_CAP], g_next_key[ROSTER_KEY_CAP];
static RosterRow g_rows[ROSTER_MAX];

// Guest reads through the readability cache (under g_lock)
struct rx { uint64_t now; int ok; };
static void get(struct rx *x, uint64_t addr, void *dst, size_t n) {
    if (x->ok && addr && kart_rd_ok(&g_rd, (const void *)(uintptr_t)addr, n, x->now)) {
        memcpy(dst, (const void *)(uintptr_t)addr, n);
        return;
    }
    x->ok = 0;
    memset(dst, 0, n);
}
static uint64_t ptr(struct rx *x, uint64_t a) { uint64_t v; get(x, a, &v, 8); return v; }
static int32_t i32(struct rx *x, uint64_t a) { int32_t v; get(x, a, &v, 4); return v; }
static uint32_t u32(struct rx *x, uint64_t a) { uint32_t v; get(x, a, &v, 4); return v; }
static float f32(struct rx *x, uint64_t a) { float v; get(x, a, &v, 4); return v; }
static uint8_t u8(struct rx *x, uint64_t a) { uint8_t v; get(x, a, &v, 1); return v; }

// The event objects of the item hooks, before the lock: the last 64 KB block found readable (one atomic word)
static volatile int64_t g_ev_block = -1;
static int ev_readable(uint64_t addr, size_t n) {
    if (addr < 0x10000) return 0;
    uint64_t block = addr & ~0xffffull;
    if ((int64_t)block == plat_load(&g_ev_block) && (addr & 0xffff) + n <= 0x10000) return 1;
    size_t m = plat_mem_readable((const void *)(uintptr_t)addr);
    if (m < n) return 0;
    if (addr + m >= block + 0x10000) plat_store(&g_ev_block, (int64_t)block);
    return 1;
}
static uint32_t ev_hash(const struct game_addrs *a, uint64_t ev) {
    uint32_t h = 0;
    if (ev && ev_readable(ev + a->al.ev_hash, 4)) memcpy(&h, (const void *)(uintptr_t)(ev + a->al.ev_hash), 4);
    return h;
}

// ---- the sender: its own thread, so the game's never waits for the launcher -------------------------------------
typedef struct {
    struct ac_flag f;
    char uid[ROSTER_UID_CAP], name[ROSTER_NAME_CAP], race[ROSTER_KEY_CAP + 16];
} Item;
static Item g_queue[QUEUE];
static int g_head, g_count;
static PlatLock g_qlock = PLAT_LOCK_INIT;
static PlatEvent *g_wake;
static volatile int32_t g_off;   // nobody to tell
static AcSink g_sink;            // native mode: the mod's own lobby and toasts, not a launcher

void ac_set_sink(AcSink sink) { g_sink = sink; }

static void enqueue(const struct ac_flag *f, const struct who *w) {
    if (plat_load(&g_off) || !g_wake) return;
    plat_lock(&g_qlock);
    if (g_count < QUEUE) {
        Item *it = &g_queue[(g_head + g_count++) % QUEUE];
        it->f = *f;
        memcpy(it->uid, w->uid, sizeof it->uid);
        memcpy(it->name, w->name, sizeof it->name);
        if (g_key[0]) snprintf(it->race, sizeof it->race, "%s", g_key);
        else snprintf(it->race, sizeof it->race, "local-%u", g_races + 1);
    }
    plat_unlock(&g_qlock);
    plat_event_set(g_wake);
}

// The body of POST /local/v1/race/flag (LAUNCHER_API.md "Cheat checks"); -1 when it does not fit
static int flag_json(const Item *it, char *out, size_t cap) {
    static char uid[6 * ROSTER_UID_CAP + 1], name[6 * ROSTER_NAME_CAP + 1], detail[6 * AC_DETAIL + 1],
        race[6 * (ROSTER_KEY_CAP + 16) + 1];
    if (roster_json_escape(it->uid, uid, sizeof uid) < 0 || roster_json_escape(it->name, name, sizeof name) < 0 ||
        roster_json_escape(it->f.detail, detail, sizeof detail) < 0 ||
        roster_json_escape(it->race, race, sizeof race) < 0)
        return -1;
    const struct ac_flag *f = &it->f;
    int n = snprintf(out, cap,
                     "{\"uid\":\"%s\",\"name\":\"%s\",\"rule\":\"%s\",\"level\":\"%s\",\"item\":%d,\"itemName\":\"%s\","
                     "\"count\":%d,\"limit\":%d,\"seconds\":%d,\"speed\":%.3f,\"bound\":%.3f,\"frame\":%u,"
                     "\"detail\":\"%s\",\"race\":\"%s\"}",
                     uid, name, ac_rule_name(f->rule), ac_level_name(f->level), f->kind, ac_kind_name(f->kind),
                     f->count, f->limit, f->seconds, (double)f->speed, (double)f->bound, f->frame, detail, race);
    return n > 0 && (size_t)n < cap ? n : -1;
}

static void sender(void *arg) {
    (void)arg;
    static Item it;
    static char json[8 * ROSTER_UID_CAP + 2048];
    int last = -2, missing = 0;
    for (;;) {
        int have = 0;
        plat_lock(&g_qlock);
        if (g_count) {
            it = g_queue[g_head];
            g_head = (g_head + 1) % QUEUE, g_count--;
            have = 1;
        }
        plat_unlock(&g_qlock);
        if (!have) { plat_event_wait(g_wake, PLAT_FOREVER); continue; }
        if (plat_load(&g_off)) continue;
        AcSink sink = g_sink;
        if (sink) {   // native mode: marked in the mod's own Current Lobby, said by the runtime's toasts
            const struct ac_flag *f = &it.f;
            AcFlagOut flag = {.uid = it.uid, .name = it.name, .rule = ac_rule_name(f->rule), .high = f->level == AC_HIGH,
                              .item = f->kind, .item_name = ac_kind_name(f->kind), .count = f->count, .limit = f->limit,
                              .seconds = f->seconds, .speed = (double)f->speed, .bound = (double)f->bound, .frame = f->frame,
                              .detail = f->detail, .race = it.race};
            if (last != -3) last = -3, mkwmp_log("anticheat: the mod takes the flags itself (Current Lobby)");
            sink(&flag);
            continue;
        }
        if (mkwmp_config()->direct) {
            plat_store(&g_off, 1);
            mkwmp_log("anticheat: no MKWMP launcher runs this game: flags stay in this log");
            continue;
        }
        if (flag_json(&it, json, sizeof json) < 0) continue;
        char buf[512];
        const char *body;
        int st = launcher_request_json("POST", "/local/v1/race/flag", json, buf, sizeof buf, &body);
        missing = st == 404 ? missing + 1 : 0;
        if (st == -1 || missing >= MISSING_MAX) {
            plat_store(&g_off, 1);
            mkwmp_log(st == -1 ? "anticheat: no launcher to tell: flags stay in this log"
                               : "anticheat: this launcher has no cheat checks (HTTP 404): flags stay in this log");
        } else if (st != last) {
            if (st == 204 || st == 200) mkwmp_log("anticheat: the launcher takes the flags");
            else mkwmp_log("anticheat: the launcher did not take a flag (HTTP %d; 0: not reachable)", st);
        }
        last = st;
    }
}

// ---- who a race player is (research §1.3: entry -> net index -> aid; member -> station (sid, lid) -> aid) ---------
static void map_players(const struct game_addrs *a, uint64_t now) {
    int need = 0;
    for (int p = 0; p < AC_PLAYERS; p++) need |= g_race.p[p].seen && g_who[p].state == WHO_UNKNOWN;
    if (!need) return;
    int rows = roster_rows(g_rows, ROSTER_MAX);
    if (rows <= 0) return;   // offline, or no roster: nobody to name
    const struct kart_layout *K = &a->kl;
    const struct ac_layout *L = &a->al;
    struct rx x = {now, 1};
    uint64_t hdr = ptr(&x, ptr(&x, ptr(&x, ptr(&x, ptr(&x, ptr(&x, a->kart_ptable_g) + 0xc0) + 8)) + 8));
    uint32_t count = u32(&x, hdr + K->t_count);
    uint64_t items = ptr(&x, hdr + K->t_items);
    uint64_t tab = ptr(&x, ptr(&x, ptr(&x, a->ac_net_g) + L->net_tab) + L->net_tab2);
    uint32_t ncount = u32(&x, tab + L->net_count);
    uint64_t nitems = ptr(&x, tab + L->net_items);
    uint64_t list = ptr(&x, ptr(&x, ptr(&x, a->ac_st_g) + L->st_a) + L->st_list);
    int32_t scount = i32(&x, list + L->st_count);
    uint64_t sitems = ptr(&x, list + L->st_items);
    if (!x.ok || !items || !nitems || !sitems) return;
    if (scount > STATIONS_MAX) scount = STATIONS_MAX;
    uint8_t row_aid[ROSTER_MAX];
    for (int r = 0; r < rows; r++) {
        row_aid[r] = 0xff;
        if (!g_rows[r].sid) continue;
        for (int s = 0; s < scount; s++) {
            struct rx y = {now, 1};
            uint64_t st = ptr(&y, sitems + 8ull * (uint64_t)s);
            uint64_t sid = ptr(&y, st + L->st_sid);
            uint8_t lid = u8(&y, st + L->st_lid), aid = u8(&y, st + L->st_aid);
            if (y.ok && sid == g_rows[r].sid && lid == g_rows[r].lid) { row_aid[r] = aid; break; }
        }
    }
    for (int p = 0; p < AC_PLAYERS; p++) {
        struct who *w = &g_who[p];
        if (!g_race.p[p].seen || w->state != WHO_UNKNOWN || (uint32_t)p >= count) continue;
        struct rx y = {now, 1};
        uint64_t e = items + (uint64_t)p * K->t_size;
        int32_t net = i32(&y, e + L->t_net), tl = i32(&y, e + K->t_local);
        if (!y.ok) continue;
        if (net < 0) { w->state = WHO_NONE; continue; }   // a CPU, or a player with no station
        uint8_t aid = u8(&y, nitems + (uint64_t)((uint32_t)net < ncount ? (uint32_t)net : 0u) * L->net_size);
        if (!y.ok || aid == 0xff) continue;
        for (int r = 0; r < rows; r++) {
            if (row_aid[r] != aid) continue;
            w->state = WHO_MEMBER;
            w->local = g_rows[r].local || tl >= 0;
            memcpy(w->uid, g_rows[r].uid, sizeof w->uid);
            memcpy(w->name, g_rows[r].name, sizeof w->name);
            break;
        }
    }
}

// ---- flags out ----------------------------------------------------------------------------------------------------
static void dispatch(const struct ac_flag *f, int held) {
    struct who *w = &g_who[f->player];
    if (w->state == WHO_UNKNOWN) {
        if (held) return;
        if (g_nhold < HOLD) g_hold[g_nhold++] = *f;
        else g_dropped++;
        return;
    }
    if (w->state == WHO_MEMBER && !w->local && w->uid[0]) {
        enqueue(f, w);
        if (held || g_debug) mkwmp_log("anticheat: p%d %s %s sent to the launcher", f->player, ac_rule_name(f->rule),
                                       ac_level_name(f->level));
    } else {
        mkwmp_log("anticheat: p%d %s %s not sent: %s", f->player, ac_rule_name(f->rule), ac_level_name(f->level),
                  w->state == WHO_MEMBER ? "this PC's player" : "a CPU or a player with no station");
    }
}

static void flush(void) {
    for (int i = 0; i < g_nhold;) {
        if (g_who[g_hold[i].player].state == WHO_UNKNOWN) { i++; continue; }
        struct ac_flag f = g_hold[i];
        g_hold[i] = g_hold[--g_nhold];
        dispatch(&f, 1);
    }
    struct ac_flag f[8];
    int n;
    while ((n = ac_take(&g_race, f, 8)) > 0)
        for (int i = 0; i < n; i++) {
            // counts and race player indexes only: the log goes into bug reports
            mkwmp_log("anticheat: p%d %s %s: %s (race frame %u)", f[i].player, ac_rule_name(f[i].rule),
                      f[i].level == AC_HIGH ? "HIGH" : "low", f[i].detail, f[i].frame);
            dispatch(&f[i], 0);
        }
}

// ---- races --------------------------------------------------------------------------------------------------------
static void race_end(const char *why, int clock_bad) {
    int karts = 0, members = 0, none = 0;
    for (int p = 0; p < AC_PLAYERS; p++) {
        karts += g_race.p[p].seen;
        members += g_who[p].state == WHO_MEMBER;
        none += g_who[p].state == WHO_NONE;
    }
    if (karts) {
        char line[700];
        ac_race_summary(&g_race, line, sizeof line);
        int32_t lost = plat_xchg(&g_lost_items, 0);
        mkwmp_log("anticheat: race %u over (%s): %s; %d lobby members named, %d CPU or no station%s%s", g_races + 1,
                  why, line, members, none, g_nhold + g_dropped ? ", flags of unnamed players dropped" : "",
                  lost ? ", item uses missed (busy)" : "");
        if (g_debug) {
            static char buf[2048];
            for (int p = 0; p < AC_PLAYERS; p++)
                if (ac_player_summary(&g_race, p, buf, sizeof buf)) mkwmp_log("anticheat: trace %s", buf);
        }
        g_races++;
    }
    ac_race_reset(&g_race);
    g_race.clock_bad = clock_bad;
    memset(g_who, 0, sizeof g_who);
    for (int i = 0; i < KARTS; i++) g_k[i].kart = 0, g_k[i].full_ms = 0, g_k[i].said = 0, g_k[i].lap = -2;
    g_nhold = g_dropped = 0;
    memcpy(g_key, g_next_key, sizeof g_key);
    g_next_key[0] = 0;
}

// A match marker names the race it starts (or the next one when it came late); a gap ends a race
static void race_check(uint64_t now) {
    if (now >= g_next_match) {
        g_next_match = now + MATCH_MS;
        char key[ROSTER_KEY_CAP];
        uint32_t seq = roster_match_seq(key);
        if (seq != g_seq) {
            g_seq = seq;
            int running = g_last_ms && now - g_last_ms <= GAP_MS;
            if (running && g_race.frame < KEY_EARLY) memcpy(g_key, key, sizeof g_key);
            else memcpy(g_next_key, key, sizeof g_next_key);
            if (g_debug) mkwmp_log("anticheat: a match marker at race frame %u", running ? g_race.frame : 0);
        }
    }
    if (g_last_ms && now - g_last_ms > GAP_MS) race_end("no kart updated for 5 s", 0);
}

static struct slot *slot_of(uint64_t ctrl, uint64_t now) {
    struct slot *free = NULL;
    for (int i = 0; i < KARTS; i++) {
        struct slot *k = &g_k[i];
        if (k->ctrl == ctrl) return k;
        if (!free && (!k->ctrl || now - k->seen_ms > 10000)) free = k;
    }
    if (!free) return NULL;
    memset(free, 0, sizeof *free);
    free->ctrl = ctrl;
    free->player = -1;
    free->lap = -2;
    return free;
}

static void refresh(const struct game_addrs *a, struct slot *k, uint64_t now) {
    struct kart_snap s;
    k->full_ms = now;
    if (!kart_read(&a->kl, a->kart_path_g, a->kart_ptable_g, a->kart_pos_g, &g_rd, k->ctrl, 1, now, &s) ||
        !s.kart_ok || !s.kart || s.player < 0 || s.player >= AC_PLAYERS) {
        k->kart = 0;
        return;
    }
    int local = s.tbl_ok && s.t_local >= 0;
    // this PC's laps started over without a gap: another race (its clock is not trusted)
    if (local && s.lap_ok && k->lap > 0 && s.lap < k->lap && g_race.frame > KEY_EARLY) {
        race_end("the laps started over", 1);
        k = slot_of(s.ctrl, now);
        if (!k) return;
        k->seen_ms = now;
        k->full_ms = now;
    }
    if (s.lap_ok && local) k->lap = s.lap;
    k->kart = s.kart, k->actor = s.actor, k->player = s.player, k->local = (uint8_t)local;
    if (s.tbl_ok) g_race.mode = s.mode;
}

static int sample(const struct game_addrs *a, struct slot *k, uint64_t now, struct ac_sample *s) {
    const struct ac_layout *L = &a->al;
    memset(s, 0, sizeof *s);
    s->ms = now;
    s->cc = -1;
    struct rx x = {now, 1};
    if (i32(&x, k->kart + L->k_player) != k->player || !x.ok) return 0;
    uint64_t vm = ptr(&x, k->kart + L->k_vm);
    if (!x.ok || !vm) return 0;
    float pos[3];
    get(&x, ptr(&x, vm + L->vm_pos), pos, sizeof pos);
    if (x.ok) memcpy(s->pos, pos, sizeof pos);
    else s->flags |= AC_F_NOPOS;
    x.ok = 1;
    float v[3];
    get(&x, vm + L->vm_vel, v, sizeof v);
    uint8_t vf = u8(&x, vm + L->vm_flags);
    float top = f32(&x, vm + L->vm_top), mul = f32(&x, vm + L->vm_top_mul);
    int32_t cc = i32(&x, vm + L->vm_cc);
    if (x.ok) {
        s->vel = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        s->top = top, s->top_mul = mul, s->cc = cc;
        if (vf & 2) s->flags |= AC_F_GLIDE;
    }
    x.ok = 1;
    uint64_t act = ptr(&x, vm + L->vm_action);
    uint32_t af = u32(&x, act + L->act_flags);
    int32_t star = i32(&x, act + L->act_star);
    if (x.ok) {
        if (af & 16) s->flags |= AC_F_KILLER;
        if (af & 2) s->flags |= AC_F_STATE1;
        if (af & 1) s->flags |= AC_F_STATE0;
        uint64_t dash = ptr(&x, act + L->act_dash);
        int32_t frames = i32(&x, dash + L->dash_frames), level = i32(&x, dash + L->dash_level);
        if (x.ok) s->dash_frames = frames, s->dash_level = level, s->star = star;
        else s->flags |= AC_F_NODASH;
    } else {
        s->flags |= AC_F_NODASH;
    }
    x.ok = 1;
    int32_t st = i32(&x, k->actor + a->kl.a_state);
    if (x.ok && st >= 7 && st <= 11) s->flags |= AC_F_RESPAWN;
    return 1;
}

static void debug_line(const char *what, const struct slot *k, const struct ac_sample *s) {
    mkwmp_log("anticheat: kart p%d %s %s: race frame %u pos %.1f,%.1f,%.1f vel %.3f top %.3f x %.3f cc %d dash L%d "
              "F%d star %d flags %#x",
              k->player, k->local ? "LOCAL" : "remote", what, g_race.frame, (double)s->pos[0], (double)s->pos[1],
              (double)s->pos[2], (double)s->vel, (double)s->top, (double)s->top_mul, s->cc, s->dash_level,
              s->dash_frames, s->star, s->flags);
}

static void kart_update(const struct game_addrs *a, uint64_t ctrl, uint64_t now) {
    race_check(now);
    g_last_ms = now;
    struct slot *k = slot_of(ctrl, now);
    if (!k) return;
    k->seen_ms = now;
    if (!k->kart || now - k->full_ms >= FULL_MS) refresh(a, k, now);
    if (!k->kart || k->player < 0 || k->player >= AC_PLAYERS) return;
    struct ac_sample s;
    if (!sample(a, k, now, &s)) { k->kart = 0; return; }   // decoded again at its next update
    ac_tick(&g_race, k->player, k->local, &s);
    if (g_debug && (!k->said || now - k->debug_ms >= DEBUG_MS)) {
        debug_line(k->said ? "now" : "first update", k, &s);
        k->said = 1;
        k->debug_ms = now;
    }
    if (now >= g_next_map) {
        g_next_map = now + MAP_MS;
        map_players(a, now);
    }
    flush();
}

static volatile int32_t g_ac_online;        // npln.c says: online now (only online races are checked)
static volatile int32_t g_ac_enabled = 1;   // the player's switch (Options > Anti-cheat, "Real-time anti-cheat")

void ac_set_online(int on) { plat_xchg(&g_ac_online, on ? 1 : 0); }

void ac_set_enabled(int on) {
    int32_t was = plat_xchg(&g_ac_enabled, on ? 1 : 0);
    if (was != (on ? 1 : 0))
        mkwmp_log(on ? "anticheat: real-time checks turned on by the player"
                     : "anticheat: real-time checks turned off by the player: no kart or item use is read");
}

int ac_enabled(void) { return plat_load(&g_ac_enabled) != 0; }

// Online and the player's switch on: the karts and item uses are read
static int reading(void) { return g_ac_online && g_ac_enabled; }

void ac_kart(uint64_t x0, int racing_pc) {
    const struct game_addrs *a = g_a;
    if (!a || !reading() || !lock_try()) return;
    uint64_t now = plat_ms();
    uint64_t ctrl = kart_ctrl_of_entry(&g_rd, x0, racing_pc, a->kart_racing, now);
    if (ctrl) kart_update(a, ctrl, now);
    unlock();
}

// ---- the item hooks -----------------------------------------------------------------------------------------------
static void item_used(const struct game_addrs *a, uint64_t comp) {
    if (!lock_spin()) { plat_inc(&g_lost_items); return; }
    uint64_t now = plat_ms();
    race_check(now);
    const struct ac_layout *L = &a->al;
    struct rx x = {now, 1};
    uint64_t kart = ptr(&x, comp + L->c_kart);
    int32_t player = i32(&x, kart + L->k_player), kind = i32(&x, kart + L->k_item);
    uint32_t evf = u32(&x, kart + L->k_evflags);
    if (x.ok && player >= 0 && player < AC_PLAYERS) {
        ac_item(&g_race, player, kind);
        if (g_debug)
            mkwmp_log("anticheat: item p%d kind %d (%s) at race frame %u (event flags %#x)", player, kind,
                      ac_kind_name(kind), g_race.frame, evf);
        if (now >= g_next_map) {
            g_next_map = now + MAP_MS;
            map_players(a, now);
        }
        flush();
    }
    unlock();
}

// Vehicle_ItemUse, any kart: the original first (it stores the kind), then the kart is read
static void hook_use(Cpu *c) {
    const struct game_addrs *a = g_a;
    uint64_t comp = c->x[0];
    uint32_t hash = a && reading() ? ev_hash(a, c->x[1]) : 0;   // offline or off: nothing read, the call only passes on
    guesthook_original(c, g_orig_use);
    if (a && hash == a->ac_ev_item_use) item_used(a, comp);
}

// Debug mode: the item owner's events (obtains, uses), for the trace (research §8 question 1)
static void hook_owner(Cpu *c) {
    const struct game_addrs *a = g_a;
    uint64_t owner = c->x[0];
    uint32_t hash = a && reading() ? ev_hash(a, c->x[1]) : 0;
    guesthook_original(c, g_orig_owner);
    if (!a) return;
    const char *what = hash == a->ac_ev_get_item ? "GetItem" : hash == a->ac_ev_slot_decide ? "SlotDecide"
                       : hash == a->ac_ev_use ? "Use" : hash == a->ac_ev_thunder_use ? "ThunderUse" : NULL;
    if (!what || !lock_spin()) return;
    const struct ac_layout *L = &a->al;
    struct rx x = {plat_ms(), 1};
    int32_t player = i32(&x, ptr(&x, ptr(&x, ptr(&x, owner + L->own_actor) + L->own_comp) + L->own_info) + L->own_player);
    if (x.ok && player >= 0 && player < AC_PLAYERS) {
        if (hash == a->ac_ev_get_item || hash == a->ac_ev_slot_decide) ac_obtain(&g_race, player, 0, 0);
        mkwmp_log("anticheat: owner p%d %s at race frame %u", player, what, g_race.frame);
    }
    unlock();
}

// ---- install ------------------------------------------------------------------------------------------------------
int ac_active(void) { return g_a != NULL; }

int ac_install(const struct game_addrs *a) {
    static int tried;
    if (tried) return g_a != NULL;
    tried = 1;
    char v[8] = "";
    if (plat_getenv("MKWMP_NO_ANTICHEAT", v, sizeof v) && !strcmp(v, "1")) {
        mkwmp_log("anticheat: off (MKWMP_NO_ANTICHEAT=1)");
        return 0;
    }
    if (!a || !a->ac_use_slot) {
        mkwmp_log("anticheat: off: this game build has no addresses for the cheat checks (1.8.0 and 1.9.0 only)");
        return 0;
    }
    if (!g_rt.call || (!g_rt.host_fn_at && !g_rt.call_original) || !game_guard_anticheat(a, 0)) {
        mkwmp_log("anticheat: guard mismatch: the cheat checks are off");
        return 0;
    }
    g_debug = plat_getenv("MKWMP_TRACE_EDGES", v, sizeof v) && !strcmp(v, "1");
    ac_race_reset(&g_race);
    for (int i = 0; i < KARTS; i++) g_k[i].lap = -2;
    g_wake = plat_event_new(0);
    if (!g_wake) {
        mkwmp_log("anticheat: no event for the sender: the cheat checks are off");
        return 0;
    }
    g_a = a;   // before the hooks go in: they may run at once
    if (!guesthook_vtable(a->ac_use_slot, 0, hook_use, &g_orig_use)) {
        g_a = NULL;
        mkwmp_log("anticheat: the item-use handler could not be hooked: the cheat checks are off");
        return 0;
    }
    int owner = 0;
    if (g_debug && game_guard_anticheat(a, 1)) owner = guesthook_vtable(a->ac_owner_slot, 0, hook_owner, &g_orig_owner);
    if (!plat_thread_start(sender, NULL)) {
        plat_store(&g_off, 1);   // the checks run, the flags stay in the log
        mkwmp_log("anticheat: no thread for the sender: flags stay in this log");
    }
    mkwmp_log("anticheat: on: item uses and kart speeds of every race player are checked (read only)%s",
              g_debug ? owner ? "; Debug mode: per-race trace, item owner events" : "; Debug mode: per-race trace"
                      : "");
    return 1;
}
