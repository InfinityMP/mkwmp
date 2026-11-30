// The page "camera-test" (Options > Voice & Camera > Test camera): the chosen camera's live picture through a canvas
// (triangles with a texture the page updates from camlib.c's newest frame). Only the player sees it: nothing is sent
// anywhere. Work package M7 of docs/native-ui/PHASE3-MOD-ONLINE.md.
//
// The picture is captured while the page is on screen (camlib_preview, every frame) and the camera closes by itself
// 1.5 s after the page is left. In the game the page shows what the game's own camera captures, when it does, and starts
// nothing: the game's camera is camera.c's.
#ifndef MKWMP_UI_PAGE_CAMERA_TEST_H
#define MKWMP_UI_PAGE_CAMERA_TEST_H

// Registers the page "camera-test". 1 done.
int mkwmp_page_camera_test_register(void);

#endif
