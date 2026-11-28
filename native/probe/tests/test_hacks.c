// No online play with mkw-recomp's cheating hacks (hacks.h): the settings as the mod reads them, the decision with and
// without the runtime's hacks_lock (plugin API 6), the refusal's log line and toast. A fake cfg_get, lock and toast.
//
//   $zig = "C:\Users\alcmo\tools\zig-x86_64-windows-0.15.2\zig.exe"
//   & $zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra -Werror -o scratch\test_hacks.exe `
//       native\probe\tests\test_hacks.c native\probe\src\hacks.c
//   scratch\test_hacks.exe
#include "../src/hacks.h"
#include "../src/rtapi.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

RtApi g_rt;

static int failures, checks;
#define CHECK(c) do { ++checks; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

// ---- the fakes
static char g_line[512];
static int g_lines;
void mkwmp_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_line, sizeof g_line, fmt, ap);
    va_end(ap);
    ++g_lines;
}

static const char *g_keys[16], *g_values[16];
static int g_n;
static void set(const char *key, const char *value) {
    for (int i = 0; i < g_n; ++i)
        if (!strcmp(g_keys[i], key)) { g_values[i] = value; return; }
    g_keys[g_n] = key, g_values[g_n] = value, ++g_n;
}
static const char *get(const char *key) {
    for (int i = 0; i < g_n; ++i)
        if (!strcmp(g_keys[i], key)) return g_values[i];
    return NULL;
}

static int g_lock_mask, g_lock_calls, g_locked;
static int fake_lock(int locked) {
    ++g_lock_calls;
    g_locked = locked;
    return locked ? g_lock_mask : 0;
}
static char g_toast[400];
static int g_toasts;
static void fake_toast(const char *title, const char *body) {
    snprintf(g_toast, sizeof g_toast, "%s | %s", title, body);
    ++g_toasts;
}

int main(void) {
    // ---- the runtime's cfg-bool
    CHECK(!hacks_cfg_bool(NULL) && !hacks_cfg_bool("") && !hacks_cfg_bool("0") && !hacks_cfg_bool("off") && !hacks_cfg_bool("False"));
    CHECK(!hacks_cfg_bool("no") && !hacks_cfg_bool(" OFF ") && !hacks_cfg_bool("maybe"));
    CHECK(hacks_cfg_bool("1") && hacks_cfg_bool("on") && hacks_cfg_bool("TRUE") && hacks_cfg_bool("yes") && hacks_cfg_bool("2") && hacks_cfg_bool("-1"));

    // ---- the scan: only what can be used to cheat
    CHECK(hacks_scan(NULL) == 0 && hacks_scan(get) == 0);
    set("MKW_UNLOCK_ALL", "1"), set("MKW_SKIP_MOVIES", "1"), set("MKW_QUICK_RACE", "vs"), set("MKW_CLASSIC_GP", "1"), set("MKW_CLASSIC_VS", "1");
    CHECK(hacks_scan(get) == 0); // allowed online
    set("MKW_TURBO", "off");
    CHECK(hacks_scan(get) == 0);
    set("MKW_TURBO", "");
    CHECK(hacks_scan(get) == 0);
    set("MKW_TURBO", "2x");
    CHECK(hacks_scan(get) == HACK_TURBO);
    set("MKW_TURBO", "off");
    set("MKW_FREEZE_KEYS", "0");
    CHECK(hacks_scan(get) == 0);
    set("MKW_FREEZE_KEYS", "on");
    CHECK(hacks_scan(get) == HACK_FREEZE);
    set("MKW_FREEZE_KEYS", "");
    set("MKW_SEED", "  ");
    CHECK(hacks_scan(get) == 0);
    set("MKW_SEED", "1234");
    CHECK(hacks_scan(get) == HACK_SEED);
    set("MKW_SEED", "");
    set("MKW_INPUT_SCRIPT", "race.txt");
    CHECK(hacks_scan(get) == HACK_INPUT_SCRIPT);
    set("MKW_INPUT_SCRIPT", "");
    set("MKW_LOGIC_HZ", "60");
    CHECK(hacks_scan(get) == 0);
    set("MKW_LOGIC_HZ", "120");
    CHECK(hacks_scan(get) == HACK_LOGIC_HZ);
    set("MKW_TURBO", "4");
    CHECK(hacks_scan(get) == (HACK_TURBO | HACK_LOGIC_HZ));

    // ---- the words
    char out[200];
    hacks_describe(HACK_TURBO | HACK_LOGIC_HZ, 1, out, sizeof out);
    CHECK(!strcmp(out, "MKW_TURBO MKW_LOGIC_HZ"));
    hacks_describe(HACK_TURBO | HACK_FREEZE, 0, out, sizeof out);
    CHECK(!strcmp(out, "Turbo, Freeze keys"));
    CHECK(hacks_describe(0, 0, out, sizeof out) == 0 && !out[0]);

    // ---- the decision: without the lock the settings; with it only what the runtime could not neutralise (and only the
    // cheating bits of its mask: Unlock everything 64, Straight to 128, Skip movies 256, Classic 16 never count)
    CHECK(hacks_decide(HACK_TURBO, 0, 0) == HACK_TURBO);
    CHECK(hacks_decide(HACK_TURBO | HACK_FREEZE, 1, 0) == 0);
    CHECK(hacks_decide(HACK_TURBO, 1, HACK_SEED) == HACK_SEED);
    CHECK(hacks_decide(0, 1, 16 | 64 | 128 | 256) == 0);
    CHECK(hacks_decide(0, 1, 32 | 256) == HACK_LOGIC_HZ);

    // ---- going online on plugin API 4 / 5 (no lock): refused with a log line and a toast naming the setting
    g_rt.cfg_get = get;
    hacks_set_runtime(NULL, fake_toast);
    set("MKW_LOGIC_HZ", "");
    set("MKW_TURBO", "4");
    CHECK(hacks_going_online() == HACK_TURBO);
    CHECK(strstr(g_line, "hacks: MKW_TURBO on: online refused") == g_line);
    CHECK(g_toasts == 1 && strstr(g_toast, "Online play is off") && strstr(g_toast, "Turbo is on: online play is off while mkw-recomp's hacks are on"));
    CHECK(hacks_going_online() == HACK_TURBO && g_toasts == 1); // the same refusal again: logged, not shown twice
    set("MKW_TURBO", "off");
    CHECK(hacks_going_online() == 0 && hacks_watch() == 0);
    // a hack turned on while online: the session ends (watch)
    set("MKW_FREEZE_KEYS", "1");
    g_lines = 0;
    CHECK(hacks_watch() == HACK_FREEZE && g_lines == 1 && strstr(g_line, "hacks: MKW_FREEZE_KEYS on: online refused (the online session ends)"));
    CHECK(g_toasts == 2 && strstr(g_toast, "Freeze keys is on"));
    set("MKW_FREEZE_KEYS", "0");

    // ---- plugin API 6: locked while online; the live ones neutralised by the runtime do not refuse
    hacks_set_runtime(fake_lock, fake_toast);
    set("MKW_TURBO", "4");
    g_lock_mask = 0;
    CHECK(hacks_going_online() == 0 && g_locked == 1);
    CHECK(hacks_watch() == 0 && g_locked == 1);
    hacks_offline();
    CHECK(g_locked == 0);
    // a boot-only one it could not neutralise (the seed): refused, and the lock released
    g_lock_mask = HACK_SEED | 64;
    CHECK(hacks_going_online() == HACK_SEED && g_locked == 0 && strstr(g_line, "hacks: MKW_SEED on: online refused"));
    CHECK(g_toasts == 3 && strstr(g_toast, "Same randomness every time is on"));
    const int calls = g_lock_calls;
    hacks_offline(); // released already: not asked again
    CHECK(g_lock_calls == calls);

    printf("test_hacks: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
