// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// No online play with mkw-recomp's cheating hacks (hacks.h).
#include "hacks.h"

#include "log.h"
#include "rtapi.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int same(const char *a, const char *b) {
    for (; *a && *b; ++a, ++b)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return !*a && !*b;
}

// the value without the blanks around it, in buf
static const char *trimmed(const char *v, char *buf, size_t cap) {
    if (!v) return "";
    while (*v == ' ' || *v == '\t') ++v;
    size_t n = strlen(v);
    while (n > 0 && (v[n - 1] == ' ' || v[n - 1] == '\t' || v[n - 1] == '\r' || v[n - 1] == '\n')) --n;
    if (n >= cap) n = cap - 1;
    memcpy(buf, v, n);
    buf[n] = 0;
    return buf;
}

int hacks_cfg_bool(const char *value) {
    char buf[64];
    const char *v = trimmed(value, buf, sizeof buf);
    if (!*v || same(v, "0") || same(v, "off") || same(v, "false") || same(v, "no")) return 0;
    if (same(v, "1") || same(v, "on") || same(v, "true") || same(v, "yes")) return 1;
    char *end = NULL;
    const long n = strtol(v, &end, 10);
    return end && end != v && !*end && n != 0;
}

// set: there is a value (not empty after the blanks)
static int set(const char *value) {
    char buf[64];
    return *trimmed(value, buf, sizeof buf) != 0;
}

unsigned hacks_scan(const char *(*get)(const char *key)) {
    if (!get) return 0;
    unsigned mask = 0;
    char buf[64];
    // Turbo: on unless empty or "off" (its values are speeds; "0", "false", "no" read as off too)
    const char *t = trimmed(get("MKW_TURBO"), buf, sizeof buf);
    if (*t && !same(t, "off") && !same(t, "0") && !same(t, "false") && !same(t, "no")) mask |= HACK_TURBO;
    if (hacks_cfg_bool(get("MKW_FREEZE_KEYS"))) mask |= HACK_FREEZE;
    if (set(get("MKW_SEED"))) mask |= HACK_SEED;
    if (set(get("MKW_INPUT_SCRIPT"))) mask |= HACK_INPUT_SCRIPT;
    const char *hz = trimmed(get("MKW_LOGIC_HZ"), buf, sizeof buf);
    if (*hz && strcmp(hz, "60") != 0) mask |= HACK_LOGIC_HZ;
    return mask;
}

static const struct {
    unsigned bit;
    const char *key, *words;
} kHacks[] = {
    {HACK_TURBO, "MKW_TURBO", "Turbo"},
    {HACK_FREEZE, "MKW_FREEZE_KEYS", "Freeze keys"},
    {HACK_SEED, "MKW_SEED", "Same randomness every time"},
    {HACK_INPUT_SCRIPT, "MKW_INPUT_SCRIPT", "An input script"},
    {HACK_LOGIC_HZ, "MKW_LOGIC_HZ", "A logic rate other than 60"},
};

size_t hacks_describe(unsigned mask, int keys, char *out, size_t cap) {
    if (!out || !cap) return 0;
    out[0] = 0;
    size_t n = 0;
    for (size_t i = 0; i < sizeof kHacks / sizeof kHacks[0]; ++i) {
        if (!(mask & kHacks[i].bit)) continue;
        const int w = snprintf(out + n, cap - n, "%s%s", n ? (keys ? " " : ", ") : "", keys ? kHacks[i].key : kHacks[i].words);
        if (w < 0 || (size_t)w >= cap - n) {
            n = strlen(out);
            break;
        }
        n += (size_t)w;
    }
    return n;
}

unsigned hacks_decide(unsigned scanned, int locked, int lock_mask) {
    // locked: the runtime neutralised the live ones; what it could not (and is on) is in its mask
    if (locked) return (unsigned)lock_mask & HACKS_BLOCKING;
    return scanned & HACKS_BLOCKING;
}

// ---- the runtime
static int (*g_lock)(int);
static void (*g_toast)(const char *, const char *);
static volatile int g_locked;     // hacks_lock(1) was called and not released
static volatile unsigned g_shown; // the mask last refused (shown once per change)

void hacks_set_runtime(int (*lock)(int), void (*toast)(const char *, const char *)) {
    g_lock = lock;
    g_toast = toast;
}

static unsigned decide_now(void) {
    const unsigned scanned = hacks_scan(g_rt.cfg_get);
    if (g_lock) {
        const int mask = g_lock(1);
        g_locked = 1;
        return hacks_decide(scanned, 1, mask);
    }
    return hacks_decide(scanned, 0, 0);
}

static void refused(unsigned mask, const char *what) {
    char keys[160], words[200];
    hacks_describe(mask, 1, keys, sizeof keys);
    hacks_describe(mask, 0, words, sizeof words);
    mkwmp_log("hacks: %s on: %s", keys, what);
    if (g_shown == mask) return;
    g_shown = mask;
    if (g_toast) {
        char body[320];
        // the runtime's menu is closed to players (menu_redirect): the launcher takes them out at its next online start
        snprintf(body, sizeof body, "%s %s on: online play is off while mkw-recomp's hacks are on. Close the game and press PLAY in MKWMP: it turns %s off.", words,
                 strchr(words, ',') ? "are" : "is", strchr(words, ',') ? "them" : "it");
        g_toast("Online play is off", body);
    }
}

void hacks_offline(void) {
    if (g_locked && g_lock) g_lock(0);
    g_locked = 0;
}

unsigned hacks_going_online(void) {
    const unsigned mask = decide_now();
    if (!mask) {
        g_shown = 0;
        return 0;
    }
    hacks_offline();
    refused(mask, "online refused");
    return mask;
}

unsigned hacks_watch(void) {
    const unsigned mask = decide_now();
    if (!mask) return 0;
    hacks_offline();
    refused(mask, "online refused (the online session ends)");
    return mask;
}
