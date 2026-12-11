// The page "community": see page_community.h. The setting and the pictures are read on the core's worker (a file and
// a decode are no work for the UI thread); the build and the canvas only use what that left.
#include "page_community.h"

#include "canvas.h"
#include "stb_image.h"

#include "../online/core.h"
#include "../plat.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct {
    const char *title, *heading, *text, *join, *later, *invited;
} kCommunityEn = {
    .title = K("community.title", "MKWRecompMP on Discord"),
    .heading = K("community.heading", "Join the official server"),
    .text = K("community.text", "MKWRecompMP has a new home, and so do the features coming next. Don't miss a single update: join "
                                "the official server and follow MKWRecompMP and other multiplayer mods."),
    .join = K("community.join", "Join the Discord server"),
    .later = K("community.later", "Not now"),
    .invited = K("community.invited", "You've been invited to join"),   // the line above "Infinity" on the card
};
MKWMP_STR_TABLE(kCommunity, kCommunityEn)
#define kCommunity (*kCommunity_get_())

enum { FILE_MAX = 2 << 20, SIDE_MAX = 2048, BANNER_H = 230, BANNER_POPUP_H = 150 };
enum { DUE_UNKNOWN, DUE_YES, DUE_NO };

static int32_t g_due;          // DUE_*: the setting as the worker read it
static int32_t g_loading;      // the pictures' job was posted (again after a stop)
static uint32_t g_bg, g_logo;  // their textures, 0 while there are none
static int32_t g_bg_w = 1280, g_bg_h = 720;
static int g_hooked;
static float g_time;           // the canvas's clock, for the logo's slow pulse (UI thread)

static void release(void) {   // the core stops: the textures go before the table does
    const MkwUiApi *ui = ui_api();
    uint32_t bg = plat_load(&g_bg), logo = plat_load(&g_logo);
    plat_store(&g_bg, 0);
    plat_store(&g_logo, 0);
    plat_store(&g_loading, 0);
    plat_store(&g_due, DUE_UNKNOWN);
    if (ui && ui->texture_destroy) {
        if (bg) ui->texture_destroy(ui->ctx, bg);
        if (logo) ui->texture_destroy(ui->ctx, logo);
    }
}

static void register_entries(uint32_t logo);

static uint32_t load_texture(const char *name, int32_t *w_out, int32_t *h_out) {
    const MkwUiApi *ui = ui_api();
    const char *mod = mkwmp_ui_mod_dir();
    if (!ui || !ui->texture_create || !mod[0]) return 0;
    char path[1100];
    if (snprintf(path, sizeof path, "%s/assets/%s", mod, name) >= (int)sizeof path) return 0;
    uint8_t *bytes = malloc(FILE_MAX);
    if (!bytes) return 0;
    long n = plat_read_file(path, bytes, FILE_MAX);
    int w = 0, h = 0, comp = 0;
    uint8_t *rgba = NULL;
    if (n > 0 && n < FILE_MAX && stbi_info_from_memory(bytes, (int)n, &w, &h, &comp) && w > 0 && h > 0 && w <= SIDE_MAX &&
        h <= SIDE_MAX)
        rgba = stbi_load_from_memory(bytes, (int)n, &w, &h, &comp, 4);
    free(bytes);
    if (!rgba) {
        online_core_log("community: %s not shown (missing or not a picture)", path);
        return 0;
    }
    uint32_t tex = ui->texture_create(ui->ctx, w, h, rgba, w * 4, 0);
    stbi_image_free(rgba);
    if (tex && w_out) *w_out = w, *h_out = h;
    return tex;
}

static void job_pictures(void *arg) {
    (void)arg;
    if (!plat_load(&g_bg)) {
        int32_t w = 0, h = 0;
        uint32_t t = load_texture("community-bg.jpg", &w, &h);
        if (t) plat_store(&g_bg_w, w), plat_store(&g_bg_h, h), plat_store(&g_bg, t);
    }
    if (!plat_load(&g_logo)) {
        uint32_t logo = load_texture("community-logo.png", NULL, NULL);
        plat_store(&g_logo, logo);
        if (logo) register_entries(logo);   // the logo becomes the sidebar entry's and the drawer's icon
    }
    ui_invalidate();
}

static void load_pictures(void) {
    if (plat_load(&g_loading)) return;
    plat_store(&g_loading, 1);
    if (!g_hooked) g_hooked = online_core_on_stop(release);
    if (!online_core_post(job_pictures, NULL)) plat_store(&g_loading, 0);
}

static void job_read(void *arg) {
    (void)arg;
    char v[8] = "";
    online_core_setting_get(MKWMP_COMMUNITY_SETTING, v, sizeof v);
    plat_store(&g_due, strcmp(v, "1") ? DUE_YES : DUE_NO);
}

static void job_seen(void *arg) {
    (void)arg;
    online_core_setting_set(MKWMP_COMMUNITY_SETTING, "1");
}

// ---- the banner: the background over the whole box (cut to its shape), the logo in the middle
static void draw_banner(const MkwUiCanvas *c, void *user) {
    (void)user;
    MkwDrawVert vtx[3 * 4];
    uint16_t idx[3 * 6];
    MkwDrawCmd cmd[3];
    CanvasBatch b = {vtx, idx, cmd, 3, 0, 0};
    const float W = c->width, H = c->height, clip[4] = {0, 0, W, H};
    const uint32_t white = canvas_white(), bg = plat_load(&g_bg), logo = plat_load(&g_logo);
    const uint32_t full = CANVAS_RGBA(255, 255, 255, 255);
    g_time += c->dt;
    if (bg && W > 0 && H > 0) {
        float box = W / H, pic = (float)plat_load(&g_bg_w) / (float)plat_load(&g_bg_h);
        float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
        if (box > pic) v0 = (1 - pic / box) / 2, v1 = 1 - v0;   // wider than the picture: its middle band
        else u0 = (1 - box / pic) / 2, u1 = 1 - u0;
        canvas_quad(&b, bg, 0, 0, W, H, u0, v0, u1, v1, full, clip);
    } else {
        canvas_quad(&b, white, 0, 0, W, H, 0, 0, 1, 1, CANVAS_RGBA(6, 4, 24, 255), clip);
    }
    if (logo) {
        float side = H * 0.74f * (1.0f + 0.025f * sinf(g_time * 1.8f));
        float x = (W - side) / 2, y = (H - side) / 2;
        canvas_quad(&b, logo, x, y, x + side, y + side, 0, 0, 1, 1, full, clip);
    }
    canvas_flush(c, &b);
}

// ---- the invitation's card (a runtime with columns): the art over the left column's whole box, and a dark card over
// it inside its inset, where the column's descriptors (dark palette: MKW_UI_COLUMN_DARK) sit
enum { CARD_INSET = 40, CARD_MARGIN = 22 };   // units: the column's inset; the card's edge, that far inside the box
static void draw_card(const MkwUiCanvas *c, void *user) {
    (void)user;
    MkwDrawVert vtx[2 * 4];
    uint16_t idx[2 * 6];
    MkwDrawCmd cmd[2];
    CanvasBatch b = {vtx, idx, cmd, 2, 0, 0};
    const float W = c->width, H = c->height, clip[4] = {0, 0, W, H}, m = CARD_MARGIN * (c->scale > 0 ? c->scale : 1);
    const uint32_t white = canvas_white(), bg = plat_load(&g_bg);
    if (bg && W > 0 && H > 0) {
        float box = W / H, pic = (float)plat_load(&g_bg_w) / (float)plat_load(&g_bg_h);
        float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
        if (box > pic) v0 = (1 - pic / box) / 2, v1 = 1 - v0;
        else u0 = (1 - box / pic) / 2, u1 = 1 - u0;
        canvas_quad(&b, bg, 0, 0, W, H, u0, v0, u1, v1, CANVAS_RGBA(255, 255, 255, 255), clip);
    } else {
        canvas_quad(&b, white, 0, 0, W, H, 0, 0, 1, 1, CANVAS_RGBA(6, 4, 24, 255), clip);
    }
    if (W > 2 * m && H > 2 * m) canvas_quad(&b, white, m, m, W - m, H - m, 0, 0, 1, 1, CANVAS_RGBA(35, 36, 40, 235), clip);
    canvas_flush(c, &b);
}

static void (*g_menu_open)(int);   // set below (mkwmp_community_set_menu_open)

// The invitation is done (Join or Not now). A popup closes, and the runtime takes down the overlay it brought up for
// it. A drawer closes, and in the game the runtime's menu too, back to the game.
static void log_done(void *arg) {   // the worker's: the UI thread is the game's in the game, and never logs
    int r = (int)(intptr_t)arg;
    online_core_log("community: the invitation was answered; %s", r == 2 ? "the drawer closes" : r ? "popup(NULL) returned 1" : "popup(NULL) returned 0");
}

static void drawer_done(const MkwUiBuilder *b) {
    if (ui_has_popup()) {
        int r = ui_popup(NULL);
        online_core_post(log_done, (void *)(intptr_t)r);
        return;
    }
    online_core_post(log_done, (void *)(intptr_t)2);
    ui_open(NULL);
    void (*menu_open)(int) = g_menu_open;
    if (b->host == MKW_UI_HOST_GAME && menu_open) menu_open(0);
}

// The invitation in two columns (a runtime with MkwUiBuilder.column, which makes a popup wide): the card, as an
// invitation page shows one, on the left; the message and Not now on the right. One under the other where narrow.
static void build_columns(const MkwUiBuilder *b) {
    const uint32_t logo = plat_load(&g_logo);
    b->column(b, &(MkwUiColumn){.size = sizeof(MkwUiColumn), .weight = 1.1f, .align = MKW_UI_ALIGN_CENTER,
                                .inset = CARD_INSET, .background = draw_card, .flags = MKW_UI_COLUMN_DARK});
    b->spacer(b, 28);
    if (logo) b->image(b, logo, 112, 112);
    b->spacer(b, 14);
    b->text(b, MKW_UI_TONE_NORMAL, kCommunity.invited);
    b->heading(b, "Infinity");   // the server's name: never translated
    b->spacer(b, 22);
    if (b->button(b, "cm.join", kCommunity.join, MKW_UI_BUTTON_PRIMARY)) {
        ui_open_url(MKWMP_COMMUNITY_URL);
        drawer_done(b);
    }
    b->spacer(b, 28);
    b->column(b, &(MkwUiColumn){.size = sizeof(MkwUiColumn), .weight = 1, .align = MKW_UI_ALIGN_START});
    b->section(b, kCommunity.heading);
    b->text(b, MKW_UI_TONE_NORMAL, kCommunity.text);
    b->spacer(b, 16);
    if (b->button(b, "cm.later", kCommunity.later, MKW_UI_BUTTON_NORMAL)) drawer_done(b);
    b->spacer(b, 8);
    b->text(b, MKW_UI_TONE_DIM, "discord.gg/8G8DEZ9Ukr");
    b->columns_end(b);
}

static int has_columns(const MkwUiBuilder *b) {
    return MKW_UI_HAS(b, MkwUiBuilder, heading) && b->column && b->columns_end && b->heading;
}

// user: non-NULL for the drawer (Join and Not now close it), NULL for Options > Infinity (it stays)
static void build(const MkwUiBuilder *b, void *user) {
    const int drawer = user != NULL;
    if (!ui_builder_ok(b)) return;
    if (b->opened || !plat_load(&g_loading)) load_pictures();
    if (drawer && has_columns(b)) {
        build_columns(b);
        return;
    }
    if (!drawer) {   // a sidebar entry: a card on top, level with the entry, then the banner, the message and Join
        // A pad's right moves the focus to the nearest stop that way (the runtime's kit, Ui::Nearest). Infinity is the
        // first entry: under the banner Join would be farther than the overlay's tabs over the content, and right from
        // the entry would go to a tab. The card (pressed: as Join) is beside the entry.
        const uint32_t logo = plat_load(&g_logo);
        const MkwUiIcon icon = logo ? (MkwUiIcon){.kind = MKW_UI_ICON_TEXTURE, .texture = logo} : ui_icon("friends");
        if (b->card(b, "cm.card", "Infinity", kCommunity.heading, &icon, MKW_UI_TONE_NORMAL)) ui_open_url(MKWMP_COMMUNITY_URL);
        b->spacer(b, 16);
        b->canvas(b, "cm.banner", 0, BANNER_H, draw_banner, NULL);
        b->spacer(b, 8);
        b->text(b, MKW_UI_TONE_NORMAL, kCommunity.text);
        b->spacer(b, 12);
        if (b->button(b, "cm.join", kCommunity.join, MKW_UI_BUTTON_PRIMARY)) ui_open_url(MKWMP_COMMUNITY_URL);
        b->spacer(b, 8);
        b->text(b, MKW_UI_TONE_DIM, "discord.gg/8G8DEZ9Ukr");
        return;
    }
    // a popup is at most 85 % of the picture high: a shorter banner keeps Join, Not now and the address in view
    b->canvas(b, "cm.banner", 0, drawer && ui_has_popup() ? BANNER_POPUP_H : BANNER_H, draw_banner, NULL);
    b->spacer(b, 4);
    b->section(b, kCommunity.heading);
    b->text(b, MKW_UI_TONE_NORMAL, kCommunity.text);
    b->spacer(b, 12);
    if (b->button(b, "cm.join", kCommunity.join, MKW_UI_BUTTON_PRIMARY)) {
        ui_open_url(MKWMP_COMMUNITY_URL);
        drawer_done(b);
    }
    if (b->button(b, "cm.later", kCommunity.later, MKW_UI_BUTTON_NORMAL)) drawer_done(b);
    b->spacer(b, 8);
    b->text(b, MKW_UI_TONE_DIM, "discord.gg/8G8DEZ9Ukr");
}

// ---- Infinity: the first entry of the sidebars of Mods > MKWMP > Options and of the overlay's tab Online, never the one
// the page opens on. A runtime with MkwUiApi.popup also reads MkwUiPage.start_entry, which pages.c sets (Profile,
// Status): the entry is never hidden there. Before it, a runtime opens a sidebar page on its first entry that is not
// HIDDEN. So there the entry is HIDDEN while its page is not on screen: the page opens on its start entry, and in that
// first frame the page's own build (mkwmp_community_*_build) shows the entry above it, which stays selected. A watcher
// hides it again once the page has not been built for HIDE_AFTER_MS (the start screen and the overlay build a shown page
// every frame).
enum { HIDE_AFTER_MS = 500 };
enum { SPOT_OPTIONS, SPOT_ONLINE, SPOTS };
typedef struct NavSpot {
    const char *page;
    int32_t hidden;
    uint64_t built_ms;
} NavSpot;
static NavSpot g_spots[SPOTS] = {{"options", 1, 0}, {"online", 1, 0}};
static PlatThread *g_watcher;
static PlatEvent *g_stop;
static int32_t g_stopping;

static void register_nav(NavSpot *s, int hidden) {
    if (ui_has_popup()) hidden = 0;   // start_entry: nothing to hide
    uint32_t logo = plat_load(&g_logo);
    MkwUiIcon icon = logo ? (MkwUiIcon){.kind = MKW_UI_ICON_TEXTURE, .texture = logo} : ui_icon("friends");
    plat_store(&s->hidden, hidden);
    ui_nav((MkwUiNavItem){.page = s->page, .id = "infinity", .label = "Infinity", .icon = icon, .order = 1, .build = build,
                          .flags = hidden ? MKW_UI_HIDDEN : 0});
}

static void register_entries(uint32_t logo) {
    MkwUiIcon icon = logo ? (MkwUiIcon){.kind = MKW_UI_ICON_TEXTURE, .texture = logo} : ui_icon("friends");
    ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "community", UI_TITLE(kCommunityEn.title), .build = build,
                        .user = (void *)1, .present = MKW_UI_PRESENT_DRAWER, .icon = icon});
    for (int i = 0; i < SPOTS; i++) register_nav(&g_spots[i], plat_load(&g_spots[i].hidden));
}

static void page_built(NavSpot *s) {
    __atomic_store_n(&s->built_ms, plat_ms(), __ATOMIC_SEQ_CST);
    if (plat_load(&s->hidden) && !ui_has_popup()) register_nav(s, 0);
}

void mkwmp_community_options_build(const MkwUiBuilder *b, void *user) {
    (void)b, (void)user;
    page_built(&g_spots[SPOT_OPTIONS]);
}

void mkwmp_community_online_build(const MkwUiBuilder *b, void *user) {
    (void)b, (void)user;
    page_built(&g_spots[SPOT_ONLINE]);
}

// The invitation over the game: menu_open(1), then the pages OPEN_AFTER_MS later (the overlay drops what a mod asks for
// in the frame it opens on, and before). 0: nothing waits.
enum { OPEN_AFTER_MS = 400 };
static void (*g_menu_open)(int);
static uint64_t g_open_at;

void mkwmp_community_set_menu_open(void (*menu_open)(int open)) { g_menu_open = menu_open; }

static void open_pages(void) {
    ui_open("online");   // the overlay's tab Online, the invitation over it
    ui_open("community");
}

static void watch(void *arg) {
    (void)arg;
    while (!plat_load(&g_stopping)) {
        plat_event_wait(g_stop, 100);
        if (plat_load(&g_stopping)) break;
        uint64_t open_at = __atomic_load_n(&g_open_at, __ATOMIC_SEQ_CST);
        if (open_at && plat_ms() >= open_at && __atomic_compare_exchange_n(&g_open_at, &open_at, 0, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            open_pages();
            online_core_log("community: the Discord invitation opened over the game");   // here: never on the game's thread
        }
        for (int i = 0; i < SPOTS; i++) {
            NavSpot *s = &g_spots[i];
            uint64_t at = __atomic_load_n(&s->built_ms, __ATOMIC_SEQ_CST);
            if (!plat_load(&s->hidden) && plat_ms() - at > HIDE_AFTER_MS && !ui_has_popup()) register_nav(s, 1);
        }
    }
}

static void stop_watcher(void) {   // the core stops (on_close): the watcher goes before the table does
    if (!g_watcher) return;
    plat_store(&g_stopping, 1);
    plat_event_set(g_stop);
    plat_thread_join(g_watcher);
    g_watcher = NULL;
    for (int i = 0; i < SPOTS; i++) plat_store(&g_spots[i].hidden, 1);
}

static void start_watcher(void) {
    if (g_watcher) return;
    if (!g_stop) g_stop = plat_event_new(0);
    plat_store(&g_stopping, 0);
    if (g_stop) g_watcher = plat_thread_new(watch, NULL);
    online_core_on_stop(stop_watcher);
}

int mkwmp_community_invite_once(void) {
    int32_t due = DUE_YES;
    if (!__atomic_compare_exchange_n(&g_due, &due, DUE_NO, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return 0;
    online_core_post(job_seen, NULL);   // the setting is written on the worker, never on the caller's thread
    load_pictures();
    if (ui_popup("community")) return 1;   // a runtime with popups: over the game too, its overlay comes and goes with it
    void (*menu_open)(int) = g_menu_open;
    if (menu_open && mkwmp_ui_host() == MKW_UI_HOST_GAME && g_watcher) {
        menu_open(1);   // the runtime's menu over the game, as F1; the watcher asks for the pages once it is up
        __atomic_store_n(&g_open_at, plat_ms() + OPEN_AFTER_MS, __ATOMIC_SEQ_CST);
    } else {
        open_pages();
    }
    return 1;
}

int mkwmp_page_community_register(void) {
    for (int i = 0; i < SPOTS; i++) plat_store(&g_spots[i].hidden, 1);
    register_entries(plat_load(&g_logo));
    start_watcher();
    online_core_post(job_read, NULL);
    load_pictures();   // the logo is the sidebar entry's icon: read once, on the worker
    return 1;
}
