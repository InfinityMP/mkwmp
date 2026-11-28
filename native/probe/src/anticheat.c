#include "anticheat.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// ---- tables (research §2.1, §7.2) -----------------------------------------------------------------------------------
static const char *const kKind[AC_KINDS] = {
    "", "Banana", "Green Shell", "Red Shell", "Mushroom", "Super Star", "Lightning", "Triple Bananas",
    "Triple Green Shells", "Triple Red Shells", "Triple Mushrooms", "Golden Mushroom", "Bob-omb", "Spiny Shell",
    "Bullet Bill", "Coin Shell", "Feather", "Fire Flower", "Coin", "Super Horn", "Boo", "Boomerang Flower",
    "Ice Flower", "Dash Food", "Mega Mushroom", "Kamek", "Coin Block", "Hammer", "Blooper",
};

const char *ac_kind_name(int kind) { return kind > 0 && kind < AC_KINDS ? kKind[kind] : ""; }

const char *ac_rule_name(int rule) {
    static const char *const k[AC_RULES] = {"I1", "I2", "I3", "I4", "I5", "I6", "S0", "S1", "S2", "S3", "S4", "S5", "T1"};
    return rule >= 0 && rule < AC_RULES ? k[rule] : "?";
}

const char *ac_level_name(int level) { return level == AC_HIGH ? "high" : level == AC_LOW ? "low" : "none"; }

// One use per press, the single-use kinds of I2 / I4 (§5 I2)
static int single_use(int k) {
    return (k >= AC_BANANA && k <= AC_THUNDER) || (k >= AC_BOMHEI && k <= AC_FEATHER) || k == AC_SHORN ||
           k == AC_TERESA || k == AC_MEGA || k == AC_GESSO;
}

// D: ItemIntervalLimitDefault, the frames from the race start in which the kind does not come out
static int gate_of(int k) {
    switch (k) {
    case AC_BOMHEI: case AC_BOOMERANG: case AC_FIREBALL: case AC_HAMMER: case AC_ICEBALL: case AC_KOURA_C:
    case AC_KOURA_R3: case AC_MEGA: case AC_TERESA:
        return 1500;
    case AC_GESSO: case AC_KAMECK: case AC_KILLER: case AC_SHORN: return 1800;
    case AC_KINOKO_P: case AC_KOURA_B: return 2100;
    case AC_THUNDER: return 2700;
    default: return 0;
    }
}

// D: uses one obtain gives (§5 I1)
static int uses_per_obtain(int k) {
    switch (k) {
    case AC_BANANA3: case AC_KOURA_G3: case AC_KOURA_R3: case AC_KINOKO3: return 3;
    case AC_FIREBALL: case AC_ICEBALL: return 8;
    case AC_BOOMERANG: return 6;
    case AC_HAMMER: return 4;
    case AC_KINOKO_P: return 38;
    case AC_COINBOX: return 106;
    default: return 1;
    }
}

static float cc_scale(int cc) { return cc == 0 ? 0.8f : cc == 1 ? 0.9f : 1.0f; }   // V: 0x2d6c0f0
float ac_s2_bound(int cc) { return AC_VB * cc_scale(cc) * AC_S2_FACTOR; }
static float s4_bound(int cc) { return AC_VB * cc_scale(cc) * AC_S4_FACTOR; }

static int battle(const struct ac_race *r) { return r->mode >= 5 && r->mode <= 7; }
static int items_judged(const struct ac_race *r) { return r->mode >= 0 && !battle(r); }
static int clock_trusted(const struct ac_race *r) {
    return !r->clock_bad && r->local_first >= 0 && r->local_first <= AC_CLOCK_LOCAL_MAX;
}

float ac_units_ratio(const struct ac_race *r) { return r->units.n ? (float)(r->units.sum / r->units.n) : 0.0f; }
int ac_units_state(const struct ac_race *r) {
    if (r->units.n < AC_UNITS_MIN) return 0;
    float q = ac_units_ratio(r);
    return q >= 0.8f && q <= 1.25f ? 1 : -1;
}
static int speed_trusted(const struct ac_race *r) { return ac_units_state(r) == 1 && !r->speed_demoted; }

// ---- flags ----------------------------------------------------------------------------------------------------------
typedef struct { int kind, count, limit, seconds; float speed, bound; } Facts;

static void raise_flag(struct ac_race *r, int player, int rule, int level, Facts f, const char *fmt, ...) {
    struct ac_player *p = &r->p[player];
    if (p->fired[rule] >= level) return;
    p->fired[rule] = (uint8_t)level;
    if (p->local) return;   // this PC's player is never flagged
    r->raised[level]++;
    if (r->npending >= AC_PENDING) { r->lost++; return; }
    struct ac_flag *out = &r->pending[r->npending++];
    memset(out, 0, sizeof *out);
    out->player = player, out->rule = rule, out->level = level, out->kind = f.kind, out->count = f.count;
    out->limit = f.limit, out->seconds = f.seconds, out->speed = f.speed, out->bound = f.bound, out->frame = r->frame;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out->detail, sizeof out->detail, fmt, ap);
    va_end(ap);
}

// A HIGH condition whose premise is not trusted is raised LOW (and noted for the trace)
static int level_if(struct ac_player *p, int rule, int trusted) {
    if (!trusted) p->low_only[rule] = 1;
    return trusted ? AC_HIGH : AC_LOW;
}

int ac_take(struct ac_race *r, struct ac_flag *out, int max) {
    int n = r->npending < max ? r->npending : max;
    if (n > 0) memcpy(out, r->pending, (size_t)n * sizeof *out);
    if (n > 0 && n < r->npending) memmove(r->pending, r->pending + n, (size_t)(r->npending - n) * sizeof *out);
    r->npending -= n > 0 ? n : 0;
    return n > 0 ? n : 0;
}

void ac_race_reset(struct ac_race *r) {
    struct ac_units keep = r->units;
    memset(r, 0, sizeof *r);
    r->units = keep;
    r->mode = -1;
    r->local_first = -1;
    r->cc_max = -1;
    for (int i = 0; i < AC_PLAYERS; i++) r->p[i].cc = -1;
}

// ---- items ----------------------------------------------------------------------------------------------------------
static uint32_t uses_within(const struct ac_player *p, uint32_t now, uint32_t span, int singles_only) {
    uint32_t n = 0, have = p->nuse < AC_USES ? p->nuse : AC_USES;
    for (uint32_t k = 0; k < have; k++) {
        uint32_t at = (p->nuse - 1 - k) % AC_USES;
        if (now - p->use_tick[at] >= span) break;
        if (!singles_only || single_use(p->use_kind[at])) n++;
    }
    return n;
}

static uint32_t ticks_within(const uint32_t *ring, uint32_t n, uint32_t cap, uint32_t now, uint32_t span) {
    uint32_t c = 0, have = n < cap ? n : cap;
    for (uint32_t k = 0; k < have; k++) {
        if (now - ring[(n - 1 - k) % cap] >= span) break;
        c++;
    }
    return c;
}

void ac_item(struct ac_race *r, int player, int kind) {
    if (!r || player < 0 || player >= AC_PLAYERS || kind <= 0 || kind >= AC_KINDS) return;
    struct ac_player *p = &r->p[player];
    uint32_t f = r->frame;
    p->seen = 1;
    if (p->nuse) {   // the same use seen twice in one frame (two handlers post it): once
        uint32_t last = (p->nuse - 1) % AC_USES;
        if (p->use_kind[last] == kind && p->use_tick[last] == f) { p->dups++; return; }
    }
    uint32_t at = p->nuse++ % AC_USES;
    p->use_tick[at] = f;
    p->use_kind[at] = (uint8_t)kind;
    if (p->kind_uses[kind] < 0xffff) p->kind_uses[kind]++;
    if (kind == AC_STAR) p->star_use_tick = p->ticks ? p->ticks : 1;
    const char *name = kKind[kind];
    const int judged = items_judged(r);

    // I1: more uses of a kind than its obtains give (only with obtains of known kind)
    if (p->kind_credit[kind] && p->kind_uses[kind] > p->kind_credit[kind])
        raise_flag(r, player, AC_I1, AC_LOW, (Facts){kind, p->kind_uses[kind], p->kind_credit[kind], 0, 0, 0},
                   "used %u %s with %u obtained", p->kind_uses[kind], name, p->kind_credit[kind]);

    // I2 / I4: single-use kinds. A player holds two items; a third needs a box and a roulette of at least 60 frames.
    if (single_use(kind)) {
        p->singles++;
        uint32_t n60 = uses_within(p, f, 60, 1), n600 = uses_within(p, f, 600, 1);
        if (n60 >= 3)
            raise_flag(r, player, AC_I2, AC_LOW, (Facts){kind, (int)n60, 2, 1, 0, 0},
                       "used %u single items within 1 s (a player holds 2)", n60);
        else if (n600 > 12)
            raise_flag(r, player, AC_I2, AC_LOW, (Facts){kind, (int)n600, 12, 10, 0, 0},
                       "used %u single items within 10 s", n600);
        if (p->singles > AC_I4_MAX)
            raise_flag(r, player, AC_I4, AC_LOW, (Facts){0, (int)p->singles, AC_I4_MAX, 0, 0, 0},
                       "used %u single items in one race", p->singles);
    }

    // I5: before the race lets the kind out (race modes only; a Lightning far before its gate is HIGH)
    int gate = gate_of(kind);
    if (gate && !battle(r) && f + AC_GATE_ALLOW < (uint32_t)gate) {
        int high = kind == AC_THUNDER && f + AC_GATE_HIGH_ALLOW < (uint32_t)gate;
        int level = high ? level_if(p, AC_I5, judged && clock_trusted(r)) : AC_LOW;
        raise_flag(r, player, AC_I5, level, (Facts){kind, (int)(f / 60), gate / 60, 0, 0, 0},
                   "used %s %u s into the race; the game gives none before %d s", name, f / 60, gate / 60);
    }

    // I3: Lightning. At most 3 exist at a time and none is handed out for 5400 frames after one is used, so no
    // player (and no race) sees a fourth within that span. Uses of one player closer than 60 frames count once.
    if (kind == AC_THUNDER) {
        if (!p->th_n || f - p->th_tick[(p->th_n - 1) % AC_THUNDERS] >= AC_THUNDER_MERGE) {
            p->th_tick[p->th_n++ % AC_THUNDERS] = f;
            r->rw_th[r->rw_th_n++ % AC_THUNDERS] = f;
        }
        uint32_t mine = ticks_within(p->th_tick, p->th_n, AC_THUNDERS, f, AC_THUNDER_SPAN);
        uint32_t all = ticks_within(r->rw_th, r->rw_th_n, AC_THUNDERS, f, AC_THUNDER_SPAN);
        if (mine > AC_THUNDER_MAX)
            raise_flag(r, player, AC_I3, level_if(p, AC_I3, judged), (Facts){kind, (int)mine, AC_THUNDER_MAX, 90, 0, 0},
                       "used %u Lightning within 90 s; the game allows %d", mine, AC_THUNDER_MAX);
        else if (all > AC_THUNDER_MAX)
            raise_flag(r, player, AC_I3, AC_LOW, (Facts){kind, (int)all, AC_THUNDER_MAX, 90, 0, 0},
                       "the race saw %u Lightning within 90 s (this one the last)", all);
    }
    // I3, the other kinds with one at a time and an interval (D): Spiny Shell 2 in 5000, Blooper 2 in 1700, Kamek 2
    // in 2600 frames, race-wide. LOW: the slot type enum above 6 is not proven live.
    static const struct { int kind, span; } kOne[3] = {{AC_KOURA_B, 5000}, {AC_GESSO, 1700}, {AC_KAMECK, 2600}};
    for (int k = 0; k < 3; k++) {
        if (kind != kOne[k].kind) continue;
        r->rw_tick[k][r->rw_n[k]++ % 4] = f;
        uint32_t n = ticks_within(r->rw_tick[k], r->rw_n[k], 4, f, (uint32_t)kOne[k].span);
        if (n >= 2)
            raise_flag(r, player, AC_I3, AC_LOW, (Facts){kind, (int)n, 1, kOne[k].span / 60, 0, 0},
                       "%u %s within %d s race-wide; the game lets one exist", n, name, kOne[k].span / 60);
    }
}

void ac_obtain(struct ac_race *r, int player, int kind, int rank) {
    if (!r || player < 0 || player >= AC_PLAYERS) return;
    struct ac_player *p = &r->p[player];
    p->obtains++;
    if (kind <= 0 || kind >= AC_KINDS) return;
    uint32_t credit = p->kind_credit[kind] + (uint32_t)uses_per_obtain(kind);
    p->kind_credit[kind] = (uint16_t)(credit > 0xffff ? 0xffff : credit);
    // I6 (soft): column 1 of ItemTableStandard (the leader) has none of these
    if (rank == 1 && (kind == AC_THUNDER || kind == AC_KILLER || kind == AC_KINOKO_P || kind == AC_STAR ||
                      kind == AC_KOURA_B || kind == AC_MEGA || kind == AC_KINOKO3))
        raise_flag(r, player, AC_I6, AC_LOW, (Facts){kind, 1, 0, 0, 0, 0}, "obtained %s while 1st", kKind[kind]);
}

// ---- speed ----------------------------------------------------------------------------------------------------------
static int finite3(const float *v) { return isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]); }

// Wall time as frames, never less than one
static float frames_of(uint64_t ms) { float f = (float)ms * 0.06f; return f > 1.0f ? f : 1.0f; }

static uint32_t run_of(struct ac_player *p, int rule, int over, float v) {
    if (!over) { p->run[rule] = 0; p->peak[rule] = 0; return 0; }
    if (v > p->peak[rule]) p->peak[rule] = v;
    return ++p->run[rule];
}

static void window(struct ac_race *r, int player, struct ac_player *p, uint32_t t) {
    unsigned i = t % (AC_WIN + 1), j = (t - AC_WIN) % (AC_WIN + 1);
    p->windows++;
    if (t - p->last_bad <= AC_WIN + AC_SETTLE) {   // an excluded update in the window or just before it
        p->run[AC_S0] = p->run[AC_S1] = p->run[AC_S2] = p->run[AC_S4] = 0;
        return;
    }
    float dx = p->px[i] - p->px[j], dy = p->py[i] - p->py[j], dz = p->pz[i] - p->pz[j];
    float dist = sqrtf(dx * dx + dz * dz), dist3 = sqrtf(dx * dx + dy * dy + dz * dz);
    float denom = frames_of(p->pms[i] - p->pms[j]);
    if (denom < (float)AC_WIN) denom = (float)AC_WIN;
    float v = dist / denom, v3 = dist3 / denom;
    p->clean++;
    int bin = (int)(v / 0.02f);
    p->hist[bin < 0 ? 0 : bin >= AC_HIST ? AC_HIST - 1 : bin]++;
    if (v > p->vmax) p->vmax = v;
    if (v3 > p->vmax3) p->vmax3 = v3;

    // S2, the class bound (HIGH: sustained for 5 s, or 15 s in all in runs of at least 1 s, with the units
    // confirmed). The race's highest cc seen on any kart: a misread cc can only loosen the bound.
    int cc = r->cc_max < 0 ? 2 : r->cc_max;
    float b2 = ac_s2_bound(cc);
    uint32_t n2 = run_of(p, AC_S2, v > b2, v);
    if (n2 == AC_WIN) p->total_s2 += AC_WIN;
    else if (n2 > AC_WIN) p->total_s2++;
    if (p->local && n2 >= AC_S2_LOW) r->speed_demoted = 1;   // the model does not hold for this race
    if (n2 >= AC_S2_HIGH || (n2 && p->total_s2 >= AC_S2_TOTAL_HIGH))
        raise_flag(r, player, AC_S2, level_if(p, AC_S2, speed_trusted(r)),
                   (Facts){0, (int)(n2 >= AC_S2_HIGH ? n2 : p->total_s2), 0, 0, p->peak[AC_S2], b2},
                   "drove at %.2f for %u frames (%u in all); the class allows %.2f", p->peak[AC_S2], n2, p->total_s2,
                   b2);
    else if (n2 >= AC_S2_LOW)
        raise_flag(r, player, AC_S2, AC_LOW, (Facts){0, (int)n2, 0, 0, p->peak[AC_S2], b2},
                   "drove at %.2f for %u frames; the class allows %.2f", p->peak[AC_S2], n2, b2);

    // S1, the engine bound
    uint32_t n1 = run_of(p, AC_S1, v > AC_S1_BOUND, v);
    if (n1 >= AC_S1_HIGH)
        raise_flag(r, player, AC_S1, level_if(p, AC_S1, speed_trusted(r)),
                   (Facts){0, (int)n1, 0, 0, p->peak[AC_S1], AC_S1_BOUND},
                   "drove at %.2f for %u frames; nothing legitimate passes %.1f", p->peak[AC_S1], n1, AC_S1_BOUND);
    else if (n1 >= AC_S1_LOW)
        raise_flag(r, player, AC_S1, AC_LOW, (Facts){0, (int)n1, 0, 0, p->peak[AC_S1], AC_S1_BOUND},
                   "drove at %.2f for %u frames", p->peak[AC_S1], n1);

    // S0, the game's own top speed of that kart (CAL: whether vm+0x3f8 is kept for a remote kart)
    float top = 0;
    int all_top = 1;
    for (int k = 0; k <= AC_WIN; k++) {
        if (p->ptop[k] <= 0) all_top = 0;
        else if (p->ptop[k] > top) top = p->ptop[k];
    }
    uint32_t n0 = run_of(p, AC_S0, all_top && v > top * AC_S0_FACTOR, v);
    if (n0 >= AC_S0_LOW)
        raise_flag(r, player, AC_S0, AC_LOW, (Facts){0, (int)n0, 0, 0, p->peak[AC_S0], top * AC_S0_FACTOR},
                   "drove at %.2f for %u frames over its own top speed %.2f", p->peak[AC_S0], n0, top);

    // S4, fast with no boost state at all
    float b4 = s4_bound(cc);
    uint32_t n4 = run_of(p, AC_S4, t - p->last_boost > AC_S4_QUIET && v > b4, v);
    if (n4 >= AC_S4_LOW)
        raise_flag(r, player, AC_S4, AC_LOW, (Facts){0, (int)n4, 0, 0, p->peak[AC_S4], b4},
                   "drove at %.2f for %u frames without any boost; the class allows %.2f", p->peak[AC_S4], n4, b4);
}

void ac_tick(struct ac_race *r, int player, int local, const struct ac_sample *s) {
    if (!r || !s || player < 0 || player >= AC_PLAYERS) return;
    struct ac_player *p = &r->p[player];
    p->seen = 1;
    p->local = local ? 1 : 0;
    uint32_t t = ++p->ticks;
    if (t > r->frame) r->frame = t;
    if (local && r->local_first < 0) r->local_first = (int32_t)r->frame;
    if (s->cc >= 0 && s->cc <= 2) {
        p->cc = s->cc;
        if (s->cc > r->cc_max) r->cc_max = s->cc;
    }
    unsigned i = t % (AC_WIN + 1), h = (t - 1) % (AC_WIN + 1);
    uint32_t fl = s->flags;
    int bad = (fl & (AC_F_KILLER | AC_F_GLIDE | AC_F_RESPAWN | AC_F_NOPOS)) || !finite3(s->pos);
    if (fl & AC_F_KILLER) p->killer_frames++;
    if (fl & AC_F_GLIDE) p->glide_frames++;
    if (fl & AC_F_RESPAWN) p->respawn_frames++;
    if (isfinite(s->vel) && s->vel > p->vel_max) p->vel_max = s->vel;
    if (isfinite(s->top) && s->top > p->top_max) p->top_max = s->top;

    // position jumps: more than the engine's 3.0 a frame (lag does it too, so alone they are no speed)
    int jump = 0;
    if (!bad && t > 1 && p->last_bad != t - 1) {
        float dx = s->pos[0] - p->px[h], dy = s->pos[1] - p->py[h], dz = s->pos[2] - p->pz[h];
        float step = sqrtf(dx * dx + dz * dz), step3 = sqrtf(dx * dx + dy * dy + dz * dz);
        if (step > AC_JUMP * frames_of(s->ms - p->pms[h])) {
            jump = 1;
            p->jumps++;
            if (step >= (float)AC_T1_MIN) p->big_jumps++;
        } else if (local && isfinite(s->vel) && s->vel > 0.2f && s->vel < AC_JUMP) {
            float q = step3 / s->vel;   // this PC's kart: one update moves it by its velocity when the units hold
            r->units.n++;
            r->units.sum += q > 4.0f ? 4.0f : q;
        }
    }
    unsigned ji = t % AC_JUMP_SPAN;
    p->jcount -= p->jbits[ji];
    p->jbits[ji] = (uint8_t)jump;
    p->jcount += p->jbits[ji];
    if (p->jcount >= AC_S1_JUMPS_HIGH)
        raise_flag(r, player, AC_S1, level_if(p, AC_S1, speed_trusted(r)),
                   (Facts){0, (int)p->jcount, 0, AC_JUMP_SPAN / 60, AC_JUMP, AC_JUMP},
                   "moved more than %.1f a frame in %u of %d frames", AC_JUMP, p->jcount, AC_JUMP_SPAN);
    if (p->big_jumps >= AC_T1_LOW)
        raise_flag(r, player, AC_T1, AC_LOW, (Facts){0, (int)p->big_jumps, 0, 0, 0, 0},
                   "%u position jumps of %d or more outside respawns", p->big_jumps, AC_T1_MIN);

    p->px[i] = s->pos[0], p->py[i] = s->pos[1], p->pz[i] = s->pos[2], p->pms[i] = s->ms;
    float mul = isfinite(s->top_mul) && s->top_mul >= 0.5f && s->top_mul <= 3.0f ? s->top_mul : 1.0f;
    p->ptop[i] = isfinite(s->top) && s->top > 0 && s->top < AC_JUMP ? s->top * mul : 0;
    if (bad || jump) p->last_bad = t;
    if (s->dash_level > 0 || s->star > 0 || (fl & (AC_F_STATE0 | AC_F_STATE1 | AC_F_KILLER))) p->last_boost = t;

    // boost state (S3, S5)
    if (!(fl & AC_F_NODASH)) {
        if (s->dash_level > p->level_max) p->level_max = s->dash_level;
        if (s->dash_frames > p->frames_max) p->frames_max = s->dash_frames;
        if (s->star > p->star_max) p->star_max = s->star;
        unsigned b = (t / 60) % (AC_S3_SHARE_SPAN / 60);
        if (t % 60 == 0) p->dash_bucket[b] = 0;
        if (s->dash_level >= 15) p->boost15_frames++, p->dash_bucket[b]++;
        if (t >= AC_S3_SHARE_SPAN && t % 60 == 59) {
            uint32_t hi = 0;
            for (unsigned k = 0; k < AC_S3_SHARE_SPAN / 60; k++) hi += p->dash_bucket[k];
            if (hi * 4 > (uint32_t)AC_S3_SHARE_SPAN * 3)
                raise_flag(r, player, AC_S3, AC_LOW, (Facts){0, (int)hi, AC_S3_SHARE_SPAN * 45 / 100, 30, 0, 0},
                           "boosted at level 15 or more for %u of %d frames", hi, AC_S3_SHARE_SPAN);
        }
        p->dash_run = s->dash_frames > 0 ? p->dash_run + 1 : 0;
        if (p->dash_run > AC_S3_DASH_RUN)
            raise_flag(r, player, AC_S3, AC_LOW, (Facts){0, (int)p->dash_run, AC_S3_DASH_RUN, 0, 0, 0},
                       "a boost ran for %u frames without a pause", p->dash_run);
        p->oor_run = s->dash_level > AC_S3_LEVEL_MAX || s->dash_frames > AC_S3_FRAMES_MAX ? p->oor_run + 1 : 0;
        if (p->oor_run >= 3)
            raise_flag(r, player, AC_S3, AC_LOW, (Facts){0, s->dash_level, AC_S3_LEVEL_MAX, 0, 0, 0},
                       "boost level %d / %d frames, out of the game's range", s->dash_level, s->dash_frames);
        p->star_run = s->star > 0 ? p->star_run + 1 : 0;
        if (p->star_run > AC_S5_STAR && (!p->star_use_tick || t - p->star_use_tick > AC_S5_STAR))
            raise_flag(r, player, AC_S5, AC_LOW, (Facts){AC_STAR, (int)p->star_run, AC_S5_STAR, 0, 0, 0},
                       "a star ran for %u frames without a Super Star use", p->star_run);
    }
    p->mega_run = fl & AC_F_STATE0 ? p->mega_run + 1 : 0;
    if (p->mega_run > AC_S5_MEGA)
        raise_flag(r, player, AC_S5, AC_LOW, (Facts){AC_MEGA, (int)p->mega_run, AC_S5_MEGA, 0, 0, 0},
                   "the x1.05 state ran for %u frames", p->mega_run);
    uint32_t bit = 1u << player, was = r->killers;
    r->killers = fl & AC_F_KILLER ? r->killers | bit : r->killers & ~bit;
    if (!(was & bit) && (r->killers & bit)) {
        int n = 0;
        for (uint32_t m = r->killers; m; m &= m - 1) n++;
        if (n > AC_S5_KILLERS)
            raise_flag(r, player, AC_S5, AC_LOW, (Facts){AC_KILLER, n, AC_S5_KILLERS, 0, 0, 0},
                       "%d karts in Bullet Bill at once (course cannons do it too)", n);
    }

    if (t > AC_WIN) window(r, player, p, t);
}

// ---- the trace ------------------------------------------------------------------------------------------------------
static size_t put(char *out, size_t n, size_t k, const char *fmt, ...) {
    if (k + 1 >= n) return k;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(out + k, n - k, fmt, ap);
    va_end(ap);
    if (w < 0) return k;
    return k + (size_t)w < n ? k + (size_t)w : n - 1;
}

static float pct(const struct ac_player *p, uint32_t num, uint32_t den) {
    if (!p->clean) return 0;
    uint64_t want = ((uint64_t)p->clean * num + den - 1) / den, seen = 0;
    for (int b = 0; b < AC_HIST; b++)
        if ((seen += p->hist[b]) >= want) return ((float)b + 0.5f) * 0.02f;
    return (float)AC_HIST * 0.02f;
}

size_t ac_race_summary(const struct ac_race *r, char *out, size_t n) {
    if (!n) return 0;
    out[0] = 0;
    int karts = 0, local = 0;
    for (int i = 0; i < AC_PLAYERS; i++) karts += r->p[i].seen, local += r->p[i].seen && r->p[i].local;
    int u = ac_units_state(r);
    return put(out, n, 0,
               "race frame %u (%.0f s), %d karts (%d local), mode %d%s, clock %s (local kart from frame %d), units %s "
               "(ratio %.3f over %u), speed rules %s; flags: %d high, %d low%s",
               r->frame, r->frame / 60.0, karts, local, r->mode, battle(r) ? " (battle)" : "",
               clock_trusted(r) ? "trusted" : "not trusted", r->local_first,
               u > 0 ? "confirmed" : u < 0 ? "WRONG" : "not judged", (double)ac_units_ratio(r), r->units.n,
               speed_trusted(r) ? "trusted" : r->speed_demoted ? "LOW only (this PC's kart went over the class bound)"
                                                                 : "LOW only (units)",
               r->raised[AC_HIGH], r->raised[AC_LOW], r->lost ? " (some lost: queue full)" : "");
}

size_t ac_player_summary(const struct ac_race *r, int player, char *out, size_t n) {
    if (!n) return 0;
    out[0] = 0;
    if (player < 0 || player >= AC_PLAYERS || !r->p[player].seen) return 0;
    const struct ac_player *p = &r->p[player];
    size_t k = put(out, n, 0, "p%d %s %u updates | items %u", player, p->local ? "LOCAL" : "remote", p->ticks, p->nuse);
    uint32_t have = p->nuse < AC_USES ? p->nuse : AC_USES, from = p->nuse - have;
    for (uint32_t u = 0; u < have && u < 32; u++) {
        uint32_t at = (from + u) % AC_USES;
        k = put(out, n, k, "%s%u@%u", u ? "," : " [", p->use_kind[at], p->use_tick[at]);
    }
    if (have) k = put(out, n, k, have > 32 ? ",...]" : "]");
    k = put(out, n, k, " dups %u obtains %u", p->dups, p->obtains);
    k = put(out, n, k,
            " | speed %u of %u windows clean, p50 %.3f p95 %.3f p99 %.3f max %.3f (3d %.3f) | vel max %.3f top max %.3f "
            "cc %d",
            p->clean, p->windows, (double)pct(p, 50, 100), (double)pct(p, 95, 100), (double)pct(p, 99, 100),
            (double)p->vmax, (double)p->vmax3, (double)p->vel_max, (double)p->top_max, p->cc);
    k = put(out, n, k,
            " | dash level max %d frames max %d, level>=15 %u frames, star max %d | killer %u glide %u respawn %u, jumps "
            "%u (%u big) | S2 total %u",
            p->level_max, p->frames_max, p->boost15_frames, p->star_max, p->killer_frames, p->glide_frames,
            p->respawn_frames, p->jumps, p->big_jumps, p->total_s2);
    int any = 0;
    for (int rule = 0; rule < AC_RULES; rule++) {
        if (!p->fired[rule]) continue;
        k = put(out, n, k, "%s%s:%s%s", any++ ? " " : " | raised ", ac_rule_name(rule),
                p->fired[rule] == AC_HIGH ? "HIGH" : "low", p->low_only[rule] ? "(not trusted)" : "");
    }
    return k;
}
