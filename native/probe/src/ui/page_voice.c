// Options > Voice & Camera and the Online tab's "Voice": see page_voice.h. A build copies the settings the worker read,
// the voice library's view and the camera library's list, and formats text. What the player does is a call that queues
// work on the core's worker (a settings write, a device test). The meter is a canvas: its draw reads the library's
// level, which returns at once.
#include "page_voice.h"

#include "../camlib.h"
#include "../online/core.h"
#include "../online/friendsvc.h"
#include "../online/nextendo_auth.h"
#include "../online/voicedev.h"
#include "../plat.h"
#include "canvas.h"
#include "page_camera_test.h"
#include "page_lobby.h"
#include "ui.h"

#include "../../../voice/src/mkwmp_voice.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// English, one table for the page (the menu language comes from strings.h).
static const struct {
    const char *level, *title, *reading, *voice_title, *voice_on, *voice_on_desc, *no_lib, *old_lib, *microphone, *microphone_desc,
        *output, *output_desc, *default_device, *saved_device, *not_connected, *in_gain, *in_gain_desc, *out_gain, *out_gain_desc,
        *test_mic, *test_mic_desc, *hear, *hear_desc, *test_out, *test_out_value, *test_out_desc, *busy, *failed, *no_mic,
        *camera_title, *camera_on, *camera_on_desc, *camera_mine, *camera_mine_desc, *camera_consent, *camera_no_lib, *camera,
        *camera_desc, *first_camera, *camera_test, *camera_test_value, *camera_test_desc, *muted_title, *muted_none, *unmute,
        *mute, *unknown_player, *rolled;
    // the Online tab's entry
    const char *room_title, *room_start, *room_start_text, *no_room, *no_room_text, *in_room, *in_room_on, *in_room_start,
        *in_room_off, *nobody, *you, *talking, *muted, *no_mic_peer, *player, *loading, *library_missing, *muted_entry;
} kTextEn = {
    .level = K("voice.level", "Microphone level"),
    .title = K("voice.title", "Voice & Camera"),
    .reading = K("voice.reading", "Reading..."),
    .voice_title = K("voice.voice_title", "Voice"),
    .voice_on = K("voice.voice_on", "Use voice in private rooms"),
    .voice_on_desc = K("voice.voice_on_desc", "Talk to the friends in a private room. Voice exists only there: a matchmade race has none."),
    .no_lib = K("voice.no_lib", "The voice library (mkwmp-voice) was not found next to the mod: no device lists and no tests. What you change here is still saved."),
    .old_lib = K("voice.old_lib", "This voice library has no tests: update the mod."),
    .microphone = K("voice.microphone", "Microphone"),
    .microphone_desc = K("voice.microphone_desc", "Which microphone is used in a room."),
    .output = K("voice.output", "Output"),
    .output_desc = K("voice.output_desc", "Where voices are played."),
    .default_device = K("voice.default_device", "System default"),
    .saved_device = K("voice.saved_device", "The saved device"),
    .not_connected = K("voice.not_connected", "%s (not connected)"),
    .in_gain = K("voice.in_gain", "Microphone volume"),
    .in_gain_desc = K("voice.in_gain_desc", "How loud your voice leaves your PC."),
    .out_gain = K("voice.out_gain", "Voice volume"),
    .out_gain_desc = K("voice.out_gain_desc", "How loud your friends are."),
    .test_mic = K("voice.test_mic", "Test microphone"),
    .test_mic_desc = K("voice.test_mic_desc", "Shows how loud your microphone is. Nothing is sent anywhere."),
    .hear = K("voice.hear", "Hear myself"),
    .hear_desc = K("voice.hear_desc", "Plays your voice back through the output, as your friends would hear it. Use headphones."),
    .test_out = K("voice.test_out", "Test output"),
    .test_out_value = K("voice.test_out_value", "Play"),
    .test_out_desc = K("voice.test_out_desc", "Plays a short sound on the chosen output."),
    .busy = K("voice.busy", "Voice chat has the devices open now. Leave the room to test them."),
    .failed = K("voice.failed", "The audio system did not start: no microphone and no output could be opened."),
    .no_mic = K("voice.no_mic", "No microphone was found. Plug one in or choose another."),
    .camera_title = K("voice.camera_title", "Camera"),
    .camera_on = K("voice.camera_on", "Use camera in private rooms"),
    .camera_on_desc = K("voice.camera_on_desc", "Cameras exist only in a private room with friends: you see theirs, and they see yours when it is shown."),
    .camera_mine = K("voice.camera_mine", "Show my camera"),
    .camera_mine_desc = K("voice.camera_mine_desc", "Off: you see your friends' cameras, but they do not see yours."),
    .camera_consent = K("voice.camera_consent", "The camera stays off until you accept the privacy policy (Mods > MKWRecompMP > Options > Privacy)."),
    .camera_no_lib = K("voice.camera_no_lib", "The camera library (mkwmp-camera) was not found next to the mod: this PC cannot capture. You still see friends' cameras."),
    .camera = K("voice.camera", "Camera"),
    .camera_desc = K("voice.camera_desc", "Which camera is shown."),
    .first_camera = K("voice.first_camera", "First camera"),
    .camera_test = K("voice.camera_test", "Test camera"),
    .camera_test_value = K("voice.camera_test_value", "Open"),
    .camera_test_desc = K("voice.camera_test_desc", "Shows the picture of the chosen camera. Only you see it."),
    .muted_title = K("voice.muted_title", "Muted players"),
    .muted_none = K("voice.muted_none", "Nobody is muted."),
    .unmute = K("voice.unmute", "Unmute"),
    .mute = K("voice.mute", "Mute"),
    .unknown_player = K("voice.unknown_player", "Unknown player"),
    .rolled = "...",
    .room_title = K("voice.room_title", "Voice"),
    .room_start = K("voice.room_start", "Voice chat runs in a private friend room while you play. Choose the devices and the volumes in Mods > MKWRecompMP > Options > Voice & Camera."),
    .room_start_text = K("voice.room_start_text", "Who is talking, and the players you muted, show here during a game."),
    .no_room = K("voice.no_room", "No voice here"),
    .no_room_text = K("voice.no_room_text", "Voice and the camera exist only in a private friend room (Online, Friends). A matchmade race or battle has none."),
    .in_room = K("voice.in_room", "In a friend room"),
    .in_room_on = K("voice.in_room_on", "Voice is on: everyone in the room hears everyone."),
    .in_room_start = K("voice.in_room_start", "Voice is starting..."),
    .in_room_off = K("voice.in_room_off", "Voice chat is off in your settings (Mods > MKWRecompMP > Options > Voice & Camera): you are in the room for the camera only."),
    .nobody = K("voice.nobody", "Nobody else is in the room yet."),
    .you = K("voice.you", "%s (you)"),
    .talking = K("voice.talking", "Talking"),
    .muted = K("voice.muted", "Muted"),
    .no_mic_peer = K("voice.no_mic_peer", "No microphone"),
    .player = K("voice.player", "Player"),
    .loading = K("voice.loading", "Looking for the voice library..."),
    .library_missing = K("voice.library_missing", "The voice library (mkwmp-voice) was not found next to the mod."),
    .muted_entry = K("voice.muted_entry", "Muted players"),
};
MKWMP_STR_TABLE(kText, kTextEn)
#define kText (*kText_get_())

// ---- the settings (a worker job reads and writes; a build copies)
enum { W_VOICE = 1, W_INPUT = 2, W_OUTPUT = 4, W_IN_GAIN = 8, W_OUT_GAIN = 16, W_CAMERA = 32, W_MIRROR = 64, W_CAM_DEVICE = 128,
       W_AUDIO = W_INPUT | W_OUTPUT | W_IN_GAIN | W_OUT_GAIN };

static PlatLock g_lock = PLAT_LOCK_INIT;
static VoiceUiSettings V;
static unsigned g_dirty;      // what the player changed and the worker has not written yet
static int g_write_job;

static int flag(const char *key, int def) {
    char v[16] = "";
    if (!online_core_setting_get(key, v, sizeof v) || !v[0]) return def;
    return strcmp(v, "0") != 0;
}
static int gain_of(const char *key) {
    char v[16] = "";
    if (!online_core_setting_get(key, v, sizeof v) || !v[0]) return 100;
    int g = atoi(v);
    return g < 1 ? 1 : g > 100 ? 100 : g;
}

static void job_read(void *arg) {
    (void)arg;
    VoiceUiSettings s = {.loaded = 1};
    s.voice = flag("voice", 1);
    s.camera = flag("camera", 0), s.view = flag("camera_view", 0), s.mirror = flag("camera_mirror", 0);
    s.consent = flag("consent18", 0);
    s.in_gain = gain_of("voice_in_gain"), s.out_gain = gain_of("voice_out_gain");
    if (!online_core_setting_get("voice_input", s.input, sizeof s.input)) s.input[0] = 0;
    if (!online_core_setting_get("voice_output", s.output, sizeof s.output)) s.output[0] = 0;
    if (!online_core_setting_get("camera_device", s.camera_device, sizeof s.camera_device)) s.camera_device[0] = 0;
    plat_lock(&g_lock);
    if (g_dirty) V.loaded = 1;   // what the player changed is newer than the file
    else V = s;
    plat_unlock(&g_lock);
    ui_invalidate();
}

static void job_write(void *arg) {
    (void)arg;
    for (;;) {
        VoiceUiSettings s;
        plat_lock(&g_lock);
        unsigned mask = g_dirty;
        if (!mask) { g_write_job = 0; plat_unlock(&g_lock); return; }
        g_dirty = 0;
        s = V;
        plat_unlock(&g_lock);
        char num[16];
        if (mask & W_VOICE) online_core_setting_set("voice", s.voice ? "1" : "0");
        if (mask & W_INPUT) online_core_setting_set("voice_input", s.input[0] ? s.input : NULL);
        if (mask & W_OUTPUT) online_core_setting_set("voice_output", s.output[0] ? s.output : NULL);
        if (mask & W_IN_GAIN) snprintf(num, sizeof num, "%d", s.in_gain), online_core_setting_set("voice_in_gain", num);
        if (mask & W_OUT_GAIN) snprintf(num, sizeof num, "%d", s.out_gain), online_core_setting_set("voice_out_gain", num);
        if (mask & W_CAMERA) {
            online_core_setting_set("camera", s.camera ? "1" : "0");
            online_core_setting_set("camera_view", s.view ? "1" : "0");
        }
        if (mask & W_MIRROR) online_core_setting_set("camera_mirror", s.mirror ? "1" : "0");
        if (mask & W_CAM_DEVICE) online_core_setting_set("camera_device", s.camera_device[0] ? s.camera_device : NULL);
        if (mask & W_AUDIO) voicedev_test_apply();   // a test that runs takes the new device or level
    }
}

// Under no lock: the player changed these; the worker writes them (one job at a time, however many changes come).
static void changed(unsigned mask) {
    plat_lock(&g_lock);
    g_dirty |= mask;
    int post = !g_write_job;
    g_write_job = 1;
    plat_unlock(&g_lock);
    if (post && !online_core_post(job_write, NULL)) {
        plat_lock(&g_lock);
        g_write_job = 0;
        g_dirty = 0;
        plat_unlock(&g_lock);
    }
}

void page_voice_settings(VoiceUiSettings *out) {
    plat_lock_shared(&g_lock);
    *out = V;
    plat_unlock_shared(&g_lock);
}

void page_voice_settings_read(void) { online_core_post(job_read, NULL); }

void page_voice_set_mirror(int on) {
    plat_lock(&g_lock);
    V.mirror = on != 0;
    plat_unlock(&g_lock);
    changed(W_MIRROR);
}

// ---- the level bar (a canvas)
static void draw_meter(const MkwUiCanvas *c, void *user) {
    (void)user;
    static float shown;   // 0..1, falls by itself: the library's level is the loudest part since the last call
    float level = (float)voicedev_test_level() / 100.0f;
    if (level >= shown) shown = level;
    else shown = shown - c->dt * 1.5f > level ? shown - c->dt * 1.5f : level;
    static MkwDrawVert vtx[3 * 4];
    static uint16_t idx[3 * 6];
    static MkwDrawCmd cmd[3];
    CanvasBatch b = {vtx, idx, cmd, 3, 0, 0};
    const float clip[4] = {0, 0, c->width, c->height};
    uint32_t white = canvas_white();
    canvas_quad(&b, white, 0, 0, c->width, c->height, 0, 0, 1, 1, CANVAS_RGBA(40, 40, 46, 255), clip);
    if (shown > 0.005f) {
        float w = c->width * (shown > 1 ? 1 : shown);
        uint32_t col = shown > 0.9f ? CANVAS_RGBA(230, 70, 60, 255) : shown > 0.7f ? CANVAS_RGBA(235, 190, 60, 255)
                                                                                   : CANVAS_RGBA(76, 175, 80, 255);
        canvas_quad(&b, white, 0, 0, w, c->height, 0, 0, 1, 1, col, clip);
    }
    canvas_flush(c, &b);
}

// The same bar through the runtime's own progress descriptor (a runtime that has it): a shown page is built every frame,
// so the level is read here. Falls by itself like the canvas's.
static void meter_progress(const MkwUiBuilder *b) {
    static float shown;
    static uint64_t last;
    uint64_t now = plat_ms();
    float dt = last && now > last ? (float)(now - last) / 1000.0f : 0.016f;
    last = now;
    float level = (float)voicedev_test_level() / 100.0f;
    if (level >= shown) shown = level;
    else shown = shown - dt * 1.5f > level ? shown - dt * 1.5f : level;
    char text[16];
    snprintf(text, sizeof text, "%d %%", (int)(shown * 100.0f + 0.5f));
    b->progress(b, kText.level, shown > 1 ? 1 : shown, text,
                shown > 0.9f ? MKW_UI_TONE_ERROR : shown > 0.7f ? MKW_UI_TONE_WARN : MKW_UI_TONE_NORMAL);
}

// ---- a choice of devices
// One row: "System default", the devices of list, and the saved one when it is not in the list. 1 when the player chose
// another: picked has its id ("" for the default).
static int choice_row(const MkwUiBuilder *b, const char *id, const char *label, const char *desc, const char *default_name,
                      const VoiceDevice *list, int n, int listed, const char *saved, char *picked, size_t cap) {
    const char *names[VOICEDEV_MAX + 2];
    char missing[VOICEDEV_NAME + 40];
    int count = 0, cur = 0, extra = -1;
    names[count++] = default_name;
    for (int i = 0; i < n && count < VOICEDEV_MAX; i++) {
        names[count++] = list[i].name;
        if (saved[0] && !strcmp(list[i].id, saved)) cur = count - 1;
    }
    if (saved[0] && cur == 0) {   // chosen once and gone (or not listed yet)
        if (listed) snprintf(missing, sizeof missing, kText.not_connected, kText.saved_device);
        else snprintf(missing, sizeof missing, "%s", kText.saved_device);
        extra = count;
        names[count++] = missing;
        cur = extra;
    }
    int before = cur;
    if (!b->row_choice(b, id, label, desc, names, count, &cur) || cur == before || cur < 0 || cur >= count) return 0;
    snprintf(picked, cap, "%s", cur == 0 ? "" : cur == extra ? saved : list[cur - 1].id);
    return 1;
}

static void voice_rows(const MkwUiBuilder *b, const VoiceUiSettings *s, const VoiceDevView *v) {
    static VoiceDevice in[VOICEDEV_MAX], out[VOICEDEV_MAX];
    int n_in = 0, n_out = 0;
    for (int i = 0; i < v->n_in && n_in < VOICEDEV_MAX; i++)
        if (voicedev_device(1, i, &in[n_in])) n_in++;
    for (int i = 0; i < v->n_out && n_out < VOICEDEV_MAX; i++)
        if (voicedev_device(0, i, &out[n_out])) n_out++;
    if (v->lib == VOICEDEV_LIB_MISSING) b->text(b, MKW_UI_TONE_WARN, kText.no_lib);
    char picked[VOICEDEV_ID];
    if (choice_row(b, "voice.in", kText.microphone, kText.microphone_desc, kText.default_device, in, n_in, v->listed, s->input,
                   picked, sizeof picked)) {
        plat_lock(&g_lock);
        snprintf(V.input, sizeof V.input, "%s", picked);
        plat_unlock(&g_lock);
        changed(W_INPUT);
    }
    double gain = s->in_gain;
    if (b->row_range(b, "voice.in_gain", kText.in_gain, kText.in_gain_desc, 1, 100, 1, "%.0f %%", &gain)) {
        plat_lock(&g_lock);
        V.in_gain = gain < 1 ? 1 : gain > 100 ? 100 : (int)(gain + 0.5);
        plat_unlock(&g_lock);
        changed(W_IN_GAIN);
    }
    if (choice_row(b, "voice.out", kText.output, kText.output_desc, kText.default_device, out, n_out, v->listed, s->output,
                   picked, sizeof picked)) {
        plat_lock(&g_lock);
        snprintf(V.output, sizeof V.output, "%s", picked);
        plat_unlock(&g_lock);
        changed(W_OUTPUT);
    }
    gain = s->out_gain;
    if (b->row_range(b, "voice.out_gain", kText.out_gain, kText.out_gain_desc, 1, 100, 1, "%.0f %%", &gain)) {
        plat_lock(&g_lock);
        V.out_gain = gain < 1 ? 1 : gain > 100 ? 100 : (int)(gain + 0.5);
        plat_unlock(&g_lock);
        changed(W_OUT_GAIN);
    }
    if (v->lib != VOICEDEV_LIB_READY) return;
    if (!v->test_api) {
        b->text(b, MKW_UI_TONE_DIM, kText.old_lib);
        return;
    }
    int status = voicedev_test_status();
    int testing = v->mic_wanted;
    if (b->row_toggle(b, "voice.test", kText.test_mic, kText.test_mic_desc, &testing)) voicedev_mic_test(testing, 0);
    if (v->mic_wanted) {
        int hear = v->hear_wanted;
        if (b->row_toggle(b, "voice.hear", kText.hear, kText.hear_desc, &hear)) voicedev_mic_test(1, hear);
        if (MKW_UI_HAS(b, MkwUiBuilder, progress) && b->progress) meter_progress(b);
        else b->canvas(b, "voice.meter", 600, 26, draw_meter, NULL);   // a runtime without progress: a bar of our own
        if (status & MKWMP_VOICE_TEST_NO_MIC) b->text(b, MKW_UI_TONE_WARN, kText.no_mic);
    }
    if (status & MKWMP_VOICE_TEST_BUSY) b->text(b, MKW_UI_TONE_WARN, kText.busy);
    else if ((status & MKWMP_VOICE_TEST_FAILED) && !v->mic_wanted) b->text(b, MKW_UI_TONE_ERROR, kText.failed);
    if (b->row_action(b, "voice.chime", kText.test_out, kText.test_out_value, kText.test_out_desc)) voicedev_chime();
}

// ---- the camera's devices (camlib.c lists them while camlib_show_devices is called)
static void camera_rows(const MkwUiBuilder *b, const VoiceUiSettings *s) {
    static char last[8192];
    static VoiceDevice cams[32];
    static int n_cams;
    camlib_show_devices();
    char json[sizeof last] = "";
    int listed = camlib_devices_json(json, sizeof json);
    if (strcmp(json, last)) {
        snprintf(last, sizeof last, "%s", json);
        n_cams = voicedev_parse_list(json, "devices", cams, 32);
    }
    int on = s->camera || s->view;
    if (b->row_toggle(b, "camera.on", kText.camera_on, kText.camera_on_desc, &on)) {
        plat_lock(&g_lock);
        V.camera = on, V.view = on;
        plat_unlock(&g_lock);
        changed(W_CAMERA);
    }
    if (!on) return;
    int mine = s->camera;
    if (b->row_toggle(b, "camera.mine", kText.camera_mine, kText.camera_mine_desc, &mine)) {
        plat_lock(&g_lock);
        V.camera = mine, V.view = 1;
        plat_unlock(&g_lock);
        changed(W_CAMERA);
    }
    if (!s->consent) b->text(b, MKW_UI_TONE_WARN, kText.camera_consent);
    if (camlib_state() == CAMLIB_MISSING) {
        b->text(b, MKW_UI_TONE_WARN, kText.camera_no_lib);
        return;
    }
    char picked[VOICEDEV_ID];
    if (choice_row(b, "camera.device", kText.camera, kText.camera_desc, kText.first_camera, cams, n_cams, listed, s->camera_device,
                   picked, sizeof picked)) {
        plat_lock(&g_lock);
        snprintf(V.camera_device, sizeof V.camera_device, "%s", picked);
        plat_unlock(&g_lock);
        changed(W_CAM_DEVICE);
    }
    if (b->row_action(b, "camera.test", kText.camera_test, kText.camera_test_value, kText.camera_test_desc)) ui_open("camera-test");
}

static void mutes_list(const MkwUiBuilder *b, const char *list_id, const char *empty) {
    VoiceMute mutes[VOICEDEV_MUTES_MAX];
    const char *actions[1] = {kText.unmute};
    int n = voicedev_mutes(mutes, VOICEDEV_MUTES_MAX);
    b->list_begin(b, list_id, empty);
    for (int i = 0; i < n; i++) {
        char id[64];
        snprintf(id, sizeof id, "mute.%llu", (unsigned long long)mutes[i].account);
        if (ui_person_item(b, id, mutes[i].name, mutes[i].name[0] ? mutes[i].name : kText.unknown_player, "", 0, MKW_UI_TONE_NORMAL, actions, 1) == 2)
            voicedev_mute(mutes[i].account, mutes[i].name, 0);
    }
    b->list_end(b);
}

static void build_options(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    if (b->opened) {
        voicedev_test_end();   // a test of an earlier visit ended with it: the switch starts off
        page_voice_settings_read();
        voicedev_refresh();
        voicedev_mutes_reload();
    }
    VoiceUiSettings s;
    VoiceDevView v;
    page_voice_settings(&s);
    voicedev_view(&v);
    b->section(b, kText.voice_title);
    if (!s.loaded) {
        b->busy(b, kText.reading);
        return;
    }
    int on = s.voice;
    if (b->row_toggle(b, "voice.on", kText.voice_on, kText.voice_on_desc, &on)) {
        plat_lock(&g_lock);
        V.voice = on;
        plat_unlock(&g_lock);
        changed(W_VOICE);
        if (!on) voicedev_test_end();
    }
    if (s.voice) voice_rows(b, &s, &v);
    b->section(b, kText.camera_title);
    camera_rows(b, &s);
    b->section(b, kText.muted_title);
    mutes_list(b, "voice.mutes", kText.muted_none);
}

// ---- the Online tab's entry
// The names of the friends the account has, by the account id the voice room says (friendsvc's list; hashed once per list).
static struct { uint32_t rev; int valid, n; uint64_t account[SEATAPI_FRIENDS_MAX]; char name[SEATAPI_FRIENDS_MAX][SEATAPI_NAME_MAX + 1]; } g_names;

static void refresh_names(void) {
    uint32_t rev = friendsvc_rev();
    if (g_names.valid && g_names.rev == rev) return;
    static FriendsvcView view;
    friendsvc_view(&view);
    g_names.n = 0;
    for (int i = 0; i < view.list.nfriends && g_names.n < SEATAPI_FRIENDS_MAX; i++) {
        g_names.account[g_names.n] = voicedev_account_of(view.list.friends[i].name);
        snprintf(g_names.name[g_names.n++], sizeof g_names.name[0], "%s", view.list.friends[i].name);
    }
    g_names.rev = view.rev, g_names.valid = 1;
}

static const char *name_of(uint64_t account, const VoiceMute *mutes, int n_mutes, char *out, size_t cap) {
    for (int i = 0; i < g_names.n; i++)
        if (g_names.account[i] == account) { snprintf(out, cap, "%s", g_names.name[i]); return out; }
    for (int i = 0; i < n_mutes; i++)
        if (mutes[i].account == account && mutes[i].name[0]) { snprintf(out, cap, "%s", mutes[i].name); return out; }
    snprintf(out, cap, "%s", kText.player);
    return out;
}

static void build_room(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    b->section(b, kText.room_title);
    if (b->host != MKW_UI_HOST_GAME) {   // the start screen has no room: the way to the settings
        b->text(b, MKW_UI_TONE_NORMAL, kText.room_start);
        b->text(b, MKW_UI_TONE_DIM, kText.room_start_text);
        return;
    }
    if (b->opened) {
        page_voice_settings_read();
        voicedev_refresh();
        voicedev_mutes_reload();
    }
    VoiceDevView v;
    VoiceRoom room;
    VoiceUiSettings s;
    voicedev_view(&v);
    voicedev_room(&room);
    page_voice_settings(&s);
    MkwUiIcon mic = ui_icon("mic");
    if (v.lib == VOICEDEV_LIB_UNKNOWN || v.lib == VOICEDEV_LIB_LOADING) {
        b->busy(b, kText.loading);
        return;
    }
    if (v.lib == VOICEDEV_LIB_MISSING) {
        b->text(b, MKW_UI_TONE_WARN, kText.library_missing);
    } else if (!room.known || room.relay != 2 || !room.room_id) {
        b->card(b, "voice.state", kText.no_room, kText.no_room_text, &mic, MKW_UI_TONE_NORMAL);
    } else {
        const char *text = !s.voice ? kText.in_room_off : room.running ? kText.in_room_on : kText.in_room_start;
        b->card(b, "voice.state", kText.in_room, text, &mic, !s.voice ? MKW_UI_TONE_WARN : MKW_UI_TONE_OK);
        VoiceMute mutes[VOICEDEV_MUTES_MAX];
        int n_mutes = voicedev_mutes(mutes, VOICEDEV_MUTES_MAX);
        refresh_names();
        OnlineSnapshot snap;
        online_core_snapshot(&snap);
        NxView nx;
        nextendo_view(&nx);
        const int nextendo = nx.loaded && nx.play_on == NX_PLAY_NEXTENDO;
        b->list_begin(b, "voice.peers", kText.nobody);
        for (int i = 0; i < room.n; i++) {
            const VoicePeer *p = &room.peer[i];
            char name[64], title[96], id[64];
            const char *actions[1];
            int n_actions = 0;
            name_of(p->account, mutes, n_mutes, name, sizeof name);
            if (p->self) snprintf(title, sizeof title, kText.you, snap.name[0] ? snap.name : kText.player);
            else snprintf(title, sizeof title, "%s", name);
            const int muted = p->muted || voicedev_is_muted(p->account);
            const char *detail = p->self ? (room.listen_only ? kText.no_mic_peer : p->talking ? kText.talking : "")
                                 : muted ? kText.muted : p->talking ? kText.talking : "";
            if (!p->self) actions[n_actions++] = muted ? kText.unmute : kText.mute;
            snprintf(id, sizeof id, "vp.%llu", (unsigned long long)p->account);
            if (ui_person_item(b, id, p->self ? snap.name : name, title, detail, p->self ? mkwmp_player_picture(nextendo, "", 1) : 0,
                               p->talking ? MKW_UI_TONE_OK : MKW_UI_TONE_NORMAL, actions, n_actions) == 2 && !p->self)
                voicedev_mute(p->account, strcmp(name, kText.player) ? name : "", !muted);   // a name the list does not know is not kept
        }
        b->list_end(b);
    }
    b->section(b, kText.muted_entry);
    mutes_list(b, "voice.muted", kText.muted_none);
}

int mkwmp_page_voice_register(int order, int online_order) {
    voicedev_set_dir(mkwmp_ui_mod_dir());
    int ok = ui_nav((MkwUiNavItem){.page = "options", .id = "voice", UI_LABEL(kTextEn.title), .icon = ui_icon("mic"), .order = order,
                                   .build = build_options});
    ok &= ui_nav((MkwUiNavItem){.page = "online", .id = "voice", UI_LABEL(kTextEn.room_title), .icon = ui_icon("mic"),
                                .order = online_order, .build = build_room});
    ok &= mkwmp_page_camera_test_register();
    return ok;
}
