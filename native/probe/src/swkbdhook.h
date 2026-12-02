// The game's code entry (nn::swkbd::ShowKeyboard: "search group ID", the Room ID) on the launcher's on-screen keyboard in
// the overlay (ingame.h ingame_text_entry), instead of mkw-recomp's digits-only number pad: Nextendo's Room IDs have letters
// ("2AL01P"), which that pad cannot type.
//
// The game asks for the Room ID as a download code (InvalidChar bit 7, 6 characters: "Insira ID do grupo" 6-6, disabled
// keys 0x80) on every server. What the player gets:
//   - an MKWMP server (six-digit Room IDs), or a numeric request: the centred number pad;
//   - Nextendo: the keyboard's sheet, A-Z and 0-9, typed upper case.
//   MKWMP_CODE_KEYS=digits / letters forces the pad / the keyboard for every code (e.g. once Nextendo's are digits);
//   MKWMP_CODE_KEYS=0 leaves the game's codes to mkw-recomp's number pad.
// Any other request (a name, a password, a long text), and one the overlay cannot take (no launcher view, the fonts not
// baked yet, no frame within 3 s), goes to the runtime's own ShowKeyboard as before.
//
// Native mode (mkw-recomp 0.1.21+, no in-game page of the mod's own): the runtime's native overlay draws the entry with
// its UI kit (our on-screen keyboard and number pad), but opens every short code as the number pad. On Nextendo the mod
// clears the request's download-code bit for that call, so the kit opens its keyboard with letters, and makes the answer
// a code (A-Z 0-9, upper case). MKWMP servers keep the number pad.
//
// ShowKeyboardArg offsets: mkw-recomp's runtime/sdk/swkbd/swkbd.c (MacNativeGames' totk swkbd_host.c), SDK 19.3.3.
#ifndef MKWMP_SWKBDHOOK_H
#define MKWMP_SWKBDHOOK_H

#include <stdint.h>

enum {
    SWKBD_TYPE = 0x00, SWKBD_DISABLED = 0x1c, SWKBD_HEADER = 0x24, SWKBD_SUB = 0xa6, SWKBD_GUIDE = 0x1a8,
    SWKBD_MAX_LEN = 0x3ac, SWKBD_MIN_LEN = 0x3b0, SWKBD_PASSWORD = 0x3b4, SWKBD_UTF8 = 0x3bd,
    SWKBD_TYPE_NUMPAD = 1, SWKBD_DOWNLOAD_CODE = 1u << 7, SWKBD_CANCELED = 0x29f,
};

typedef struct {
    char prompt[0x101 * 3 + 1];   // header, else guide, else sub text (UTF-8)
    int min, max, numeric, password, utf8, download_code;
} SwkbdCode;

// From mkw_plugin_init, after overlay_install (before the game loads). 1: the game's codes are the overlay's.
int swkbd_install(void);

// (tests) The request at arg; 1 when it is a code (a number, or a download code of at most 12 characters, no password).
int swkbd_read_request(const uint8_t *arg, SwkbdCode *r);
// (tests) Whether the number pad (1) or the keyboard (0) takes it: force 0 by the server, 1 digits, 2 letters.
int swkbd_digits_only(const SwkbdCode *r, int nextendo, int force);
// (tests) The answer into the game's String {pointer, byte size}: UTF-8 or UTF-16, cut to fit, NUL-terminated.
void swkbd_write_answer(uint64_t *str, int utf8, const char *text);
// (tests) A typed code made the game's: letters upper case, anything but A-Z 0-9 dropped. 1 when at least min are left.
int swkbd_clean_code(char *text, int min);

#endif
