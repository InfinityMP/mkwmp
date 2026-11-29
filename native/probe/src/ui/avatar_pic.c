#include "avatar_pic.h"

#include "../online/core.h"
#include "../online/nx_avatars.h"
#include "../plat.h"
#include "ui.h"

#include "stb_image.h"

#include <stdlib.h>
#include <string.h>

enum { SLOTS = 12, SIDE_MAX = 1024 };   // pictures held as textures at once; the largest side accepted

typedef struct {
    int64_t pid;       // 0: free
    uint64_t file;     // hash of the file's path (the name holds the content's hash)
    uint32_t texture;  // 0: the file did not decode
    unsigned age;
} Slot;

static PlatLock g_lock = PLAT_LOCK_INIT;
static Slot g_slot[SLOTS];
static unsigned g_clock;
static int g_created, g_hooked;

static uint64_t hash(const char *s) {
    uint64_t h = 1469598103934665603ull;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 1099511628211ull;
    return h;
}

static void drop(Slot *s, const MkwUiApi *ui) {
    if (s->texture && ui && ui->texture_destroy) ui->texture_destroy(ui->ctx, s->texture);
    memset(s, 0, sizeof *s);
}

static void release(void) {
    const MkwUiApi *ui = ui_api();   // still the table: the core stops before the registrations are taken away
    plat_lock(&g_lock);
    for (int i = 0; i < SLOTS; i++) drop(&g_slot[i], ui);
    plat_unlock(&g_lock);
}

// RGBA of the file at path, or NULL. The caller frees with stbi_image_free.
static uint8_t *decode(const char *path, int *w, int *h) {
    uint8_t *bytes = malloc(NX_AVATAR_MAX_BYTES);
    if (!bytes) return NULL;
    long n = plat_read_file(path, bytes, NX_AVATAR_MAX_BYTES);
    uint8_t *rgba = NULL;
    int comp = 0;
    if (n > 0 && stbi_info_from_memory(bytes, (int)n, w, h, &comp) && *w > 0 && *h > 0 && *w <= SIDE_MAX && *h <= SIDE_MAX)
        rgba = stbi_load_from_memory(bytes, (int)n, w, h, &comp, 4);
    free(bytes);
    return rgba;
}

uint32_t avatar_texture(int64_t pid) {
    const MkwUiApi *ui = ui_api();
    if (pid <= 0 || !ui || !ui->texture_create) return 0;
    char path[1100];
    int have = nx_avatars_path(pid, path, sizeof path);
    uint64_t file = have ? hash(path) : 0;
    plat_lock(&g_lock);
    Slot *mine = NULL, *free_slot = NULL, *oldest = &g_slot[0];
    for (int i = 0; i < SLOTS; i++) {
        Slot *s = &g_slot[i];
        if (s->pid == pid) mine = s;
        else if (!s->pid && !free_slot) free_slot = s;
        if (s->age < oldest->age) oldest = s;
    }
    uint32_t tex = 0;
    if (mine && mine->file == file) {   // the same file (or still none): what is held
        mine->age = ++g_clock;
        tex = mine->texture;
        plat_unlock(&g_lock);
        return tex;
    }
    if (mine) drop(mine, ui);   // another picture, or none any more
    if (!have) {
        plat_unlock(&g_lock);
        return 0;
    }
    Slot *at = mine ? mine : free_slot ? free_slot : oldest;
    if (at->pid) drop(at, ui);
    plat_unlock(&g_lock);

    int w = 0, h = 0;
    uint8_t *rgba = decode(path, &w, &h);
    if (rgba) {
        tex = ui->texture_create(ui->ctx, w, h, rgba, w * 4, 0);
        stbi_image_free(rgba);
    }
    plat_lock(&g_lock);
    if (at->pid) {   // taken meanwhile (another thread): the texture is not kept
        if (tex && ui->texture_destroy) ui->texture_destroy(ui->ctx, tex);
        tex = 0;
    } else {
        at->pid = pid, at->file = file, at->texture = tex, at->age = ++g_clock;
        if (tex) g_created++;
    }
    int hook = !g_hooked;
    g_hooked = 1;
    plat_unlock(&g_lock);
    if (hook) online_core_on_stop(release);
    return tex;
}

int avatar_textures_created(void) {
    plat_lock(&g_lock);
    int n = g_created;
    plat_unlock(&g_lock);
    return n;
}
