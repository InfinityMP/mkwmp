// Cheat checks of an online race, the rules (research ANTICHEAT-ITEMS-SPEED-1.8.0.md §5, game 1.8.0): every race
// player's item uses and kart positions in, flags out. Pure logic, no game and no OS (tests/test_anticheat.c);
// achook.c owns the hooks, the reads of guest memory, who a race player is, and the sending.
//
//   - Observation only: nothing here is ever written back to the game.
//   - Two levels. HIGH: what the game's own data makes impossible (a fourth Lightning while at most three can exist,
//     a Lightning before the race lets one out, a kart sustained far above any legitimate speed). LOW: suspicious,
//     or a rule whose decoding is not proven live yet: logged only (the launcher shows it in Debug mode).
//   - Each rule fires at most once per player and level per race.
//   - Frames are the karts' own updates (60 a second at full speed), never wall time; a remote kart's speed is taken
//     from its positions over 60 updates (its replicated velocity is clamped to 3.0 by the game), divided by the
//     larger of the updates and the wall time (a slow PC draws a remote kart in wall time), outside respawns,
//     Bullet Bill, gliding and position jumps.
//   - The local kart calibrates the units (its own per-frame movement against its velocity) and is the check of the
//     model: speed HIGH flags need the units confirmed and stay LOW for a race in which this PC's own kart went over
//     the class bound. The local kart is never flagged to anyone.
#ifndef MKWMP_ANTICHEAT_H
#define MKWMP_ANTICHEAT_H

#include <stddef.h>
#include <stdint.h>

enum {
    AC_PLAYERS = 32,     // race player slots (a race holds 24)
    AC_WIN = 60,         // the speed window, frames
    AC_SETTLE = 30,      // frames after an excluded one before windows count again
    AC_KINDS = 29,       // game::ItemSlotType values
    AC_USES = 128,       // item uses kept per player (the rules look back 5400 frames at most)
    AC_THUNDERS = 16,    // distinct Lightning uses kept per player and race-wide
    AC_HIST = 160,       // windowed-speed histogram: bins of 0.02 units/frame (the last one: 3.18 and up)
    AC_PENDING = 64,     // flags not taken yet
    AC_DETAIL = 160,
    AC_JUMP_SPAN = 120,  // S1: frames over which position jumps are counted
};

enum { AC_NONE = 0, AC_LOW = 1, AC_HIGH = 2 };

enum ac_rule {
    AC_I1,   // use without obtain (needs obtains with their kind)
    AC_I2,   // use rate (single-use kinds)
    AC_I3,   // limited kinds per window (Lightning, Blue Shell, Blooper, Kamek)
    AC_I4,   // total single-use uses in a race
    AC_I5,   // a kind before the race lets it out
    AC_I6,   // a kind the leader cannot get (needs the rank at the obtain)
    AC_S0,   // over the game's own top speed of that kart
    AC_S1,   // engine bound: 1.5 units/frame sustained, or a stream of jumps over 3.0 a frame
    AC_S2,   // class bound: 0.83 / 0.93 / 1.03 units/frame at 50 / 100 / 150cc
    AC_S3,   // boost without cause (dash state out of range or always on)
    AC_S4,   // fast without any boost state
    AC_S5,   // star / Mega / Bullet Bill too long or too many
    AC_T1,   // large position jumps outside respawns (lag does it too: LOW only)
    AC_RULES
};

// game::ItemSlotType (research §2.1)
enum {
    AC_BANANA = 1, AC_KOURA_G = 2, AC_KOURA_R = 3, AC_KINOKO = 4, AC_STAR = 5, AC_THUNDER = 6, AC_BANANA3 = 7,
    AC_KOURA_G3 = 8, AC_KOURA_R3 = 9, AC_KINOKO3 = 10, AC_KINOKO_P = 11, AC_BOMHEI = 12, AC_KOURA_B = 13,
    AC_KILLER = 14, AC_KOURA_C = 15, AC_FEATHER = 16, AC_FIREBALL = 17, AC_COIN = 18, AC_SHORN = 19, AC_TERESA = 20,
    AC_BOOMERANG = 21, AC_ICEBALL = 22, AC_FOOD = 23, AC_MEGA = 24, AC_KAMECK = 25, AC_COINBOX = 26, AC_HAMMER = 27,
    AC_GESSO = 28,
};

// The thresholds (research §5, §7; V read in code, D read in the game data)
#define AC_VB 0.63694f            // V: the base top speed, 1 / 1.57 units/frame at 150cc
#define AC_S1_BOUND 1.5f          // 2.35 x the 150cc base, above every legitimate product of §7.4
#define AC_JUMP 3.0f              // V: the game's clamp on a remote kart's velocity
#define AC_S2_FACTOR 1.62f        // 1.066 (best stat: water) x 1.15 (star) x 1.2 (boost table max) x 1.10 margin
#define AC_S4_FACTOR (1.066f * 1.15f)
#define AC_S0_FACTOR 1.15f
enum {
    AC_S0_LOW = 120,              // clean windows in a row over the bound
    AC_S1_LOW = 60, AC_S1_HIGH = 300, AC_S1_JUMPS_HIGH = 60,   // jumps within AC_JUMP_SPAN frames
    AC_S2_LOW = 120, AC_S2_HIGH = 300, AC_S2_TOTAL_HIGH = 900,
    AC_S3_SHARE_SPAN = 1800, AC_S3_DASH_RUN = 1500, AC_S3_LEVEL_MAX = 18, AC_S3_FRAMES_MAX = 250,
    AC_S4_LOW = 120, AC_S4_QUIET = AC_WIN + 90,   // frames without any boost state before S4 judges a window
    AC_S5_STAR = 600, AC_S5_MEGA = 480, AC_S5_KILLERS = 3,
    AC_T1_LOW = 5, AC_T1_MIN = 30,                // jumps of at least 30 units
    AC_THUNDER_MAX = 3,           // D: at most 3 exist at a time
    AC_THUNDER_SPAN = 5400 - 300, // D: none comes out for 5400 frames after one is used (300 frames allowance)
    AC_THUNDER_MERGE = 60,        // uses of one player closer than this count once (a use posted twice)
    AC_GATE_ALLOW = 300,          // CAL: whether the gates count from the scene or from the countdown's end
    AC_GATE_HIGH_ALLOW = 900,     // a Lightning this far before its gate is HIGH (the race clock starts late at most
                                  // by the intro and countdown)
    AC_CLOCK_LOCAL_MAX = 120,     // the race clock is trusted when this PC's kart updated within its first frames
    AC_UNITS_MIN = 600,           // local samples before the units are judged
    AC_I4_MAX = 40,
};

// One kart update as achook.c read it
enum {
    AC_F_KILLER = 1,     // act+0x40 bit 4: Bullet Bill (the item or a course cannon)
    AC_F_GLIDE = 2,      // vm+0x190 bit 1
    AC_F_RESPAWN = 4,    // actor state 7..11
    AC_F_STATE1 = 8,     // act+0x40 bit 1: the x1.15 state (star, I)
    AC_F_STATE0 = 16,    // act+0x40 bit 0: the x1.05 state (Mega, I)
    AC_F_NOPOS = 32,     // position not read
    AC_F_NODASH = 64,    // dash / star not read
};
struct ac_sample {
    float pos[3];
    float vel;                       // |vm+0x58|, units/frame (a remote kart's is clamped to 3.0)
    float top, top_mul;              // vm+0x3f8, vm+0x220 (0: not read)
    int32_t cc;                      // vm+0x1f0: 0 / 1 / 2 = 50 / 100 / 150cc (-1: not read)
    int32_t dash_level, dash_frames, star;
    uint32_t flags;
    uint64_t ms;                     // wall clock
};

// A flag for the launcher (the local kart's never leave the module)
struct ac_flag {
    int player, rule, level;
    int kind;                        // item rules: the kind; 0 otherwise
    int count, limit;                // "4 Lightning within 90 s; the game allows 3"
    int seconds;                     // the span of count (0: the whole race)
    float speed, bound;              // speed rules: the speed seen and the bound, units/frame
    uint32_t frame;                  // race frame
    char detail[AC_DETAIL];          // English: for the log and the report
};

struct ac_player {
    uint8_t seen, local;
    uint32_t ticks;
    // the last AC_WIN + 1 updates
    float px[AC_WIN + 1], py[AC_WIN + 1], pz[AC_WIN + 1], ptop[AC_WIN + 1];
    uint64_t pms[AC_WIN + 1];
    uint32_t last_bad, last_boost;   // tick of the last excluded update, of the last one with a boost state
    // speed rules
    uint32_t run[AC_RULES];          // clean windows in a row over the rule's bound
    float peak[AC_RULES];            // the highest speed of that run
    uint32_t total_s2;
    uint8_t jbits[AC_JUMP_SPAN];
    uint32_t jcount, jumps, big_jumps;
    uint16_t dash_bucket[AC_S3_SHARE_SPAN / 60];
    uint32_t dash_run, oor_run, star_run, mega_run, star_use_tick;
    // for the trace
    uint32_t windows, clean, hist[AC_HIST];
    float vmax, vmax3, vel_max, top_max;
    uint32_t killer_frames, glide_frames, respawn_frames, boost15_frames;
    int32_t level_max, frames_max, star_max, cc;
    // items
    uint32_t use_tick[AC_USES];
    uint8_t use_kind[AC_USES];
    uint32_t nuse, dups, obtains, singles;
    uint16_t kind_uses[AC_KINDS], kind_credit[AC_KINDS];
    uint32_t th_tick[AC_THUNDERS], th_n;
    uint8_t fired[AC_RULES];         // the highest level already raised
    uint8_t low_only[AC_RULES];      // raised LOW because a HIGH condition was not trusted
};

struct ac_units {                    // this PC's kart: movement per update against its velocity (kept across races)
    uint32_t n;
    double sum;
};

struct ac_race {
    uint32_t frame;                  // race clock: the most updates any kart had since the race began
    int32_t mode;                    // the player table's mode (-1: unknown; 5..7: battle)
    int32_t local_first;             // race frame of this PC's kart's first update (-1: none yet)
    int clock_bad;                   // the race was not seen from its start (achook.c): the clock is not trusted
    int speed_demoted;               // this PC's kart went over the class bound: speed rules LOW this race
    int32_t cc_max;                  // the highest cc index any kart showed (-1: none; the bounds then take 150cc's)
    uint32_t killers;                // bit per player: Bullet Bill in its last update
    uint32_t rw_th[AC_THUNDERS], rw_th_n;   // distinct Lightning uses race-wide
    uint32_t rw_tick[3][4], rw_n[3];        // Blue Shell, Blooper, Kamek uses race-wide
    struct ac_player p[AC_PLAYERS];
    struct ac_units units;
    struct ac_flag pending[AC_PENDING];
    int npending, lost, raised[3];
};

// A new race (the units calibration stays)
void ac_race_reset(struct ac_race *r);
// One update of player's kart (local: this PC's)
void ac_tick(struct ac_race *r, int player, int local, const struct ac_sample *s);
// Player used an item of this kind (Vehicle_ItemUse), now
void ac_item(struct ac_race *r, int player, int kind);
// Player obtained an item (kind 0: not known; rank 0: not known): I1 credit, I6
void ac_obtain(struct ac_race *r, int player, int kind, int rank);
// The flags raised since the last call (at most max)
int ac_take(struct ac_race *r, struct ac_flag *out, int max);

// 1 / 0 / -1: the units are confirmed / not judged yet / wrong (speed HIGH flags off)
int ac_units_state(const struct ac_race *r);
float ac_units_ratio(const struct ac_race *r);
// The class bound of S2 for a cc index (unknown: 150cc's, the highest)
float ac_s2_bound(int cc);
const char *ac_rule_name(int rule);          // "I3"
const char *ac_level_name(int level);        // "low" / "high"
const char *ac_kind_name(int kind);          // "Lightning"; "" for a value that is no kind
// The race in one line for the log: clock, mode, units, flags raised
size_t ac_race_summary(const struct ac_race *r, char *out, size_t n);
// One player's race in one line (Debug mode): item uses, speed percentiles, boost and exclusion counts, rule runs
size_t ac_player_summary(const struct ac_race *r, int player, char *out, size_t n);

#endif
