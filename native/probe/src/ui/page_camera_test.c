// The page "camera-test": see page_camera_test.h. A build copies the settings and the camera library's state and formats
// text; the picture is drawn by the canvas's callback, which takes the newest frame, updates the page's texture with it
// and draws two rectangles (a dark box, the picture fitted into it).
#include "page_camera_test.h"

#include "../camlib.h"
#include "../online/core.h"
#include "../online/voicedev.h"
#include "../plat.h"
#include "canvas.h"
#include "page_voice.h"
#include "ui.h"

#include <stdio.h>
#include <string.h>

enum { PICTURE_W = 320, PICTURE_H = 180, PICTURE_FPS = 15 };

static const struct {
    const char *title, *starting, *first_picture, *missing, *failed, *device, *first, *mirror, *mirror_desc, *private_text,
        *in_game, *in_game_idle;
} kTextEn = {
    .title = K("camera_test.title", "Camera test"),
    .starting = K("camera_test.starting", "Starting the camera..."),
    .first_picture = K("camera_test.first_picture", "Waiting for the first picture..."),
    .missing = K("camera_test.missing", "The camera library (mkwmp-camera) was not found next to the mod: this PC cannot capture."),
    .failed = K("camera_test.failed", "The camera could not be opened. Another program may be using it, or it was unplugged."),
    .device = K("camera_test.device", "Camera: %s"),
    .first = K("camera_test.first", "First camera"),
    .mirror = K("camera_test.mirror", "Mirror my picture"),
    .mirror_desc = K("camera_test.mirror_desc", "Shows the picture as in a mirror, here and to your friends."),
    .private_text = K("camera_test.private_text", "Only you see this picture. It is not sent anywhere."),
    .in_game = K("camera_test.in_game", "The game's camera is on: this is its picture."),
    .in_game_idle = K("camera_test.in_game_idle", "In the game the camera runs in a friend room. Test it from the start screen."),
};
MKWMP_STR_TABLE(kText, kTextEn)
#define kText (*kText_get_())

// ---- the picture (UI thread only)
static uint8_t g_pix[PICTURE_W * PICTURE_H * 4];
static uint32_t g_tex, g_serial;
static int g_have;                  // g_pix holds a picture of this visit
static int g_hooked;

static void release(void) {   // the core stops: the texture goes before the table does
    uint32_t tex = g_tex;
    g_tex = 0, g_have = 0, g_serial = 0;
    const MkwUiApi *ui = ui_api();
    if (tex && ui && ui->texture_destroy) ui->texture_destroy(ui->ctx, tex);
}

static void upload(const MkwUiApi *ui) {
    if (!g_tex) {
        g_tex = ui->texture_create(ui->ctx, PICTURE_W, PICTURE_H, g_pix, PICTURE_W * 4, 0);
        if (g_tex && !g_hooked) g_hooked = 1, online_core_on_stop(release);
    } else {
        ui->texture_update(ui->ctx, g_tex, g_pix, PICTURE_W * 4);
    }
}

static void draw_picture(const MkwUiCanvas *c, void *user) {
    (void)user;
    const MkwUiApi *ui = ui_api();
    if (ui && ui->texture_create && ui->texture_update && camlib_frame(g_pix, sizeof g_pix, &g_serial)) {
        upload(ui);
        g_have = g_tex != 0;
    }
    static MkwDrawVert vtx[2 * 4];
    static uint16_t idx[2 * 6];
    static MkwDrawCmd cmd[2];
    CanvasBatch b = {vtx, idx, cmd, 2, 0, 0};
    const float clip[4] = {0, 0, c->width, c->height};
    uint32_t white = canvas_white();
    canvas_quad(&b, white, 0, 0, c->width, c->height, 0, 0, 1, 1, CANVAS_RGBA(24, 24, 28, 255), clip);
    if (g_have && g_tex && c->width > 0 && c->height > 0) {
        // the picture as large as fits the box, centred
        float w = c->width, h = w * PICTURE_H / PICTURE_W;
        if (h > c->height) h = c->height, w = h * PICTURE_W / PICTURE_H;
        float x = (c->width - w) / 2, y = (c->height - h) / 2;
        canvas_quad(&b, g_tex, x, y, x + w, y + h, 0, 0, 1, 1, CANVAS_RGBA(255, 255, 255, 255), clip);
    }
    canvas_flush(c, &b);
}

// The name of the camera with this id in the library's list ("" when it is not listed).
static void device_name(const char *id, char *out, size_t cap) {
    out[0] = 0;
    if (!id[0]) { snprintf(out, cap, "%s", kText.first); return; }
    char json[8192];
    if (!camlib_devices_json(json, sizeof json)) return;
    VoiceDevice list[16];
    int n = voicedev_parse_list(json, "devices", list, 16);
    for (int i = 0; i < n; i++)
        if (!strcmp(list[i].id, id)) { snprintf(out, cap, "%s", list[i].name); return; }
}

static void build_camera_test(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    const int game = b->host == MKW_UI_HOST_GAME;
    if (b->opened) {
        g_have = 0;
        g_serial = 0;
        page_voice_settings_read();
    }
    VoiceUiSettings s;
    page_voice_settings(&s);
    b->section(b, kText.title);
    if (!s.loaded) {
        b->busy(b, "...");
        return;
    }
    int state;
    if (game) {
        state = camlib_state();   // the game's camera, when it runs: nothing is started here
    } else {
        camlib_preview(s.camera_device, s.mirror, PICTURE_W, PICTURE_H, PICTURE_FPS);
        state = camlib_state();
    }
    if (state == CAMLIB_MISSING) b->text(b, MKW_UI_TONE_WARN, kText.missing);
    else if (state == CAMLIB_FAILED) b->text(b, MKW_UI_TONE_ERROR, kText.failed);
    else if (game && state != CAMLIB_RUNNING) b->text(b, MKW_UI_TONE_DIM, kText.in_game_idle);
    else if (state != CAMLIB_RUNNING) b->busy(b, kText.starting);
    else if (!g_have) b->busy(b, kText.first_picture);
    else if (game) b->text(b, MKW_UI_TONE_DIM, kText.in_game);
    if (!game || state == CAMLIB_RUNNING) b->canvas(b, "cam.preview", 640, 360, draw_picture, NULL);

    char name[160], line[260];
    device_name(s.camera_device, name, sizeof name);
    if (name[0]) {
        snprintf(line, sizeof line, kText.device, name);
        b->text(b, MKW_UI_TONE_DIM, line);
    }
    int mirror = s.mirror;
    if (b->row_toggle(b, "cam.mirror", kText.mirror, kText.mirror_desc, &mirror)) page_voice_set_mirror(mirror);
    b->text(b, MKW_UI_TONE_DIM, kText.private_text);
}

int mkwmp_page_camera_test_register(void) {
    return ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "camera-test", UI_TITLE(kTextEn.title),
                               .build = build_camera_test});
}
