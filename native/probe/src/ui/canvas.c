#include "canvas.h"

#include "../online/core.h"
#include "../plat.h"

#include <string.h>

static PlatLock g_lock = PLAT_LOCK_INIT;
static uint32_t g_white;
static int g_hooked;

static void release(void) {
    plat_lock(&g_lock);
    uint32_t tex = g_white;
    g_white = 0;
    plat_unlock(&g_lock);
    const MkwUiApi *ui = ui_api();   // still the table: the core stops before the registrations are taken away
    if (tex && ui && ui->texture_destroy) ui->texture_destroy(ui->ctx, tex);
}

uint32_t canvas_white(void) {
    plat_lock(&g_lock);
    uint32_t tex = g_white;
    int hook = 0;
    if (!tex) {
        const MkwUiApi *ui = ui_api();
        if (ui && ui->texture_create) {
            uint8_t px[2 * 2 * 4];
            memset(px, 255, sizeof px);
            tex = g_white = ui->texture_create(ui->ctx, 2, 2, px, 2 * 4, 0);
            hook = tex && !g_hooked;
            if (hook) g_hooked = 1;
        }
    }
    plat_unlock(&g_lock);
    if (hook) online_core_on_stop(release);
    return tex;
}

int canvas_quad(CanvasBatch *b, uint32_t texture, float x0, float y0, float x1, float y1, float u0, float v0, float u1,
                float v1, uint32_t col, const float clip[4]) {
    // texture 0: plain colour (a runtime that makes no textures of the mod's, as the PS5 port's, draws it in its own white)
    if (b->quads >= b->cap || b->quads * 4 + 4 > 65535) return 0;
    if (b->cmds == 0 || b->cmd[b->cmds - 1].texture != texture) {
        if (b->cmds >= b->cap) return 0;
        MkwDrawCmd *c = &b->cmd[b->cmds++];
        memcpy(c->clip, clip, sizeof c->clip);
        c->texture = texture, c->vtx_offset = 0, c->idx_offset = (uint32_t)b->quads * 6, c->idx_count = 0;
    }
    MkwDrawVert *v = &b->vtx[b->quads * 4];
    v[0] = (MkwDrawVert){x0, y0, u0, v0, col};
    v[1] = (MkwDrawVert){x1, y0, u1, v0, col};
    v[2] = (MkwDrawVert){x1, y1, u1, v1, col};
    v[3] = (MkwDrawVert){x0, y1, u0, v1, col};
    uint16_t base = (uint16_t)(b->quads * 4);
    uint16_t *i = &b->idx[b->quads * 6];
    i[0] = base, i[1] = (uint16_t)(base + 1), i[2] = (uint16_t)(base + 2);
    i[3] = base, i[4] = (uint16_t)(base + 2), i[5] = (uint16_t)(base + 3);
    b->cmd[b->cmds - 1].idx_count += 6;
    b->quads++;
    return 1;
}

void canvas_flush(const MkwUiCanvas *c, const CanvasBatch *b) {
    if (!c || !c->triangles || b->quads == 0) return;
    MkwDrawList list = {.vtx = b->vtx, .idx = b->idx, .cmd = b->cmd, .n_vtx = (uint32_t)b->quads * 4,
                        .n_idx = (uint32_t)b->quads * 6, .n_cmd = (uint32_t)b->cmds};
    c->triangles(c, &list, 1);
}
