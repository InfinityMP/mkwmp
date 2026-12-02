// What the mod's two canvases (the microphone's level bar in ui/page_voice.c, the camera's picture in
// ui/page_camera_test.c) share: a white texture for plain colour (every draw command of MkwDrawList names a texture)
// and a coloured, textured rectangle as two triangles. UI thread only (a canvas's draw runs there).
#ifndef MKWMP_UI_CANVAS_H
#define MKWMP_UI_CANVAS_H

#include "ui.h"

// The bytes R, G, B, A in memory (MkwDrawVert.col).
#define CANVAS_RGBA(r, g, b, a) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(g) << 8 | (uint32_t)(r))

// A texture of white texels, made at the first call and kept until the online core stops (then destroyed); 0 when the
// runtime refused or the UI does not run.
uint32_t canvas_white(void);

// A growing set of rectangles in one list: room for `cap` of them (the arrays are the caller's).
typedef struct CanvasBatch {
    MkwDrawVert *vtx;
    uint16_t *idx;
    MkwDrawCmd *cmd;
    int cap, quads, cmds;
} CanvasBatch;
// Appends the rectangle (x0,y0)-(x1,y1) with the texture region u0,v0-u1,v1 in colour col (texture 0: plain colour, for
// a runtime that gave no white texture: the overlays of mkw-recomp and the PS5 port draw it with their own white). A rectangle is a command of
// its own when its texture differs from the previous one's (else it joins that command). 1 added, 0 full.
int canvas_quad(CanvasBatch *b, uint32_t texture, float x0, float y0, float x1, float y1, float u0, float v0, float u1,
                float v1, uint32_t col, const float clip[4]);
// Sends the batch to the canvas (nothing when it is empty).
void canvas_flush(const MkwUiCanvas *c, const CanvasBatch *b);

#endif
