// The cheat checks' rules (anticheat.h) on synthetic races: legitimate races, fast ones included (boosts, a star on
// water at the 0.94 peak, Bullet Bill, gliding, respawns, lag jumps, a slow PC), raise no HIGH flag; Lightning spam,
// an early Lightning and speed hacks do, once per player and rule; what is not trusted stays LOW; this PC's own kart
// is never flagged.
//
//   $zig = "C:\Users\alcmo\tools\zig-x86_64-windows-0.15.2\zig.exe"
//   & $zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra -Werror -o scratch\test_anticheat.exe `
//       native\probe\tests\test_anticheat.c native\probe\src\anticheat.c
//   scratch\test_anticheat.exe
#include "../src/anticheat.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures, checks;
#define CHECK(c) do { ++checks; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static struct ac_race R;

// ---- a little race simulator ----------------------------------------------------------------------------------
enum { N = 12 };
typedef struct {
    float x, z, y;
    float speed;            // units/frame along its heading
    float heading;
    uint32_t flags;
    int dash_level, dash_frames, star;
    int lag_hold;           // remote: the position is drawn every this many frames (0: every frame)
} Kart;
static Kart K[N];
static uint64_t g_ms;
static double g_step_ms = 1000.0 / 60.0;   // a frame of this PC's sim, wall time
static double g_wall;
static float g_remote_scale = 1.0f;         // a slow PC: remote karts move this much per local frame
static int g_cc[N];                         // the cc index each kart shows (0: 150cc, set by kart_init)
static unsigned g_seed = 12345;

static float rnd(void) {   // -1..1
    g_seed = g_seed * 1103515245u + 12345u;
    return (float)((g_seed >> 8) & 0xffff) / 32768.0f - 1.0f;
}

static void kart_init(int cc_dummy) {
    (void)cc_dummy;
    memset(K, 0, sizeof K);
    for (int i = 0; i < N; i++) K[i].x = (float)i * 5.0f, K[i].z = 0, K[i].speed = 0.63f, K[i].heading = 0, g_cc[i] = 2;
}

// One frame of every kart: they move, then each is sampled (player 0 is this PC's)
static struct ac_sample last[N];
static void frame(void) {
    g_wall += g_step_ms;
    g_ms = (uint64_t)g_wall;
    for (int i = 0; i < N; i++) {
        Kart *k = &K[i];
        float v = k->speed * (i == 0 ? 1.0f : g_remote_scale);
        k->heading += 0.004f;   // a wide curve
        k->x += v * cosf(k->heading);
        k->z += v * sinf(k->heading);
        struct ac_sample s = {0};
        s.ms = g_ms;
        static float shown[N][3];
        static int hold[N];
        if (i && k->lag_hold && ++hold[i] < k->lag_hold) {
            memcpy(s.pos, shown[i], sizeof s.pos);   // a remote kart drawn in bursts
        } else {
            hold[i] = 0;
            s.pos[0] = k->x + (i ? rnd() * 0.01f : 0), s.pos[1] = k->y, s.pos[2] = k->z + (i ? rnd() * 0.01f : 0);
            memcpy(shown[i], s.pos, sizeof s.pos);
        }
        s.vel = i ? (k->speed > 3.0f ? 3.0f : k->speed) : k->speed;   // a remote kart's velocity is clamped
        s.top = 0.65f, s.top_mul = 1.0f, s.cc = g_cc[i];
        s.dash_level = k->dash_level, s.dash_frames = k->dash_frames, s.star = k->star;
        s.flags = k->flags;
        last[i] = s;
        ac_tick(&R, i, i == 0, &s);
    }
}
static void frames(int n) { for (int i = 0; i < n; i++) frame(); }

static int count(int level, int rule, int player) {   // drains: flags of that level (rule / player -1: any)
    static struct ac_flag got[256];
    static int have;
    struct ac_flag f[16];
    int n;
    while ((n = ac_take(&R, f, 16)) > 0)
        for (int i = 0; i < n && have < 256; i++) got[have++] = f[i];
    int c = 0;
    for (int i = 0; i < have; i++)
        if (got[i].level == level && (rule < 0 || got[i].rule == rule) && (player < 0 || got[i].player == player)) c++;
    if (level < 0) have = 0;   // count(-1, ...) forgets what was taken
    return c;
}
static void forget(void) { (void)count(-1, -1, -1); }

static void race_start(int mode) {
    ac_race_reset(&R);
    R.mode = mode;
    kart_init(2);
    forget();
}

// ---- a legitimate race, with everything fast that the game allows -------------------------------------------------
static void legit_race(void) {
    race_start(1);
    // the countdown and the first stretch
    frames(300);
    for (int i = 0; i < N; i++) K[i].speed = 0.637f;
    frames(600);
    // mushrooms (1.2), a mini-turbo (1.1), slipstream; items spaced as boxes allow
    for (int lap = 0; lap < 3; lap++) {
        for (int i = 0; i < N; i++) {
            K[i].speed = 0.78f, K[i].dash_level = 17, K[i].dash_frames = 90;
            ac_item(&R, i, AC_KINOKO);
        }
        frames(90);
        for (int i = 0; i < N; i++) K[i].speed = 0.717f, K[i].dash_level = 6, K[i].dash_frames = 150;
        frames(150);
        for (int i = 0; i < N; i++) K[i].speed = 0.65f, K[i].dash_level = 0, K[i].dash_frames = 0;
        frames(200);
        // a star + chained boosts on water: the 0.937 peak, for 10 s
        K[3].speed = 0.94f, K[3].star = 200, K[3].flags = AC_F_STATE1, K[3].dash_level = 16;
        ac_item(&R, 3, AC_STAR);
        frames(600);
        K[3].speed = 0.65f, K[3].star = 0, K[3].flags = 0, K[3].dash_level = 0;
        // downhill, just under the class bound, for 2 s
        K[5].speed = 1.0f;
        frames(120);
        K[5].speed = 0.65f;
        // Bullet Bill (the item or a course cannon): fast, excluded
        K[7].speed = 2.2f, K[7].flags = AC_F_KILLER;
        ac_item(&R, 7, AC_KILLER);
        frames(400);
        K[7].speed = 0.65f, K[7].flags = 0;
        // gliding down a long drop: fast, excluded
        for (int i = 0; i < N; i++) K[i].speed = 1.6f, K[i].flags |= AC_F_GLIDE, K[i].y -= 0.5f;
        frames(240);
        for (int i = 0; i < N; i++) K[i].speed = 0.65f, K[i].flags &= ~(uint32_t)AC_F_GLIDE;
        // a fall and a respawn: the kart is carried back (a teleport while the state says so)
        K[9].flags = AC_F_RESPAWN;
        frames(5);
        K[9].x -= 300.0f;
        frames(120);
        K[9].flags = 0;
        // lag: a remote kart catches up in one jump (late packets), a few times a race
        K[10].x += 60.0f;
        frames(300);
        // single items, a box apart
        for (int n = 0; n < 4; n++) {
            for (int i = 0; i < N; i++) ac_item(&R, i, n % 2 ? AC_BANANA : AC_KOURA_G);
            frames(200);
        }
    }
    // three Lightning in the race (at most three exist; the first after 45 s)
    ac_item(&R, 4, AC_THUNDER);   // ~frame 8000
    frames(120);
    ac_item(&R, 6, AC_THUNDER);
    frames(120);
    ac_item(&R, 8, AC_THUNDER);
    frames(600);
    // a remote kart drawn in bursts of 3 frames (each a 3 x 0.78 step)
    K[11].lag_hold = 3, K[11].speed = 0.78f;
    frames(600);
    K[11].lag_hold = 0;
}

static void test_legit(void) {
    legit_race();
    CHECK(count(AC_HIGH, -1, -1) == 0);
    CHECK(count(AC_LOW, AC_S2, -1) == 0);   // nobody passes the class bound for 2 s
    CHECK(count(AC_LOW, AC_I3, -1) == 0);
    CHECK(count(AC_LOW, AC_I5, -1) == 0);
    CHECK(count(AC_LOW, AC_T1, -1) == 0);
    CHECK(ac_units_state(&R) == 1);          // this PC's kart moved by its velocity
    char line[2048];
    CHECK(ac_race_summary(&R, line, sizeof line) > 0 && strstr(line, "units confirmed"));
    CHECK(ac_player_summary(&R, 3, line, sizeof line) > 0 && strstr(line, "remote") && strstr(line, "items"));
    CHECK(ac_player_summary(&R, 0, line, sizeof line) > 0 && strstr(line, "LOCAL"));
    CHECK(ac_player_summary(&R, 20, line, sizeof line) == 0);   // never seen
}

// A slow PC (half speed): its frames take twice as long, remote karts move twice as far a frame (drawn in wall time)
static void test_slow_pc(void) {
    struct ac_units keep = R.units;
    race_start(1);
    R.units = keep;
    g_step_ms = 2000.0 / 60.0;
    g_remote_scale = 2.0f;
    for (int i = 0; i < N; i++) K[i].speed = 0.78f;
    frames(2000);
    CHECK(count(AC_LOW, AC_S2, -1) == 0);
    CHECK(count(AC_HIGH, -1, -1) == 0);
    g_step_ms = 1000.0 / 60.0;
    g_remote_scale = 1.0f;
}

// ---- items ---------------------------------------------------------------------------------------------------------
static void test_lightning(void) {
    race_start(1);
    frames(3000);
    for (int n = 0; n < 5; n++) { ac_item(&R, 2, AC_THUNDER); frames(100); }
    CHECK(count(AC_HIGH, AC_I3, 2) == 1);    // the fourth within 90 s; the fifth adds nothing
    CHECK(count(AC_HIGH, -1, -1) == 1);
    struct ac_flag f[4];
    (void)f;

    // "400 lightnings": one a frame, posted twice each; merged uses still count far over 3
    race_start(1);
    frames(3000);
    for (int n = 0; n < 400; n++) { ac_item(&R, 5, AC_THUNDER); ac_item(&R, 5, AC_THUNDER); frame(); }
    CHECK(count(AC_HIGH, AC_I3, 5) == 1);
    CHECK(R.p[5].dups == 400);

    // the same use seen twice in a frame is one; two players with 2 each in 90 s: the race saw 4 (LOW only)
    race_start(1);
    frames(3000);
    ac_item(&R, 1, AC_THUNDER); ac_item(&R, 1, AC_THUNDER);
    frames(100); ac_item(&R, 1, AC_THUNDER);
    frames(100); ac_item(&R, 2, AC_THUNDER);
    frames(100); ac_item(&R, 2, AC_THUNDER);
    CHECK(R.p[1].dups == 1);
    CHECK(count(AC_HIGH, -1, -1) == 0);
    CHECK(count(AC_LOW, AC_I3, 2) == 1);
    // ... and 5400 frames later the window is clear again
    frames(5400);
    ac_item(&R, 1, AC_THUNDER);
    frames(100); ac_item(&R, 1, AC_THUNDER);
    CHECK(count(AC_HIGH, -1, -1) == 0);

    // battle (mode 6): no limit tables of races, LOW only
    race_start(6);
    frames(3000);
    for (int n = 0; n < 5; n++) { ac_item(&R, 2, AC_THUNDER); frames(100); }
    CHECK(count(AC_HIGH, -1, -1) == 0);
    CHECK(count(AC_LOW, AC_I3, 2) == 1);

    // this PC's player is never flagged
    race_start(1);
    frames(3000);
    for (int n = 0; n < 6; n++) { ac_item(&R, 0, AC_THUNDER); frames(100); }
    CHECK(count(AC_HIGH, -1, -1) == 0 && count(AC_LOW, -1, -1) == 0);
    CHECK(R.p[0].fired[AC_I3] == AC_HIGH);   // seen, kept for the trace
}

static void test_early_lightning(void) {
    // 10 s in, with this PC's kart there from the start: HIGH
    race_start(1);
    frames(600);
    ac_item(&R, 4, AC_THUNDER);
    CHECK(count(AC_HIGH, AC_I5, 4) == 1);
    // 35 s in: inside the allowance for a late clock, LOW
    race_start(1);
    frames(2100);
    ac_item(&R, 4, AC_THUNDER);
    CHECK(count(AC_HIGH, -1, -1) == 0 && count(AC_LOW, AC_I5, 4) == 1);
    // 46 s in: fine
    race_start(1);
    frames(2760);
    ac_item(&R, 4, AC_THUNDER);
    CHECK(count(AC_LOW, -1, -1) == 0 && count(AC_HIGH, -1, -1) == 0);
    // a race not seen from its start (achook.c's clock_bad) or without this PC's kart (spectating): LOW
    race_start(1);
    R.clock_bad = 1;
    frames(600);
    ac_item(&R, 4, AC_THUNDER);
    CHECK(count(AC_HIGH, -1, -1) == 0 && count(AC_LOW, AC_I5, 4) == 1);
    race_start(1);
    for (int f = 0; f < 600; f++) for (int i = 1; i < N; i++) { struct ac_sample s = last[i]; ac_tick(&R, i, 0, &s); }
    ac_item(&R, 4, AC_THUNDER);
    CHECK(count(AC_HIGH, -1, -1) == 0 && count(AC_LOW, AC_I5, 4) == 1);
    // a Bob-omb 10 s in: LOW (the slot type enum above 6 is not proven live)
    race_start(1);
    frames(600);
    ac_item(&R, 4, AC_BOMHEI);
    CHECK(count(AC_HIGH, -1, -1) == 0 && count(AC_LOW, AC_I5, 4) == 1);
}

static void test_item_rates(void) {
    race_start(1);
    frames(3000);
    ac_item(&R, 3, AC_BANANA); frame();
    ac_item(&R, 3, AC_KOURA_G); frame();
    ac_item(&R, 3, AC_KOURA_R);   // a third single item within a second: needs a box and a 60-frame roulette
    CHECK(count(AC_LOW, AC_I2, 3) == 1);
    for (int n = 0; n < 45; n++) { ac_item(&R, 6, AC_BANANA); frames(130); }
    CHECK(count(AC_LOW, AC_I4, 6) == 1);
    CHECK(count(AC_HIGH, -1, -1) == 0);
    // triple items are not single uses
    for (int n = 0; n < 3; n++) { ac_item(&R, 8, AC_KINOKO3); frame(); }
    CHECK(count(AC_LOW, AC_I2, 8) == 0);
    // two Spiny Shells within 5000 frames race-wide: LOW
    ac_item(&R, 9, AC_KOURA_B); frames(1000); ac_item(&R, 10, AC_KOURA_B);
    CHECK(count(AC_LOW, AC_I3, 10) == 1);
    // I1: with obtains of known kind, more uses than they give (LOW); I6: a Lightning obtained while 1st (LOW)
    ac_obtain(&R, 11, AC_BANANA, 3);
    ac_item(&R, 11, AC_BANANA); frames(200); ac_item(&R, 11, AC_BANANA);
    CHECK(count(AC_LOW, AC_I1, 11) == 1);
    ac_obtain(&R, 11, AC_THUNDER, 1);
    CHECK(count(AC_LOW, AC_I6, 11) == 1);
    ac_obtain(&R, 11, 0, 0);   // kind unknown: counted only
    CHECK(R.p[11].obtains == 3);
    CHECK(count(AC_HIGH, -1, -1) == 0);
}

// ---- speed ---------------------------------------------------------------------------------------------------------
static void calibrated(void) {
    struct ac_units keep = R.units;
    race_start(1);
    R.units = keep;
    if (ac_units_state(&R) != 1) { frames(800); forget(); }
}

static void test_speed_hacks(void) {
    // 1.2 units/frame for 7 s: over the 150cc class bound (1.03) for more than 300 windows: HIGH
    calibrated();
    frames(400);
    K[4].speed = 1.2f;
    frames(420);
    K[4].speed = 0.65f;
    frames(120);
    CHECK(count(AC_LOW, AC_S2, 4) == 1);
    CHECK(count(AC_HIGH, AC_S2, 4) == 1);
    CHECK(count(AC_HIGH, AC_S1, 4) == 0);   // under 1.5
    // the same for only 3 s: LOW
    calibrated();
    frames(400);
    K[4].speed = 1.2f;
    frames(200);
    K[4].speed = 0.65f;
    frames(120);
    CHECK(count(AC_HIGH, -1, -1) == 0 && count(AC_LOW, AC_S2, 4) == 1);
    // in short bursts adding up to more than 15 s: HIGH
    calibrated();
    frames(400);
    for (int n = 0; n < 6; n++) { K[4].speed = 1.2f; frames(250); K[4].speed = 0.65f; frames(300); }
    CHECK(count(AC_HIGH, AC_S2, 4) == 1);
    // 2.0 a frame (twice a 150cc kart's peak) for 6 s: S1 and S2 HIGH
    calibrated();
    frames(400);
    K[6].speed = 2.0f;
    frames(400);
    CHECK(count(AC_HIGH, AC_S1, 6) == 1 && count(AC_HIGH, AC_S2, 6) == 1);
    // 4.0 a frame: every frame a "jump", so no window is clean, but the stream of jumps is HIGH
    calibrated();
    frames(400);
    K[7].speed = 4.0f;
    frames(200);
    CHECK(count(AC_HIGH, AC_S1, 7) == 1);
    // fast without any boost state: S4 LOW (0.85 > 0.78, under the class bound)
    calibrated();
    frames(400);
    K[8].speed = 0.85f;
    frames(400);
    CHECK(count(AC_LOW, AC_S4, 8) == 1 && count(AC_HIGH, -1, -1) == 0);
    // ... with a boost state it is no S4
    calibrated();
    frames(400);
    K[8].speed = 0.85f, K[8].dash_level = 6, K[8].dash_frames = 100;
    frames(400);
    CHECK(count(AC_LOW, AC_S4, 8) == 0);
    // 50cc: 0.9 for 7 s is over its bound (0.83)
    calibrated();
    for (int i = 0; i < N; i++) g_cc[i] = 0, K[i].speed = 0.5f;
    frames(400);
    K[5].speed = 0.9f;
    frames(420);
    CHECK(count(AC_HIGH, AC_S2, 5) == 1);
    // ... but one kart that shows 150cc (a misread) loosens the bound for everyone: nothing
    calibrated();
    for (int i = 0; i < N; i++) g_cc[i] = 0, K[i].speed = 0.5f;
    g_cc[9] = 2;
    frames(400);
    K[5].speed = 0.9f;
    frames(420);
    CHECK(count(AC_LOW, AC_S2, 5) == 0 && count(AC_HIGH, -1, -1) == 0);
}

static void test_speed_not_trusted(void) {
    // no local kart ever (spectating from the start of the session): the units are not judged, speed is LOW only
    memset(&R.units, 0, sizeof R.units);
    race_start(1);
    for (int f = 0; f < 400; f++)
        for (int i = 1; i < N; i++) {
            K[i].x += K[i].speed;
            struct ac_sample s = {0};
            s.ms = (uint64_t)(g_wall += (i == 1 ? g_step_ms : 0));
            s.pos[0] = K[i].x, s.pos[2] = K[i].z, s.cc = 2, s.vel = K[i].speed;
            ac_tick(&R, i, 0, &s);
        }
    K[4].speed = 1.2f;
    for (int f = 0; f < 500; f++)
        for (int i = 1; i < N; i++) {
            K[i].x += K[i].speed;
            struct ac_sample s = {0};
            s.ms = (uint64_t)(g_wall += (i == 1 ? g_step_ms : 0));
            s.pos[0] = K[i].x, s.pos[2] = K[i].z, s.cc = 2, s.vel = K[i].speed;
            ac_tick(&R, i, 0, &s);
        }
    CHECK(ac_units_state(&R) == 0);
    CHECK(count(AC_HIGH, -1, -1) == 0 && count(AC_LOW, AC_S2, 4) == 1);
    CHECK(R.p[4].low_only[AC_S2]);

    // wrong units (this PC's kart moves twice its velocity a frame: the velocity is not per frame): speed LOW only
    memset(&R.units, 0, sizeof R.units);
    race_start(1);
    for (int f = 0; f < 800; f++) {
        frame();
    }
    R.units.n = 0, R.units.sum = 0;
    for (int f = 0; f < 700; f++) {
        g_wall += g_step_ms;
        K[0].x += 0.65f;
        struct ac_sample s = {0};
        s.ms = (uint64_t)g_wall, s.pos[0] = K[0].x, s.pos[2] = K[0].z, s.vel = 0.65f / 2.0f, s.cc = 2;
        ac_tick(&R, 0, 1, &s);
    }
    CHECK(ac_units_state(&R) == -1);
    K[4].speed = 1.2f;
    frames(500);
    CHECK(count(AC_HIGH, -1, -1) == 0 && count(AC_LOW, AC_S2, 4) == 1);

    // this PC's own kart over the class bound: the model does not hold for this race, so no speed HIGH in it
    memset(&R.units, 0, sizeof R.units);
    race_start(1);
    frames(800);
    CHECK(ac_units_state(&R) == 1);
    K[0].speed = 1.2f;
    frames(200);
    K[0].speed = 0.65f;
    CHECK(R.speed_demoted == 1);
    K[4].speed = 1.2f;
    frames(500);
    CHECK(count(AC_HIGH, -1, -1) == 0 && count(AC_LOW, AC_S2, 4) == 1);
    CHECK(count(AC_LOW, AC_S2, 0) == 0);   // nor is it flagged itself
}

static void test_boost_state(void) {
    calibrated();
    frames(200);
    K[2].dash_level = 25, K[2].dash_frames = 40;   // out of the boost table
    frames(5);
    CHECK(count(AC_LOW, AC_S3, 2) == 1);
    calibrated();
    frames(200);
    K[2].dash_level = 16, K[2].dash_frames = 60;   // always boosting for 30 s
    frames(1900);
    CHECK(count(AC_LOW, AC_S3, 2) == 1 && count(AC_HIGH, -1, -1) == 0);
    calibrated();
    frames(200);
    K[2].star = 100;   // a star for 15 s with no Super Star used
    frames(900);
    CHECK(count(AC_LOW, AC_S5, 2) == 1);
    calibrated();
    frames(200);
    for (int i = 1; i <= 4; i++) K[i].flags = AC_F_KILLER;   // four Bullet Bills at once
    frames(2);
    CHECK(count(AC_LOW, AC_S5, -1) == 1 && count(AC_HIGH, -1, -1) == 0);
    for (int i = 1; i <= 4; i++) K[i].flags = 0;
    // teleports outside respawns: LOW (lag does it too)
    calibrated();
    frames(200);
    for (int n = 0; n < 5; n++) { K[3].x += 80.0f; frames(150); }
    CHECK(count(AC_LOW, AC_T1, 3) == 1 && count(AC_HIGH, -1, -1) == 0);
}

static void test_once_and_queue(void) {
    race_start(1);
    frames(3000);
    for (int n = 0; n < 8; n++) { ac_item(&R, 2, AC_THUNDER); frames(100); }
    for (int n = 0; n < 8; n++) { ac_item(&R, 3, AC_THUNDER); frames(100); }
    struct ac_flag f[64];
    int got = ac_take(&R, f, 64), high = 0;
    for (int i = 0; i < got; i++) high += f[i].level == AC_HIGH;
    CHECK(high == 2);                               // one per player and rule
    CHECK(ac_take(&R, f, 64) == 0);                 // taken
    for (int i = 0; i < got; i++)
        if (f[i].level == AC_HIGH) {
            CHECK(f[i].rule == AC_I3 && f[i].kind == AC_THUNDER && f[i].count == 4 && f[i].limit == 3 && f[i].seconds == 90);
            CHECK(strstr(f[i].detail, "4 Lightning within 90 s") != NULL);
        }
    // a new race: everything may fire again, the units stay
    struct ac_units u = R.units;
    ac_race_reset(&R);
    CHECK(R.units.n == u.n && R.mode == -1 && R.local_first == -1 && R.frame == 0);
    CHECK(!strcmp(ac_rule_name(AC_S2), "S2") && !strcmp(ac_level_name(AC_HIGH), "high"));
    CHECK(!strcmp(ac_kind_name(AC_THUNDER), "Lightning") && !strcmp(ac_kind_name(99), ""));
    CHECK(fabsf(ac_s2_bound(2) - 1.0318f) < 0.001f && fabsf(ac_s2_bound(0) - 0.8255f) < 0.001f);
    // nonsense in: ignored
    ac_item(&R, -1, AC_THUNDER), ac_item(&R, 40, AC_THUNDER), ac_item(&R, 1, 0), ac_item(&R, 1, 200);
    ac_tick(&R, 33, 0, &last[1]);
    struct ac_sample nan = last[1];
    nan.pos[0] = NAN;
    ac_tick(&R, 1, 0, &nan);
    CHECK(ac_take(&R, f, 64) == 0);
}

int main(void) {
    test_legit();
    test_slow_pc();
    test_lightning();
    test_early_lightning();
    test_item_rates();
    test_speed_hacks();
    test_speed_not_trusted();
    test_boost_state();
    test_once_and_queue();
    printf("%s: %d checks, %d failed\n", failures ? "FAILED" : "ok", checks, failures);
    return failures != 0;
}
