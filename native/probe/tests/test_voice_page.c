// Options > Voice & Camera, the Online tab's "Voice" and the camera test page (work package M7 of
// docs/native-ui/PHASE3-MOD-ONLINE.md): ui/page_voice.c, ui/page_camera_test.c, online/voicedev.c and camlib.c's
// preview, against the fake "ui" extension (fake_ui.h) and a fake voice library and a fake camera library (the
// functions the real ones export, in place of the files).
//
//   python native/probe/build_plugin.py --test-ui        (also part of --test on Linux)
//
//   - the page's descriptors as text (snapshots): settings not read yet, voice on and off, device lists with names that
//     need JSON escapes, a saved device that is gone, the volumes, the test switches and the level bar, the library's
//     status (no microphone, devices in use), the camera rows, the muted players;
//   - what the player does lands in the mod's settings under the keys the game reads (voice, voice_input, voice_output,
//     voice_in_gain, voice_out_gain, camera, camera_view, camera_mirror, camera_device, mutes.1);
//   - the device tests: the library is called with the settings of the moment and again when one changes, the level bar
//     is a canvas (vertex counts), the test ends when the page is opened again, the core stops, or the toggle goes off;
//   - the camera test page: the preview starts and stops by itself, the canvas updates a texture from the newest frame
//     and draws two rectangles, nothing is started from the game's process;
//   - Online > Voice in the game: who talks, mute and unmute, no room;
//   - the loader: a folder without the library, then (when argv[3] names the folder of a built one) the real library's ABI.
// argv[1]: an empty folder; argv[2]: a folder to play the mod's folder (no library in it); argv[3]: the real voice library's
// folder (optional). MKWMP_DATA_DIR must name a temporary folder.
#undef NDEBUG
#include "fake_ui.h"

#include "../../camera/src/mkwmp_camera.h"
#include "../../voice/src/mkwmp_voice.h"
#include "../src/camlib.h"
#include "../src/online/core.h"
#include "../src/online/voicedev.h"
#include "../src/plat.h"
#include "../src/ui/page_voice.h"
#include "../src/ui/ui.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_text[32768];

#define EXPECT_TEXT(got, want)                                                                 \
    do {                                                                                       \
        if (strcmp((got), (want))) {                                                           \
            fprintf(stderr, "%s:%d: got\n%s\nwanted\n%s\n", __FILE__, __LINE__, (got), (want)); \
            assert(!"the text differs");                                                       \
        }                                                                                      \
    } while (0)

// ---- the fake voice library
static PlatLock g_vlock = PLAT_LOCK_INIT;
static struct {
    int active, hear, test_calls, stop_calls, chime_calls, level, status, refuse;
    char input[64], output[64], chime_output[64];
    int in_gain, out_gain, chime_gain, chime_polls;
    int room_known, room_relay;
    uint64_t room_id;
    int n_peers;
    mkwmp_voice_peer peers[4];
    int voice_status;
} fv;
static const char kVoiceDevices[] =
    "{\"inputs\":[{\"id\":\"in-1\",\"name\":\"Headset Mic\"},{\"id\":\"in-2\",\"name\":\"Webcam \\\"Mic\\\"\"}],"
    "\"outputs\":[{\"id\":\"out-1\",\"name\":\"Speakers\"},{\"id\":\"out-2\",\"name\":\"Caf\\u00e9 Headphones\"}]}";

static int v_devices(char *buf, int cap) {
    if ((int)sizeof kVoiceDevices > cap) return -1;
    memcpy(buf, kVoiceDevices, sizeof kVoiceDevices);
    return (int)sizeof kVoiceDevices - 1;
}
static int v_test_api(void) { return 1; }
static int v_test_mic(int on, int hear, const char *in, const char *out, int ig, int og) {
    plat_lock(&g_vlock);
    fv.test_calls++;
    int ok = !fv.refuse;
    if (on && ok) {
        fv.active = 1, fv.hear = hear;
        snprintf(fv.input, sizeof fv.input, "%s", in), snprintf(fv.output, sizeof fv.output, "%s", out);
        fv.in_gain = ig, fv.out_gain = og;
    } else if (!on) {
        fv.active = 0, fv.hear = 0;
    }
    plat_unlock(&g_vlock);
    return ok;
}
static int v_test_chime(const char *out, int og) {
    plat_lock(&g_vlock);
    fv.chime_calls++;
    snprintf(fv.chime_output, sizeof fv.chime_output, "%s", out);
    fv.chime_gain = og;
    fv.chime_polls = 3;   // the chime plays for three polls of the status
    plat_unlock(&g_vlock);
    return 1;
}
static int v_test_level(void) { return fv.active ? fv.level : 0; }
static int v_test_status(void) {
    plat_lock(&g_vlock);
    int st = fv.status;
    if (fv.active) st |= MKWMP_VOICE_TEST_ACTIVE | (fv.hear ? MKWMP_VOICE_TEST_HEARING : 0);
    if (fv.chime_polls > 0) st |= MKWMP_VOICE_TEST_CHIME, fv.chime_polls--;
    plat_unlock(&g_vlock);
    return st;
}
static void v_test_stop(void) {
    plat_lock(&g_vlock);
    fv.stop_calls++;
    fv.active = 0, fv.hear = 0;
    plat_unlock(&g_vlock);
}
static int v_peers(void *out, int cap) {
    int n = fv.n_peers < cap ? fv.n_peers : cap;
    memcpy(out, fv.peers, (size_t)n * sizeof fv.peers[0]);
    return n;
}
static int v_room_state(void *out) {
    mkwmp_voice_room *r = out;
    memset(r, 0, sizeof *r);
    if (!fv.room_known) return 0;
    r->relay = fv.room_relay, r->room_id = fv.room_id;
    return 1;
}
static int v_status(void) { return fv.voice_status; }
static const VoiceDevFns kVoiceFns = {.devices_json = v_devices, .test_api = v_test_api, .test_mic = v_test_mic,
                                      .test_chime = v_test_chime, .test_level = v_test_level, .test_status = v_test_status,
                                      .test_stop = v_test_stop, .peers = v_peers, .room_state = v_room_state, .status = v_status};

// ---- the fake camera library
static PlatLock g_clock = PLAT_LOCK_INIT;
static struct {
    int start_calls, stop_calls, mirror_calls, status;
    char device[64];
    int width, height, fps, mirror;
    uint32_t serial;   // the newest picture's
    int frames_wanted;
} fc;
static const char kCameras[] = "{\"devices\":[{\"id\":\"cam-a\",\"name\":\"Front camera\"},{\"id\":\"cam-b\",\"name\":\"USB camera\"}]}";
static int c_devices(char *buf, int cap) {
    if ((int)sizeof kCameras > cap) return -1;
    memcpy(buf, kCameras, sizeof kCameras);
    return (int)sizeof kCameras - 1;
}
static void c_start(const char *dev, int w, int h, int fps, int mirror) {
    plat_lock(&g_clock);
    if (fc.status == MKWMP_CAMERA_IDLE || strcmp(dev, fc.device) || w != fc.width || h != fc.height) {
        fc.start_calls++;
        if (fc.status == MKWMP_CAMERA_IDLE) fc.status = MKWMP_CAMERA_RUNNING;
    }
    snprintf(fc.device, sizeof fc.device, "%s", dev);
    fc.width = w, fc.height = h, fc.fps = fps;
    if (mirror != fc.mirror) fc.mirror_calls++;
    fc.mirror = mirror;
    plat_unlock(&g_clock);
}
static void c_set_mirror(int mirror) { fc.mirror = mirror; }
static void c_stop(void) {
    plat_lock(&g_clock);
    fc.stop_calls++;
    fc.status = MKWMP_CAMERA_IDLE;
    plat_unlock(&g_clock);
}
static int c_frame(uint8_t *rgba, int cap, uint32_t *serial) {
    plat_lock(&g_clock);
    int ok = fc.status == MKWMP_CAMERA_RUNNING && fc.serial && *serial != fc.serial && cap >= fc.width * fc.height * 4;
    if (ok) {
        for (int i = 0; i < fc.width * fc.height; i++) memcpy(rgba + 4 * i, (uint8_t[]){(uint8_t)i, 128, 64, 255}, 4);
        *serial = fc.serial;
    }
    plat_unlock(&g_clock);
    return ok;
}
static int c_status(void) { return fc.status; }
static const CamlibFns kCamFns = {.devices_json = c_devices, .start = c_start, .set_mirror = c_set_mirror, .stop = c_stop,
                                  .frame = c_frame, .status = c_status};

// ---- helpers
static int build(const char *id, int opened) { return fake_ui_build(MKW_UI_NAV_ITEM, id, opened, g_text, sizeof g_text); }
static int build_page(const char *id, int opened) { return fake_ui_build(MKW_UI_PAGE, id, opened, g_text, sizeof g_text); }
static int has(const char *line) { return strstr(g_text, line) != NULL; }

// Builds `id` until `line` is in it (the worker's jobs answer in their own time), up to 20 s.
static void wait_for(const char *id, const char *line) {
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until; plat_sleep_ms(2)) {
        build(id, 0);
        if (has(line)) return;
    }
    fprintf(stderr, "never came: %s\nin\n%s\n", line, g_text);
    assert(!"the page did not show it");
}
static void wait_setting(const char *key, const char *value) {
    char v[1025];
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until; plat_sleep_ms(2)) {
        const MkwUiApi *api = fake_ui_api();
        if (value ? fake_ui_setting_is(key, value) : !api->setting_get(api->ctx, key, v, sizeof v)) return;
    }
    fprintf(stderr, "setting %s is not \"%s\"\n", key, value ? value : "(none)");
    assert(!"the setting was not written");
}
static void wait_int(const int *p, int want) {
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until; plat_sleep_ms(2))
        if (*p == want) return;
    fprintf(stderr, "got %d, wanted %d\n", *p, want);
    assert(!"the library was not told");
}
static void wait_ge(const int *p, int want) {
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until; plat_sleep_ms(2))
        if (*p >= want) return;
    fprintf(stderr, "got %d, wanted at least %d\n", *p, want);
    assert(!"the library was not told enough");
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) {
        fprintf(stderr, "usage: test_voice_page <an empty folder> <a mod folder without the voice library> [<the voice library's folder>]\n");
        return 2;
    }
    const char *work = argv[1], *mod_dir = argv[2];
    char data[512] = "";
    assert(plat_getenv("MKWMP_DATA_DIR", data, sizeof data) && data[0]);   // never the player's folders
    (void)work;

    // ---- pure pieces
    VoiceDevice list[4];
    assert(voicedev_parse_list(kVoiceDevices, "inputs", list, 4) == 2);
    assert(!strcmp(list[0].id, "in-1") && !strcmp(list[0].name, "Headset Mic"));
    assert(!strcmp(list[1].name, "Webcam \"Mic\""));
    assert(voicedev_parse_list(kVoiceDevices, "outputs", list, 4) == 2 && !strcmp(list[1].name, "Caf\xc3\xa9 Headphones"));
    assert(voicedev_parse_list(kVoiceDevices, "outputs", list, 1) == 1);
    assert(voicedev_parse_list(kVoiceDevices, "nope", list, 4) == 0);
    assert(voicedev_parse_list("{\"devices\":[{\"id\":\"x\"}]}", "devices", list, 4) == 1 && !strcmp(list[0].name, "x"));
    // the ids the server and the lobby derive from a name (uuid5 of "mkwmp-user/<name in lower case>", first 8 bytes)
    assert(voicedev_account_of("Luz") == 889850241839813123ull);
    assert(voicedev_account_of("luz") == 889850241839813123ull);
    assert(voicedev_account_of("Bia") == 2213417755277090332ull);
    assert(voicedev_account_of("Ana_2") == 2591538236675678151ull);
    const uint64_t luz = voicedev_account_of("Luz"), bia = voicedev_account_of("Bia");

    voicedev_test_library(&kVoiceFns);
    camlib_test_library(&kCamFns);
    fv.room_known = 0;

    // ---- the start screen: Options > Voice & Camera
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, mod_dir);
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    assert(fake_ui_has(MKW_UI_NAV_ITEM, "options/voice") && fake_ui_has(MKW_UI_NAV_ITEM, "online/voice") &&
           fake_ui_has(MKW_UI_PAGE, "camera-test"));
    assert(fake_ui_has(MKW_UI_NAV_ITEM, "options/profile") && fake_ui_has(MKW_UI_NAV_ITEM, "online/status"));   // the others' stay
    fake_ui_setting("voice_input", "in-gone");   // chosen once, unplugged since
    fake_ui_setting("mutes.1", "123:Bia,456");
    assert(build("options/voice", 1) >= 1);
    wait_for("options/voice", "row_choice voice.in");
    wait_for("options/voice", "list_item mute.456");
    // the page, as the player sees it before touching anything: voice on (the default), the saved microphone gone, a
    // list of two outputs, no camera, two muted players. The meter and the test rows only with a library that has tests.
    build("options/voice", 0);
    EXPECT_TEXT(g_text,
        "section \"Voice\"\n"
        "row_toggle voice.on \"Use voice in private rooms\" on\n"
        "row_choice voice.in \"Microphone\" 3 [System default|Headset Mic|Webcam \"Mic\"|The saved device (not connected)]\n"
        "row_range voice.in_gain \"Microphone volume\" 100 1..100 step 1 fmt \"%.0f %%\"\n"
        "row_choice voice.out \"Output\" 0 [System default|Speakers|Caf\xc3\xa9 Headphones]\n"
        "row_range voice.out_gain \"Voice volume\" 100 1..100 step 1 fmt \"%.0f %%\"\n"
        "row_toggle voice.test \"Test microphone\" off\n"
        "row_action voice.chime \"Test output\" \"Play\"\n"
        "section \"Camera\"\n"
        "row_toggle camera.on \"Use camera in private rooms\" off\n"
        "section \"Muted players\"\n"
        "list_begin voice.mutes \"Nobody is muted.\"\n"
        "list_item mute.123 \"Bia\" \"\" icon=avatar [Unmute]\n"
        "list_item mute.456 \"Unknown player\" \"\" icon=avatar [Unmute]\n"
        "list_end\n");
    // (voice.in's index is 3: the saved device that is not listed)

    // -- the player's choices land in the settings the game reads
    fake_ui_value_int("voice.in", 2);          // "Webcam "Mic""
    build("options/voice", 0);
    wait_setting("voice_input", "in-2");
    fake_ui_value_num("voice.in_gain", 40);
    build("options/voice", 0);
    wait_setting("voice_in_gain", "40");
    fake_ui_value_int("voice.out", 2);
    build("options/voice", 0);
    wait_setting("voice_output", "out-2");
    fake_ui_value_int("voice.in", 0);          // the system default: the key goes away
    build("options/voice", 0);
    wait_setting("voice_input", NULL);
    fake_ui_value_int("voice.in", 1);
    build("options/voice", 0);
    wait_setting("voice_input", "in-1");
    wait_for("options/voice", "row_choice voice.in \"Microphone\" 1 ");

    // -- the microphone test: the library gets the settings of the moment
    fake_ui_value_int("voice.test", 1);
    build("options/voice", 0);
    wait_int(&fv.active, 1);
    assert(!strcmp(fv.input, "in-1") && !strcmp(fv.output, "out-2") && fv.in_gain == 40 && fv.out_gain == 100 && !fv.hear);
    wait_for("options/voice", "row_toggle voice.hear \"Hear myself\" off");
    assert(has("row_toggle voice.test \"Test microphone\" on\n") && has("progress \"Microphone level\" 0.00 \"0 %\" normal\n") &&
           !has("canvas"));
    fv.level = 50;
    build("options/voice", 0);
    assert(has("progress \"Microphone level\" 0.50 \"50 %\" normal\n"));
    fv.level = 100;
    build("options/voice", 0);
    assert(has("progress \"Microphone level\" 1.00 \"100 %\" error\n"));
    fv.level = 0;
    fake_ui_no_progress(1);   // a runtime without the progress descriptor: the bar is a canvas
    build("options/voice", 0);
    assert(has("canvas voice.meter 600x26\n") && !has("progress"));
    fake_ui_value_int("voice.hear", 1);
    build("options/voice", 0);
    wait_int(&fv.hear, 1);
    wait_for("options/voice", "row_toggle voice.hear \"Hear myself\" on");
    // a device or a level changed during the test is told to the library at once
    int calls = fv.test_calls;
    fake_ui_value_int("voice.in", 2);
    build("options/voice", 0);
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until && strcmp(fv.input, "in-2"); plat_sleep_ms(2)) {}
    assert(!strcmp(fv.input, "in-2") && fv.test_calls > calls && fv.hear);
    fake_ui_value_num("voice.out_gain", 70);
    build("options/voice", 0);
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until && fv.out_gain != 70; plat_sleep_ms(2)) {}
    assert(fv.out_gain == 70);
    // the library's own words, in the page's
    fv.status = MKWMP_VOICE_TEST_NO_MIC;
    build("options/voice", 0);
    assert(has("text warn \"No microphone was found. Plug one in or choose another.\"\n"));
    fv.status = MKWMP_VOICE_TEST_BUSY;
    build("options/voice", 0);
    assert(has("text warn \"Voice chat has the devices open now. Leave the room to test them.\"\n"));
    fv.status = MKWMP_VOICE_TEST_FAILED;
    build("options/voice", 0);
    assert(!has("did not start"));   // the failure is said when no test is wanted, not over a running one
    fv.status = 0;

    // -- the level bar is a canvas: a box, and a bar in it as wide as the level
    FakeCanvasResult r;
    build("options/voice", 0);
    fv.level = 0;
    assert(fake_ui_canvas("voice.meter", 600, 26, 0.016f, &r));
    assert(r.calls == 1 && r.lists == 1 && r.vertices == 4 && r.indices == 6 && r.commands == 1 && r.bad == 0 && r.untextured == 0);
    assert(r.min_x == 0 && r.max_x == 600 && r.max_y == 26);
    fv.level = 50;
    assert(fake_ui_canvas("voice.meter", 600, 26, 0.016f, &r));
    assert(r.vertices == 8 && r.indices == 12 && r.commands == 1 && r.bad == 0);
    assert(r.max_x == 600);   // the box; the bar below
    fv.level = 100;
    assert(fake_ui_canvas("voice.meter", 600, 26, 0.016f, &r) && r.vertices == 8 && r.bad == 0);
    fv.level = 0;   // it falls by itself, not at once
    assert(fake_ui_canvas("voice.meter", 600, 26, 0.1f, &r) && r.vertices == 8);
    int fell = 0;
    for (int i = 0; i < 30 && !fell; i++) fell = fake_ui_canvas("voice.meter", 600, 26, 0.1f, &r) && r.vertices == 4;
    assert(fell);
    assert(!fake_ui_canvas("nothing", 1, 1, 0.1f, &r));
    fake_ui_no_progress(0);

    // -- the output test and the end of the microphone test
    build("options/voice", 0);
    fake_ui_press("voice.chime");
    build("options/voice", 0);
    wait_ge(&fv.chime_calls, 1);
    assert(!strcmp(fv.chime_output, "out-2") && fv.chime_gain == 70);
    fake_ui_value_int("voice.test", 0);
    build("options/voice", 0);
    wait_int(&fv.active, 0);
    wait_for("options/voice", "row_toggle voice.test \"Test microphone\" off");
    assert(!has("voice.hear") && !has("voice.meter"));
    // the player comes back to the page after a test ended with it: it starts off, and a test left running is ended
    fake_ui_value_int("voice.test", 1);
    build("options/voice", 0);
    wait_int(&fv.active, 1);
    int stops = fv.stop_calls;
    build("options/voice", 1);
    wait_ge(&fv.stop_calls, stops + 1);
    wait_for("options/voice", "row_toggle voice.test \"Test microphone\" off");
    assert(fv.active == 0);
    // a library that refuses (voice chat has the devices): the switch does not stay on
    fv.refuse = 1;
    fake_ui_value_int("voice.test", 1);
    build("options/voice", 0);
    wait_for("options/voice", "row_toggle voice.test \"Test microphone\" off");
    fv.refuse = 0;

    // -- voice off: the rows go, the key is written
    fake_ui_value_int("voice.on", 0);
    build("options/voice", 0);
    wait_setting("voice", "0");
    build("options/voice", 0);
    assert(!has("voice.in ") && !has("voice.test") && has("row_toggle voice.on \"Use voice in private rooms\" off\n"));
    fake_ui_value_int("voice.on", 1);
    build("options/voice", 0);
    wait_setting("voice", "1");

    // -- the camera rows: the switch, "show my camera", the device, the consent warning, the test page
    fake_ui_value_int("camera.on", 1);
    build("options/voice", 0);
    wait_setting("camera", "1");
    wait_setting("camera_view", "1");
    wait_for("options/voice", "row_choice camera.device \"Camera\" 0 [First camera|Front camera|USB camera]");
    assert(has("row_toggle camera.mine \"Show my camera\" on\n"));
    assert(has("text warn \"The camera stays off until you accept the privacy policy (Mods > MKWRecompMP > Options > Privacy).\"\n"));
    assert(has("row_action camera.test \"Test camera\" \"Open\"\n"));
    fake_ui_value_int("camera.mine", 0);
    build("options/voice", 0);
    wait_setting("camera", "0");
    wait_setting("camera_view", "1");
    fake_ui_value_int("camera.device", 2);
    build("options/voice", 0);
    wait_setting("camera_device", "cam-b");
    fake_ui_setting("consent18", "1");
    build("options/voice", 1);
    wait_for("options/voice", "row_toggle camera.mine \"Show my camera\" off\n");
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until && has("privacy policy"); plat_sleep_ms(2)) build("options/voice", 0);
    assert(!has("privacy policy"));
    assert(has("row_choice camera.device \"Camera\" 2 "));
    fake_ui_press("camera.test");
    build("options/voice", 0);
    assert(fake_ui_opened() && !strcmp(fake_ui_opened(), "camera-test"));

    // -- unmuting a player writes the list the game reads every 2 s
    fake_ui_press_action("mute.123", 0);
    build("options/voice", 0);
    wait_setting("mutes.1", "456");
    wait_for("options/voice", "list_item mute.456");
    assert(!has("mute.123"));
    assert(!voicedev_is_muted(123) && voicedev_is_muted(456));

    // ---- the camera test page, in the start screen
    memset(&fc, 0, sizeof fc);
    assert(build_page("camera-test", 1) >= 1);   // the settings are read on the worker
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until && !has("canvas cam.preview"); plat_sleep_ms(2)) build_page("camera-test", 0);
    assert(has("canvas cam.preview 640x360\n"));
    // the preview asks for the settings' camera, mirror off, at the page's size
    wait_ge(&fc.start_calls, 1);
    assert(!strcmp(fc.device, "cam-b") && fc.width == 320 && fc.height == 180 && fc.fps == 15 && fc.mirror == 0);
    build_page("camera-test", 0);
    assert(has("busy \"Waiting for the first picture...\"\n") || has("busy \"Starting the camera...\"\n"));
    assert(has("text dim \"Camera: USB camera\"\n") && has("row_toggle cam.mirror \"Mirror my picture\" off\n"));
    assert(has("text dim \"Only you see this picture. It is not sent anywhere.\"\n"));
    // the canvas before any picture: the dark box alone
    int created0, updated0, destroyed0, created, updated, destroyed;
    fake_ui_texture_calls(&created0, &updated0, &destroyed0);
    assert(fake_ui_canvas("cam.preview", 640, 360, 0.016f, &r));
    assert(r.vertices == 4 && r.indices == 6 && r.commands == 1 && r.bad == 0 && r.max_x == 640 && r.max_y == 360);
    // a picture comes: a texture is made from it and drawn fitted in the box
    plat_lock(&g_clock);
    fc.serial = 1;
    plat_unlock(&g_clock);
    assert(fake_ui_canvas("cam.preview", 640, 360, 0.016f, &r));
    assert(r.vertices == 8 && r.indices == 12 && r.commands == 2 && r.bad == 0 && r.untextured == 0 && r.min_x == 0 && r.max_x == 640);
    fake_ui_texture_calls(&created, &updated, &destroyed);
    assert(created == created0 + 1 && updated == updated0);   // the texture of the picture (the white one was made before)
    // the same picture again: drawn, not uploaded again
    assert(fake_ui_canvas("cam.preview", 640, 360, 0.016f, &r) && r.vertices == 8 && r.commands == 2);
    fake_ui_texture_calls(&created, &updated, &destroyed);
    assert(updated == updated0);
    plat_lock(&g_clock);
    fc.serial = 2;
    plat_unlock(&g_clock);
    assert(fake_ui_canvas("cam.preview", 640, 360, 0.016f, &r) && r.vertices == 8);
    fake_ui_texture_calls(&created, &updated, &destroyed);
    assert(updated == updated0 + 1 && created == created0 + 1);
    // in a taller box the picture keeps its shape: 16:9 fitted into 400 x 400, centred
    assert(fake_ui_canvas("cam.preview", 400, 400, 0.016f, &r) && r.vertices == 8 && r.max_x == 400 && r.max_y == 400 && r.bad == 0);
    build_page("camera-test", 0);
    assert(!has("busy") && has("canvas cam.preview"));
    // the mirror switch is the mod's setting and goes to the capture
    fake_ui_value_int("cam.mirror", 1);
    build_page("camera-test", 0);
    wait_setting("camera_mirror", "1");
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until && !fc.mirror; plat_sleep_ms(2)) build_page("camera-test", 0);
    assert(fc.mirror == 1);
    assert(has("row_toggle cam.mirror \"Mirror my picture\" on\n") || (build_page("camera-test", 0), has("row_toggle cam.mirror \"Mirror my picture\" on\n")));
    // the camera in trouble
    fc.status = MKWMP_CAMERA_FAILED;
    build_page("camera-test", 0);
    assert(has("text error \"The camera could not be opened. Another program may be using it, or it was unplugged.\"\n"));
    fc.status = MKWMP_CAMERA_RUNNING;
    // the page is left (no more builds): the camera closes by itself
    wait_ge(&fc.stop_calls, 1);
    assert(fc.status == MKWMP_CAMERA_IDLE);

    // ---- the game's process: the camera test starts nothing
    assert(fake_ui_close() == 1);   // the core stops: the textures go, a test in the library ends
    fake_ui_texture_calls(&created, &updated, &destroyed);
    assert(destroyed >= 2);
    int starts = fc.start_calls;
    memset(&fv, 0, sizeof fv);
    fv.room_known = 1, fv.room_relay = 2, fv.room_id = 0x7700000000000001ull;
    fv.n_peers = 3;
    fv.peers[0] = (mkwmp_voice_peer){.account = luz, .seat = 0, .self = 1, .talking = 0};
    fv.peers[1] = (mkwmp_voice_peer){.account = bia, .seat = 1, .talking = 1};
    fv.peers[2] = (mkwmp_voice_peer){.account = 4242, .seat = 2, .muted = 1};
    fv.voice_status = MKWMP_VOICE_SUBSCRIBED | MKWMP_VOICE_RUNNING;
    fake_ui_reset(MKW_UI_HOST_GAME, mod_dir);
    fake_ui_setting("pin_name", "Luz");
    fake_ui_setting("mutes.1", "4242:Caio");
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    assert(build_page("camera-test", 1) >= 1);
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until && !has("In the game the camera runs"); plat_sleep_ms(2)) build_page("camera-test", 0);
    assert(has("text dim \"In the game the camera runs in a friend room. Test it from the start screen.\"\n") && !has("canvas"));
    plat_sleep_ms(600);
    assert(fc.start_calls == starts);

    // ---- Online > Voice in the game
    assert(build("online/voice", 1) >= 2);
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until && !has("list_item vp."); plat_sleep_ms(2)) build("online/voice", 0);
    wait_for("online/voice", "list_item mute.4242 \"Caio\"");   // the muted players are read on the worker too
    wait_for("online/voice", "list_item vp.4242 \"Caio\"");     // and the room's names follow them on a later pass
    char luz_line[160], bia_line[160];
    snprintf(luz_line, sizeof luz_line, "list_item vp.%llu \"Luz (you)\" \"\" icon=avatar\n", (unsigned long long)luz);
    snprintf(bia_line, sizeof bia_line, "list_item vp.%llu \"Player\" \"Talking\" icon=avatar [Mute]\n", (unsigned long long)bia);
    assert(has("section \"Voice\"\ncard voice.state \"In a friend room\" \"Voice is on: everyone in the room hears everyone.\" icon=mic ok\n"
               "list_begin voice.peers \"Nobody else is in the room yet.\"\n"));
    assert(has(luz_line) && has(bia_line));   // yourself has no action: you are not muted from here
    if (!has("list_item vp.4242 \"Caio\" \"Muted\" icon=avatar [Unmute]\nlist_end\n")) fprintf(stderr, "%s\n", g_text);
    assert(has("list_item vp.4242 \"Caio\" \"Muted\" icon=avatar [Unmute]\nlist_end\n"));
    assert(has("section \"Muted players\"\nlist_begin voice.muted \"Nobody is muted.\"\nlist_item mute.4242 \"Caio\" \"\" icon=avatar [Unmute]\nlist_end\n"));
    // mute the talker, unmute the muted one
    char id[64];
    snprintf(id, sizeof id, "vp.%llu", (unsigned long long)bia);
    fake_ui_press_action(id, 0);
    build("online/voice", 0);
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until && !voicedev_is_muted(bia); plat_sleep_ms(2)) {}
    assert(voicedev_is_muted(bia));
    fake_ui_press_action("vp.4242", 0);
    build("online/voice", 0);
    fv.peers[2].muted = 0;   // the library follows the settings within 2 s; its name went with the mute
    wait_for("online/voice", "list_item vp.4242 \"Player\" \"\" icon=avatar [Mute]");
    // the settings now hold the list the game reads: Bia (no name known to the page: the friends' list is not running)
    char key[40];
    snprintf(key, sizeof key, "%llu", (unsigned long long)bia);
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until && !fake_ui_setting_is("mutes.1", key); plat_sleep_ms(2)) {}
    assert(fake_ui_setting_is("mutes.1", key));
    // voice off in the settings: the room says so
    fake_ui_setting("voice", "0");
    page_voice_settings_read();
    for (uint64_t until = plat_ms() + 20000; plat_ms() < until && !has("for the camera only"); plat_sleep_ms(2)) build("online/voice", 0);
    assert(has("icon=mic warn\n"));
    // no friend room (a matchmade race): no voice here
    fv.room_id = 0;
    build("online/voice", 0);
    assert(has("card voice.state \"No voice here\" \"Voice and the camera exist only in a private friend room (Online, Friends). A matchmade race or battle has none.\" icon=mic normal\n"));
    assert(!has("list_item vp."));
    fv.room_known = 0;
    build("online/voice", 0);
    assert(has("card voice.state \"No voice here\""));
    assert(fake_ui_close() == 1);

    // ---- the loader: no library in the mod's folder
    voicedev_test_library(NULL);
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, mod_dir);
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    assert(build("options/voice", 1) >= 1);
    wait_for("options/voice", "text warn \"The voice library (mkwmp-voice) was not found next to the mod");
    assert(has("row_choice voice.in \"Microphone\" 0 [System default]\n") && !has("voice.test"));
    assert(build("online/voice", 1) == 3 && has("section \"Voice\"\n"));   // the start screen's entry is the pointer to the settings
    assert(fake_ui_close() == 1);

    // ---- the loader: the library that was built (the first ABI and the tests)
    if (argc > 3) {
        voicedev_test_library(NULL);   // forgets the folder without the library
        voicedev_set_dir(argv[3]);
        fake_ui_reset(MKW_UI_HOST_LAUNCHER, argv[3]);
        assert(mkwmp_ui_start(fake_ui_api(), "test"));
        assert(build("options/voice", 1) >= 1);
        for (uint64_t until = plat_ms() + 30000; plat_ms() < until; plat_sleep_ms(5)) {
            VoiceDevView v;
            voicedev_view(&v);
            if (v.lib == VOICEDEV_LIB_READY) {
                assert(v.test_api == 1);
                break;
            }
            assert(v.lib != VOICEDEV_LIB_MISSING);
        }
        VoiceDevView v;
        voicedev_view(&v);
        assert(v.lib == VOICEDEV_LIB_READY && v.test_api == 1);
        assert(voicedev_test_status() == 0 && voicedev_test_level() == 0);
        assert(fake_ui_close() == 1);
    }
    printf("test_voice_page: PASS\n");
    return 0;
}
