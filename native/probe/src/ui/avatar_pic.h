// The pictures of Nextendo people as textures for MkwUiIcon (MKW_UI_ICON_AVATAR): the files nx_avatars.c keeps (JPEG
// or PNG, 2 MB at most) are decoded here once into RGBA and uploaded with the runtime's texture_create. The UI
// thread's: a build asks, and gets 0 (the letter disc) while there is no picture, the runtime has no textures, or the
// file does not decode.
#ifndef MKWMP_AVATAR_PIC_H
#define MKWMP_AVATAR_PIC_H

#include <stdint.h>

// The texture of pid's picture: created the first time it is asked after the picture arrived or changed (the old
// one is destroyed), the same handle every time after. 0: none. A file that does not decode is not tried again until
// it changes.
uint32_t avatar_texture(int64_t pid);
// Textures created, since the process started (tests).
int avatar_textures_created(void);

#endif
