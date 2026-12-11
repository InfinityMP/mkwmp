// The game's code entry on the launcher's on-screen keyboard (swkbdhook.h).
#include "swkbdhook.h"

#include "config.h"
#include "guesthook.h"
#include "ingame.h"
#include "log.h"
#include "plat.h"
#include "rtapi.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static const char kShowKeyboard[] = "_ZN2nn5swkbd12ShowKeyboardEPNS0_6StringERKNS0_15ShowKeyboardArgE";
static GuestFn g_stock;   // the runtime's own ShowKeyboard (its number pad, MKW_SWKBD_ANSWER, its log line)
static int g_force;       // MKWMP_CODE_KEYS: 0 by the server, 1 digits (the number pad), 2 letters and digits (the keyboard)

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

// UTF-16 (at most max units, up to a NUL) -> UTF-8, NUL-terminated in cap bytes.
static void utf16_to_utf8(const uint16_t *s, size_t max, char *out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < max && s[i] && cap; i++) {
        uint32_t c = s[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < max && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000)
            c = 0x10000 + ((c - 0xd800) << 10) + (s[++i] - 0xdc00);
        else if (c >= 0xd800 && c < 0xe000) c = 0xfffd;
        char b[4];
        size_t k;
        if (c < 0x80) b[0] = (char)c, k = 1;
        else if (c < 0x800) b[0] = (char)(0xc0 | c >> 6), b[1] = (char)(0x80 | (c & 0x3f)), k = 2;
        else if (c < 0x10000) b[0] = (char)(0xe0 | c >> 12), b[1] = (char)(0x80 | ((c >> 6) & 0x3f)), b[2] = (char)(0x80 | (c & 0x3f)), k = 3;
        else b[0] = (char)(0xf0 | c >> 18), b[1] = (char)(0x80 | ((c >> 12) & 0x3f)), b[2] = (char)(0x80 | ((c >> 6) & 0x3f)), b[3] = (char)(0x80 | (c & 0x3f)), k = 4;
        if (o + k + 1 > cap) break;
        memcpy(out + o, b, k);
        o += k;
    }
    if (cap) out[o < cap ? o : cap - 1] = 0;
}

int swkbd_read_request(const uint8_t *arg, SwkbdCode *r) {
    memset(r, 0, sizeof *r);
    int32_t max_len = (int32_t)rd32(arg + SWKBD_MAX_LEN), min_len = (int32_t)rd32(arg + SWKBD_MIN_LEN);
    r->max = max_len <= 0 || max_len > 500 ? 500 : max_len;
    r->min = min_len < 0 ? 0 : min_len > r->max ? r->max : min_len;
    r->numeric = rd32(arg + SWKBD_TYPE) == SWKBD_TYPE_NUMPAD;
    r->password = rd32(arg + SWKBD_PASSWORD) != 0;
    r->utf8 = arg[SWKBD_UTF8] != 0;
    const uint32_t disabled = rd32(arg + SWKBD_DISABLED);
    r->download_code = (disabled & SWKBD_DOWNLOAD_CODE) != 0;
    static const struct { int off; size_t max; } texts[] = {{SWKBD_HEADER, 0x40}, {SWKBD_GUIDE, 0x100}, {SWKBD_SUB, 0x80}};
    for (size_t i = 0; i < 3 && !r->prompt[0]; i++) {
        uint16_t t[0x101];
        memcpy(t, arg + texts[i].off, texts[i].max * 2);
        t[texts[i].max] = 0;
        utf16_to_utf8(t, texts[i].max, r->prompt, sizeof r->prompt);
    }
    // what mkw-recomp's number pad takes: a number, or a code of at most 12 characters (its swkbd_sdl.c wants_keypad)
    return !r->password && r->max <= 64 && (r->numeric || (r->download_code && r->max <= 12));
}

void swkbd_write_answer(uint64_t *str, int utf8, const char *text) {
    uint64_t buf = str[0], size = str[1];
    if (!buf || !size) return;
    size_t n = strlen(text);
    if (utf8) {
        if (n > size - 1) n = (size_t)size - 1;
        memcpy((void *)(uintptr_t)buf, text, n);
        ((char *)(uintptr_t)buf)[n] = 0;
        return;
    }
    size_t units = (size_t)(size / 2);   // one kept for the terminator
    if (!units) return;
    if (n > units - 1) n = units - 1;
    uint16_t *u = (uint16_t *)(uintptr_t)buf;
    for (size_t i = 0; i < n; i++) u[i] = (uint8_t)text[i];   // the keyboard types ASCII only (A-Z 0-9)
    u[n] = 0;
}

int swkbd_digits_only(const SwkbdCode *r, int nextendo, int force) {
    if (force == 1) return 1;
    if (force == 2) return r->numeric;
    // the game asks for its Room ID as a download code (letters and digits) whatever the server: an MKWMP server's are six
    // digits (the number pad), Nextendo's have letters ("2AL01P": the keyboard)
    return r->numeric || !nextendo;
}

// Result ShowKeyboard(String *out, const ShowKeyboardArg &arg); String = {pointer, byte size}
static void ov_show_keyboard(Cpu *c) {
    if (!probe_online()) {   // offline: the game's own keyboard (Room IDs are typed online)
        g_stock(c);
        return;
    }
    uint64_t *str = (uint64_t *)(uintptr_t)c->x[0];
    const uint8_t *arg = (const uint8_t *)(uintptr_t)c->x[1];
    SwkbdCode req;
    if (!str || !arg || !swkbd_read_request(arg, &req)) {
        g_stock(c);
        return;
    }
    const int digits = swkbd_digits_only(&req, mkwmp_config_nextendo(), g_force);
    char text[80];
    int away = g_rt.core_away ? g_rt.core_away() : 0;   // the other guest threads run on while the player types
    const int r = ingame_text_entry(req.prompt, req.min, req.max, digits, text, sizeof text);
    if (g_rt.core_back) g_rt.core_back(&away);
    if (r < 0) {
        mkwmp_log("keyboard: the game's \"%s\" goes to mkw-recomp's own entry (the overlay cannot show its keyboard now)", req.prompt);
        g_stock(c);
        return;
    }
    if (r) swkbd_write_answer(str, req.utf8, text);
    else swkbd_write_answer(str, req.utf8, "");
    mkwmp_log("keyboard: the game's \"%s\" (%d-%d, %s) on the overlay's %s: %s%s%s", req.prompt, req.min, req.max,
              req.numeric ? "a number" : "a code", digits ? "number pad" : "keyboard", r ? "\"" : "cancelled", r ? text : "",
              r ? "\"" : "");
    c->x[0] = r ? 0 : SWKBD_CANCELED;
}

int swkbd_clean_code(char *text, int min) {
    size_t k = 0;
    for (size_t i = 0; text[i]; i++) {
        char ch = text[i];
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) text[k++] = ch;
    }
    text[k] = 0;
    return (int)k >= min;
}

// The game's String {pointer, byte size} as UTF-8 (ASCII is all a code keeps): UTF-16 narrowed, other units dropped.
static void read_answer(const uint64_t *str, int utf8, char *out, size_t cap) {
    uint64_t buf = str[0], size = str[1];
    out[0] = 0;
    if (!buf || !size || !cap) return;
    size_t o = 0;
    if (utf8) {
        const char *s = (const char *)(uintptr_t)buf;
        for (size_t i = 0; i < size && s[i] && o + 1 < cap; i++) out[o++] = s[i];
    } else {
        const uint16_t *u = (const uint16_t *)(uintptr_t)buf;
        for (size_t i = 0; i < size / 2 && u[i] && o + 1 < cap; i++)
            if (u[i] < 0x80) out[o++] = (char)u[i];
    }
    out[o] = 0;
}

// Native mode ("ui" extension): mkw-recomp's native overlay draws the game's entry with its UI kit (our on-screen
// keyboard, kit_layers.cpp), but opens it as the number pad for every code of at most 12 characters (swkbd_sdl.c
// wants_keypad: the download-code bit). For a code on Nextendo, whose Room IDs have letters, the bit is cleared for
// this one call so the kit opens its keyboard with letters; the answer is then made a code (A-Z 0-9, upper case).
static void ov_relay_keyboard(Cpu *c) {
    if (!probe_online()) {   // offline: the game's own keyboard (Room IDs are typed online)
        g_stock(c);
        return;
    }
    uint64_t *str = (uint64_t *)(uintptr_t)c->x[0];
    uint8_t *arg = (uint8_t *)(uintptr_t)c->x[1];
    SwkbdCode req;
    if (!str || !arg || !swkbd_read_request(arg, &req) || swkbd_digits_only(&req, mkwmp_config_nextendo(), g_force)) {
        g_stock(c);
        return;
    }
    uint32_t disabled;
    memcpy(&disabled, arg + SWKBD_DISABLED, 4);
    const uint32_t letters = disabled & ~(uint32_t)SWKBD_DOWNLOAD_CODE;
    memcpy(arg + SWKBD_DISABLED, &letters, 4);   // the game's own argument, put back right after
    g_stock(c);
    memcpy(arg + SWKBD_DISABLED, &disabled, 4);
    if (c->x[0] != 0) {
        mkwmp_log("keyboard: the game's \"%s\" on mkw-recomp's keyboard with letters: cancelled", req.prompt);
        return;
    }
    char text[80];
    read_answer(str, req.utf8, text, sizeof text);
    const int ok = swkbd_clean_code(text, req.min);
    if ((int)strlen(text) > req.max) text[req.max] = 0;
    swkbd_write_answer(str, req.utf8, ok ? text : "");
    if (!ok) c->x[0] = SWKBD_CANCELED;
    mkwmp_log("keyboard: the game's \"%s\" (%d-%d) on mkw-recomp's keyboard with letters: %s%s%s", req.prompt, req.min,
              req.max, ok ? "\"" : "too short, cancelled", ok ? text : "", ok ? "\"" : "");
}

int swkbd_install(void) {
    char v[16] = "";
    if (plat_getenv("MKWMP_CODE_KEYS", v, sizeof v)) {
        if (!strcmp(v, "0") || !strcmp(v, "off")) {
            mkwmp_log("keyboard: off (MKWMP_CODE_KEYS=%s): the game's codes go to mkw-recomp's number pad", v);
            return 0;
        }
        g_force = !strcmp(v, "digits") ? 1 : !strcmp(v, "letters") ? 2 : 0;
    }
    if (!g_rt.override || !g_rt.stock || !g_rt.guest_modules || g_rt.guest_modules() != 0) {
        mkwmp_log("keyboard: the game's code entry cannot be taken over here (no stock handler, or too late)");
        return 0;
    }
    g_stock = g_rt.stock(kShowKeyboard);
    if (!g_stock) {
        mkwmp_log("keyboard: the runtime has no ShowKeyboard of its own to fall back on: left to it");
        return 0;
    }
    if (ingame_tier() != INGAME_EXACT) {
        if (g_force == 1) {
            mkwmp_log("keyboard: the game's codes go to mkw-recomp's number pad (MKWMP_CODE_KEYS=digits)");
            return 0;
        }
        g_rt.override(kShowKeyboard, ov_relay_keyboard);
        mkwmp_log("keyboard: the game's codes (Room ID) on mkw-recomp's own entry: the number pad%s",
                  g_force == 2 ? ", the keyboard with letters for a code (MKWMP_CODE_KEYS=letters)"
                  : " on MKWRecompMP servers, the keyboard with letters on Nextendo");
        return 1;
    }
    g_rt.override(kShowKeyboard, ov_show_keyboard);
    mkwmp_log("keyboard: the game's codes (Room ID) are typed on the overlay: the number pad%s",
              g_force == 1 ? " (MKWMP_CODE_KEYS=digits)" : g_force == 2 ? ", letters only for a code (MKWMP_CODE_KEYS=letters)"
              : " on MKWRecompMP servers, the keyboard with letters on Nextendo");
    return 1;
}
