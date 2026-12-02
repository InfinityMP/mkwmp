// swkbdhook.c: the game's ShowKeyboardArg read as mkw-recomp reads it, which entry takes a code, the answer written into
// the game's String. The overlay, the log and the runtime are stubs.
//
//   & $zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra -Werror -o scratch\test_swkbd.exe `
//       native\probe\tests\test_swkbd.c native\probe\src\swkbdhook.c
#include "../src/swkbdhook.h"
#include "../src/ingame.h"
#include "../src/rtapi.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

RtApi g_rt;
void mkwmp_log(const char *fmt, ...) { (void)fmt; }
int mkwmp_config_nextendo(void) { return 0; }
int probe_online(void) { return 1; }   // guesthook.c's: the hooks are not called here
int plat_getenv(const char *name, char *buf, size_t cap) { (void)name; (void)buf; (void)cap; return 0; }
int ingame_tier(void) { return INGAME_NONE; }
int ingame_text_entry(const char *t, int a, int b, int d, char *o, size_t c) { (void)t; (void)a; (void)b; (void)d; (void)o; (void)c; return -1; }

static uint8_t arg[0x520];
static void put32(int off, uint32_t v) { memcpy(arg + off, &v, 4); }
static void put_text(int off, const char *s) {
    for (int i = 0; s[i]; i++) { uint16_t u = (uint8_t)s[i]; memcpy(arg + off + 2 * i, &u, 2); }
}

int main(void) {
    SwkbdCode r;
    // the Room ID search as the game asks for it (1.8.0, live): download code, 6-6, header text
    memset(arg, 0, sizeof arg);
    put32(SWKBD_TYPE, 0), put32(SWKBD_DISABLED, 0x80), put32(SWKBD_MAX_LEN, 6), put32(SWKBD_MIN_LEN, 6);
    put_text(SWKBD_HEADER, "Insira ID do grupo");
    CHECK(swkbd_read_request(arg, &r) == 1);
    CHECK(r.min == 6 && r.max == 6 && !r.numeric && r.download_code && !r.utf8 && !strcmp(r.prompt, "Insira ID do grupo"));
    // the server picks the entry; MKWMP_CODE_KEYS forces it
    CHECK(swkbd_digits_only(&r, 0, 0) == 1);   // MKWMP server: the number pad
    CHECK(swkbd_digits_only(&r, 1, 0) == 0);   // Nextendo: the keyboard with letters
    CHECK(swkbd_digits_only(&r, 1, 1) == 1);   // digits forced
    CHECK(swkbd_digits_only(&r, 0, 2) == 0);   // letters forced
    // a numeric request is always the pad
    put32(SWKBD_TYPE, SWKBD_TYPE_NUMPAD), put32(SWKBD_DISABLED, 0);
    CHECK(swkbd_read_request(arg, &r) == 1 && r.numeric && swkbd_digits_only(&r, 1, 2) == 1);
    // not a code: a name (no download-code bit), a long code, a password
    put32(SWKBD_TYPE, 0), put32(SWKBD_DISABLED, 0), put32(SWKBD_MAX_LEN, 10);
    CHECK(swkbd_read_request(arg, &r) == 0);
    put32(SWKBD_DISABLED, 0x80), put32(SWKBD_MAX_LEN, 16);
    CHECK(swkbd_read_request(arg, &r) == 0);
    put32(SWKBD_MAX_LEN, 6), put32(SWKBD_PASSWORD, 1);
    CHECK(swkbd_read_request(arg, &r) == 0);
    // the guide text when there is no header
    memset(arg, 0, sizeof arg);
    put32(SWKBD_DISABLED, 0x80), put32(SWKBD_MAX_LEN, 6);
    put_text(SWKBD_GUIDE, "Room ID");
    CHECK(swkbd_read_request(arg, &r) == 1 && !strcmp(r.prompt, "Room ID") && r.min == 0);
    // no max: the applet's 500 (not a code)
    put32(SWKBD_MAX_LEN, 0);
    CHECK(swkbd_read_request(arg, &r) == 0 && r.max == 500);

    // the answer: UTF-16 (the game's), cut to the buffer, NUL-terminated; UTF-8
    uint16_t u[8];
    memset(u, 0xff, sizeof u);
    uint64_t str[2] = {(uint64_t)(uintptr_t)u, sizeof u};
    swkbd_write_answer(str, 0, "2AL01P");
    CHECK(u[0] == '2' && u[1] == 'A' && u[5] == 'P' && u[6] == 0 && u[7] == 0xffff);
    str[1] = 8;   // four units: three and the terminator
    swkbd_write_answer(str, 0, "123456");
    CHECK(u[0] == '1' && u[2] == '3' && u[3] == 0);
    char b[5];
    uint64_t s8[2] = {(uint64_t)(uintptr_t)b, sizeof b};
    swkbd_write_answer(s8, 1, "123456");
    CHECK(!strcmp(b, "1234"));
    swkbd_write_answer(s8, 1, "");
    CHECK(b[0] == 0);
    uint64_t none[2] = {0, 0};
    swkbd_write_answer(none, 0, "x");   // no buffer: nothing written, no crash

    // a code typed on the keyboard with letters (native mode): upper case, A-Z 0-9 only, at least the minimum
    char code[16] = " y5h0-q1 ";
    CHECK(swkbd_clean_code(code, 6) == 1 && !strcmp(code, "Y5H0Q1"));
    char short_code[16] = "ab c";
    CHECK(swkbd_clean_code(short_code, 6) == 0 && !strcmp(short_code, "ABC"));

    printf(failures ? "FAILED: %d\n" : "ok\n", failures);
    return failures != 0;
}
