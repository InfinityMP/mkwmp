// The cheat checks' game side (achook.h) against a fake game laid out with the 1.8.0 row's offsets: four race players
// (this PC's, a lobby member, a CPU, another member), their karts, vehicle moves and boost state, the net table and
// the Pia stations that name them; a fake runtime (g_rt.call runs a C stand-in of the item-use handler, g_rt.host_fn_at
// takes the hook), a fake roster (roster_rows, roster_match_seq) and a fake launcher (launcher_request_json keeps the
// bodies). Checks: the guards, the item and speed flags reach the launcher with the member's id and name, nothing for
// this PC's player or a CPU, once per rule, the log holds no id and no name, nothing is written to the game.
//
//   $zig = "C:\Users\alcmo\tools\zig-x86_64-windows-0.15.2\zig.exe"; $s = "native\probe\src"; $n = "npln\mod-core\src"
//   & $zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra -Werror -I$n -I$n\online -o scratch\test_achook.exe `
//       native\probe\tests\test_achook.c $s\achook.c $s\anticheat.c $s\kartrace.c $s\roster.c $s\gameaddrs.c `
//       $s\guesthook.c $s\log.c $n\plat_win.c
//   scratch\test_achook.exe
#undef NDEBUG
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "../src/achook.h"
#include "../src/anticheat.h"
#include "../src/config.h"
#include "../src/gameaddrs.h"
#include "../src/guesthook.h"
#include "../src/log.h"
#include "../src/plat.h"
#include "../src/roster.h"
#include "../src/rosterhook.h"

RtApi g_rt;

enum { FN_USE = 0x4000, FN_DISPATCH = 0x5000, FN_RACING = 0x6000, P = 4, BODIES = 32 };

static _Alignas(16) uint8_t arena[1 << 18];
static size_t used;
static uint8_t *take(size_t n) { uint8_t *p = arena + used; used += (n + 15) & ~(size_t)15; assert(used <= sizeof arena); return p; }
static uint64_t host(const void *p) { return (uint64_t)(uintptr_t)p; }
static void put64(uint8_t *at, uint64_t v) { memcpy(at, &v, 8); }
static void putp(uint8_t *at, const void *p) { put64(at, host(p)); }
static void put32(uint8_t *at, uint32_t v) { memcpy(at, &v, 4); }
static void putf(uint8_t *at, float v) { memcpy(at, &v, 4); }

static struct game_addrs A;
static uint64_t g_use_slot;
static uint32_t g_guard_word = 0x0badf00d;
static struct { uint8_t *ctrl, *comp, *kart, *vm, *pos, *act, *dash, *actor; float x; } K[P];

// ---- the fake roster and launcher ---------------------------------------------------------------------------------
static RosterRow g_rows[3];
static int g_nrows;
static uint32_t g_seq;
int roster_rows(RosterRow *out, int max) {
    int n = g_nrows < max ? g_nrows : max;
    memcpy(out, g_rows, (size_t)n * sizeof out[0]);
    return g_nrows ? n : -1;
}
uint32_t roster_match_seq(char key[ROSTER_KEY_CAP]) {
    if (key) snprintf(key, ROSTER_KEY_CAP, "%u_1_2_3_abc", 7000u + g_seq);
    return g_seq;
}

static MkwmpConfig g_cfg;
const MkwmpConfig *mkwmp_config(void) { return &g_cfg; }
static PlatLock g_body_lock = PLAT_LOCK_INIT;
static char g_bodies[BODIES][8192];
static volatile int32_t g_body_count;
int launcher_request_json(const char *method, const char *path, const char *json, char *buf, size_t cap,
                          const char **body) {
    assert(!strcmp(method, "POST") && !strcmp(path, "/local/v1/race/flag") && json && cap);
    plat_lock(&g_body_lock);
    int at = g_body_count;
    assert(at < BODIES && strlen(json) < sizeof g_bodies[0]);
    strcpy(g_bodies[at], json);
    plat_store(&g_body_count, at + 1);
    plat_unlock(&g_body_lock);
    buf[0] = 0;
    *body = buf;
    return 204;
}
static int bodies_with(const char *a, const char *b, const char *c) {
    int n = 0;
    plat_lock(&g_body_lock);
    for (int i = 0; i < g_body_count; i++)
        n += strstr(g_bodies[i], a) && (!b || strstr(g_bodies[i], b)) && (!c || strstr(g_bodies[i], c));
    plat_unlock(&g_body_lock);
    return n;
}
static void wait_bodies(int want) {
    for (uint64_t until = plat_ms() + 3000; plat_load(&g_body_count) < want && plat_ms() < until;) plat_sleep_ms(5);
}

// ---- the fake runtime ---------------------------------------------------------------------------------------------
static struct { uint64_t addr; GuestFn fn; } g_hooks[4];
static int g_hook_count, g_handler_calls, g_next_kind;
static int fake_host_fn_at(uint64_t addr, GuestFn fn) {
    assert(g_hook_count < 4);
    g_hooks[g_hook_count].addr = addr, g_hooks[g_hook_count].fn = fn;
    g_hook_count++;
    return 1;
}
// The vehicle's handler, as 0x76b420 does it for Vehicle_ItemUse: the kind used into kart+0x48c, bit 14 of +0x240
static uint64_t fake_call(Cpu *c, uint64_t fn, int n, ...) {
    assert(n == 0 && fn == FN_USE);
    g_handler_calls++;
    uint8_t *kart;
    memcpy(&kart, (uint8_t *)(uintptr_t)c->x[0] + A.al.c_kart, 8);
    uint32_t hash;
    memcpy(&hash, (uint8_t *)(uintptr_t)c->x[1] + 4, 4);
    if (hash == 0x23e1ee3f) {
        put32(kart + A.al.k_item, (uint32_t)g_next_kind);
        uint32_t f;
        memcpy(&f, kart + A.al.k_evflags, 4);
        put32(kart + A.al.k_evflags, f | 0x4000);
    }
    c->x[0] = 0x9999;
    return c->x[0];
}
static void use_item(int player, int kind, uint32_t hash) {
    static uint8_t event[0x40];
    put32(event + 4, hash);
    g_next_kind = kind;
    Cpu c;
    memset(&c, 0, sizeof c);
    c.x[0] = host(K[player].comp), c.x[1] = host(event);
    for (int i = 0; i < g_hook_count; i++)
        if (g_hooks[i].addr == g_use_slot) {
            g_hooks[i].fn(&c);
            assert(c.x[0] == 0x9999);   // the game's own result
            return;
        }
    assert(!"no hook at the slot");
}

// ---- the world ----------------------------------------------------------------------------------------------------
static void build(void) {
    const struct kart_layout *L = &A.kl;
    const struct ac_layout *Q = &A.al;
    memset(arena, 0, sizeof arena);
    used = 0;
    // the player table: G -> +0xc0 -> +8 -> [0] -> +8 -> [0] = header; p0 this PC's (net 0), p1 net 1, p2 a CPU (net
    // -1), p3 net 3
    uint8_t *g = take(0xc8), *a = take(0x10), *b = take(8), *c = take(0x10), *d = take(0x20), *hdr = take(0x20);
    uint8_t *items = take(P * L->t_size);
    uint8_t *ptable_g = take(8);
    putp(ptable_g, g), putp(g + 0xc0, a), putp(a + 8, b), putp(b, c), putp(c + 8, d), putp(d, hdr);
    put32(hdr + L->t_count, P), putp(hdr + L->t_items, items), put32(hdr + L->t_mode, 1);
    static const int32_t net[P] = {0, 1, -1, 3};
    for (int p = 0; p < P; p++) {
        uint8_t *e = items + (size_t)p * L->t_size;
        put32(e + L->t_local, p == 0 ? 0 : (uint32_t)-1), put32(e + L->t_a, 0), put32(e + L->t_b, 0), e[L->t_flags] = 1;
        put32(e + Q->t_net, (uint32_t)net[p]);
    }
    A.kart_ptable_g = host(ptable_g);
    // the net table: index -> aid 20 + index
    uint8_t *n0 = take(0xa0), *n1 = take(0x20), *tab = take(0x20), *nitems = take(4 * Q->net_size), *net_g = take(8);
    putp(net_g, n0), putp(n0 + Q->net_tab, n1), putp(n1 + Q->net_tab2, tab);
    put32(tab + Q->net_count, 4), putp(tab + Q->net_items, nitems);
    for (int i = 0; i < 4; i++) nitems[i * Q->net_size] = (uint8_t)(20 + i);
    A.ac_net_g = host(net_g);
    // the stations: sid 0x5100 + aid, lid 0
    uint8_t *s0 = take(0x60), *s1 = take(0xf0), *list = take(0x70), *ptrs = take(4 * 8), *st_g = take(8);
    putp(st_g, s0), putp(s0 + Q->st_a, s1), putp(s1 + Q->st_list, list);
    put32(list + Q->st_count, 4), putp(list + Q->st_items, ptrs);
    for (int i = 0; i < 4; i++) {
        uint8_t *st = take(0x30);
        putp(ptrs + 8 * i, st);
        put64(st + Q->st_sid, 0x5100u + 20u + (uint64_t)i), st[Q->st_lid] = 0, st[Q->st_aid] = (uint8_t)(20 + i);
    }
    A.ac_st_g = host(st_g);
    // the lobby: this PC's player, "Bee", "Cee \"q\"" (the CPU has no member)
    memset(g_rows, 0, sizeof g_rows);
    g_rows[0] = (RosterRow){.ussid = 1, .local = 1, .sid = 0x5100u + 20u};
    snprintf(g_rows[0].uid, sizeof g_rows[0].uid, "uid-me-0001"), snprintf(g_rows[0].name, sizeof g_rows[0].name, "Me");
    g_rows[1] = (RosterRow){.ussid = 2, .sid = 0x5100u + 21u};
    snprintf(g_rows[1].uid, sizeof g_rows[1].uid, "uid-bee-0002"), snprintf(g_rows[1].name, sizeof g_rows[1].name, "Bee");
    g_rows[2] = (RosterRow){.ussid = 3, .sid = 0x5100u + 23u};
    snprintf(g_rows[2].uid, sizeof g_rows[2].uid, "uid-cee-0003");
    snprintf(g_rows[2].name, sizeof g_rows[2].name, "Cee \"q\"");
    g_nrows = 3;
    // a kart per player: controller -> obj -> map -> node -> holder -> actor -> kart; kart -> vehicle move ...
    for (int p = 0; p < P; p++) {
        uint8_t *ctrl = take(L->c_size), *info = take(0x40), *obj = take(0x250), *comp = take(0xd0), *map = take(0x220),
                *root = take(0x40), *node = take(0x40), *holder = take(0x90), *actor = take(0x250), *ac = take(0x108),
                *ac2 = take(0x50), *kart = take(0x5c0), *vm = take(0x400), *pos = take(16), *act = take(0x200),
                *dash = take(0x40), *vcomp = take(0x50), *posref = take(0x20);
        putp(ctrl + L->c_info, info), put32(info + L->i_player, (uint32_t)p);
        putp(ctrl + L->c_obj, obj), putp(obj + L->o_comp, comp), putp(comp + L->o_map, map);
        putp(map + L->m_n1, root), put32(map + L->m_n2, 1), putp(map + L->m_root, root);
        put32(root + L->n_key, 5), putp(root, node), put32(node + L->n_key, 0);
        putp(node + L->n_handle + L->h_ptr, holder), put32(node + L->n_handle + L->h_gen, 9);
        put32(holder + L->a_gen, 9), putp(holder + L->a_actor, actor), put32(actor + L->a_state, 3);
        putp(actor + L->a_comp, ac), putp(ac + L->a_comp2, ac2), putp(ac2 + L->a_kart, kart);
        put32(kart + Q->k_player, (uint32_t)p), putp(kart + Q->k_vm, vm), putp(kart + L->k_posref, posref);
        putp(vm + Q->vm_pos, pos), putp(vm + Q->vm_action, act), put32(vm + Q->vm_cc, 2);
        putf(vm + Q->vm_top, 0.65f), putf(vm + Q->vm_top_mul, 1.0f);
        putp(act + Q->act_dash, dash);
        putp(vcomp + Q->c_kart, kart);   // the vehicle component the item-use handler gets
        K[p].ctrl = ctrl, K[p].comp = vcomp, K[p].kart = kart, K[p].vm = vm, K[p].pos = pos, K[p].act = act;
        K[p].dash = dash, K[p].actor = actor, K[p].x = (float)p * 10.0f;
    }
}

static float g_speed[P] = {0.65f, 0.65f, 0.65f, 0.65f};
static void frame(void) {
    for (int p = 0; p < P; p++) {
        K[p].x += g_speed[p];
        putf(K[p].pos, K[p].x), putf(K[p].pos + 4, 0), putf(K[p].pos + 8, 0);
        putf(K[p].vm + A.al.vm_vel, g_speed[p]), putf(K[p].vm + A.al.vm_vel + 4, 0), putf(K[p].vm + A.al.vm_vel + 8, 0);
        ac_kart(host(K[p].ctrl), 1);
    }
}
static void frames(int n) { for (int i = 0; i < n; i++) frame(); }

static char g_log[1 << 20];
static const char *read_log(void) {
    char path[512];
    log_flush();   // the log's own thread writes the file (log.c)
    assert(plat_home_path(path, sizeof path, "mkwmp.log"));
    FILE *f = fopen(path, "rb");
    if (!f) return "";
    size_t n = fread(g_log, 1, sizeof g_log - 1, f);
    fclose(f);
    g_log[n] = 0;
    return g_log;
}

int main(void) {
    SetEnvironmentVariableA("MKWMP_TRACE_EDGES", "1");   // Debug mode: the per-race trace too
    log_init();
    A = *game_addrs_for(GAME_180);   // the 1.8.0 offsets, the fake game's addresses
    memset(A.ac_guard, 0, sizeof A.ac_guard);
    A.ac_guard[0].at = host(&g_guard_word), A.ac_guard[0].word = g_guard_word;
    A.ac_use_slot = host(&g_use_slot), A.ac_use_fn = FN_USE, g_use_slot = FN_USE;
    A.ac_owner_slot = 0;   // no item owner hook
    A.kart_dispatch = FN_DISPATCH, A.kart_racing = FN_RACING, A.kart_path_g = 0, A.kart_pos_g = 0;
    build();

    // the guards: one that does not hold keeps everything out
    assert(!ac_active());
    g_rt.call = fake_call, g_rt.host_fn_at = fake_host_fn_at;
    static struct game_addrs bad;
    bad = A, bad.ac_guard[0].word = 1;
    assert(!game_guard_anticheat(&bad, 0));
    bad = A, bad.ac_use_fn = FN_USE + 4;
    assert(!game_guard_anticheat(&bad, 0));
    bad = A, bad.kart_racing = 0;
    assert(!game_guard_anticheat(&bad, 0) && !game_guard_anticheat(NULL, 0) && !game_guard_anticheat(&A, 1));
    assert(game_guard_anticheat(&A, 0));
    assert(ac_install(&A) == 1 && ac_active() && g_hook_count == 1 && g_use_slot != FN_USE);
    assert(ac_install(&A) == 1 && g_hook_count == 1);   // once
    ac_kart(0, 1);                                         // nothing to read: nothing happens

    // offline (Time Trials, Grand Prix): the game's handler runs every time, nothing is read, nothing goes out, even
    // with Lightning spam and an over-the-bound speed
    g_speed[3] = 1.2f;
    frames(500);
    for (int n = 0; n < 6; n++) {
        use_item(1, 6, 0x23e1ee3f);
        frames(20);
    }
    g_speed[3] = 0.65f;
    plat_sleep_ms(1100);
    frames(5);
    assert(g_handler_calls == 6 && g_body_count == 0);
    g_handler_calls = 0;
    ac_set_online(1);   // npln.c: the player went online

    // a race: this PC's kart calibrates the units; Lightning spam by p1 (a member), the CPU p2 and this PC's p0
    uint8_t *snapshot = malloc(used);
    memcpy(snapshot, arena, used);
    frames(900);
    for (int n = 0; n < 5; n++) {
        use_item(1, 6, 0x23e1ee3f);
        use_item(2, 6, 0x23e1ee3f);
        use_item(0, 6, 0x23e1ee3f);
        use_item(1, 6, 0x559842fc);   // another vehicle event: not an item use
        frames(100);
    }
    assert(g_handler_calls == 20);   // the game's handler ran every time
    // p3 drives at 1.2 a frame for 7 s: over the 150cc class bound
    g_speed[3] = 1.2f;
    frames(420);
    g_speed[3] = 0.65f;
    plat_sleep_ms(1100);   // the members are looked up once a second
    frames(5);
    wait_bodies(7);

    // to the launcher: p1's Lightning (too many, and too early), p3's speed; with their ids and names
    assert(bodies_with("\"uid\":\"uid-bee-0002\"", "\"rule\":\"I3\"", "\"level\":\"high\"") == 1);
    assert(bodies_with("\"uid\":\"uid-bee-0002\"", "\"rule\":\"I5\"", "\"level\":\"high\"") == 1);
    assert(bodies_with("\"name\":\"Bee\"", "\"level\":\"high\",\"item\":6", "\"count\":4,\"limit\":3,\"seconds\":90") == 1);
    assert(bodies_with("\"uid\":\"uid-bee-0002\"", "\"item\":6,\"itemName\":\"Lightning\"", "\"race\":\"local-1\"") >= 1);
    assert(bodies_with("\"uid\":\"uid-cee-0003\"", "\"rule\":\"S2\"", "\"level\":\"high\"") == 1);
    assert(bodies_with("\"name\":\"Cee \\\"q\\\"\"", NULL, NULL) >= 1);   // escaped
    // never this PC's player, never the CPU
    assert(bodies_with("uid-me-0001", NULL, NULL) == 0);
    int sent = plat_load(&g_body_count);
    assert(bodies_with("\"rule\":\"I3\"", "uid-bee-0002", NULL) == 2);   // the race saw a fourth (low), then p1 its own fourth (high)
    assert(sent == 7);   // p1: I5 high, I3 low and high; p3: S2 low and high, S4 and S0 low

    // the log: counts and race player indexes, never an id or a name
    const char *log = read_log();
    assert(strstr(log, "anticheat: on: item uses and kart speeds"));
    assert(strstr(log, "anticheat: p1 I3 HIGH: used 4 Lightning within 90 s; the game allows 3"));
    assert(strstr(log, "anticheat: p2 I3 high not sent: a CPU or a player with no station"));
    assert(strstr(log, "anticheat: item p1 kind 6 (Lightning)"));   // Debug mode
    assert(strstr(log, "anticheat: kart p0 LOCAL first update"));
    assert(!strstr(log, "uid-bee") && !strstr(log, "uid-cee") && !strstr(log, "Bee") && !strstr(log, "Cee"));

    // a new match marker, then a pause of 5 s: the race ends (its trace in Debug mode), the next is named by the key
    g_seq = 1;
    frames(10);
    plat_sleep_ms(5200);
    frames(2);
    log = read_log();
    assert(strstr(log, "anticheat: race 1 over (no kart updated for 5 s)"));
    assert(strstr(log, "anticheat: trace p1 remote"));
    assert(strstr(log, "units confirmed"));
    // the new race: the same spam is said again, under the match's key
    frames(900);
    plat_sleep_ms(1100);
    for (int n = 0; n < 5; n++) { use_item(1, 6, 0x23e1ee3f); frames(100); }
    wait_bodies(sent + 2);
    assert(bodies_with("\"rule\":\"I3\"", "\"race\":\"7001_1_2_3_abc\"", "uid-bee-0002") == 1);

    // the player's switch (Options > Anti-cheat): off, the hooks only pass the calls on, as offline, while online; the
    // same spam and speed raise nothing. On again, the checks read again.
    assert(ac_enabled());
    ac_set_enabled(0);
    assert(!ac_enabled());
    int bodies = plat_load(&g_body_count), calls = g_handler_calls;
    plat_sleep_ms(5200);   // a new race (the gap rule) so nothing of the last one is still owed
    g_speed[3] = 1.2f;
    frames(900);
    for (int n = 0; n < 6; n++) { use_item(1, 6, 0x23e1ee3f); frames(100); }
    g_speed[3] = 0.65f;
    plat_sleep_ms(1100);
    frames(5);
    plat_sleep_ms(300);
    assert(g_handler_calls == calls + 6 && plat_load(&g_body_count) == bodies);
    log = read_log();
    assert(strstr(log, "anticheat: real-time checks turned off by the player"));
    ac_set_enabled(1);
    assert(ac_enabled() && strstr(read_log(), "anticheat: real-time checks turned on by the player"));
    plat_sleep_ms(5200);
    frames(900);
    plat_sleep_ms(1100);
    for (int n = 0; n < 5; n++) { use_item(1, 6, 0x23e1ee3f); frames(100); }
    wait_bodies(bodies + 1);

    // read only: the game's memory is as the test left it (but for the kart fields the fake handler and the test
    // itself write: positions, velocities, the kind used and its flag)
    for (int p = 0; p < P; p++) {
        memcpy(snapshot + (K[p].pos - arena), K[p].pos, 12);
        memcpy(snapshot + (K[p].vm - arena) + A.al.vm_vel, K[p].vm + A.al.vm_vel, 12);
        memcpy(snapshot + (K[p].kart - arena) + A.al.k_item, K[p].kart + A.al.k_item, 4);
        memcpy(snapshot + (K[p].kart - arena) + A.al.k_evflags, K[p].kart + A.al.k_evflags, 4);
    }
    assert(!memcmp(snapshot, arena, used));
    free(snapshot);
    printf("achook: guards, item and speed flags to the launcher with the member's id, none for this PC or a CPU, "
           "races, the log, the player's switch: passed\n");
    return 0;
}
