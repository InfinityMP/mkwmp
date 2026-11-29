// The profile pictures of the people the mod's pages show on Nextendo Network (the player, friends, who asked, who
// was asked, who was met), kept as files on this device. A port of the MKWMP launcher's NextendoAvatars, with its
// limits (docs/contracts/NEXTENDO_API.md, section 6).
//
// A picture comes from GET <origin>/api/avatar?pid=N, the network's public route, asked WITHOUT the sign-in: no token
// ever goes with it, and a redirect is never followed. One picture at a time, with a pause between two, and only when
// it is missing, when the person's look key changed, or when it is older than a day (an hour for the player's own,
// which has no key). "No picture" is remembered the same way. A 429 is obeyed, a failure waits longer and longer.
//
// On disk: <the mod's data folder>/nextendo-avatars/<who>-<key>-<what>.img, named by hashes (no pid, no name), and
// index.txt beside them (one line per person: the three hashes, the size, when it came, when it was last wanted).
// Only JPEG and PNG are kept, by their first bytes; 2 MB at most each and 50 MB in all (the least recently wanted go
// first); a picture nobody wanted for 30 days goes at the next start. Everything goes when the account is unlinked.
//
// Asking is OFF until something can draw a picture (nx_avatars_enable): the "ui" extension's list items take no
// picture yet and the mod has no decoder for a 256x256 JPEG, so today nothing is fetched at all.
#ifndef MKWMP_NX_AVATARS_H
#define MKWMP_NX_AVATARS_H

#include <stddef.h>
#include <stdint.h>

enum { NX_AVATAR_MAX_BYTES = 2 * 1024 * 1024, NX_AVATAR_WANTS = 420, NX_AVATAR_ENTRIES = 512 };
#define NX_AVATAR_MAX_TOTAL (50ll * 1024 * 1024)
#define NX_AVATAR_NO_KEY "0"   // the key of someone whose look is not known (the player, a player met)

// ---- pure
// "#rrggbb" in lowercase from "#RRGGBB" or "#rgb"; 0 and "" for anything else.
int nx_hex_color(const char *text, char out[8]);
// How the network draws someone, from one entry of its lists: the colour behind the picture, and a key that changes
// when they chose another picture or colour (16 hex digits of SHA-256(avatar "\n" color); what "avatar" holds is
// never kept).
void nx_look_of(const char *entry, char color[8], char key[17]);
// What a file of pid starts with: 20 hex digits, not the pid and not to be turned back into it by reading the folder.
void nx_avatar_id(int64_t pid, char out[21]);
int nx_avatar_is_picture(const void *bytes, size_t n);   // JPEG or PNG, by the first bytes (16 at least)

// ---- the cache
typedef struct {
    int64_t pid;
    char key[17];   // the look key it must be of, or NX_AVATAR_NO_KEY
    int own;        // the player's own: asked again after an hour, not a day
} NxAvatarWant;
void nx_avatars_enable(int on);   // 1: pictures may be asked for
// Whose pictures are shown now, the most wanted first (it replaces the last call's). Asks nothing itself.
void nx_avatars_want(const NxAvatarWant *wants, int n);
// The service's thread: asks for the first picture that is due. 1 when one was asked for and the next may be asked
// after the pause; 0 when none is due, asking is off, or the network said to wait.
int nx_avatars_service(void);
// The file of someone's picture. 1 when there is one (out gets its path); reads no file.
int nx_avatars_path(int64_t pid, char *out, size_t cap);
uint32_t nx_avatars_rev(void);   // counts the pictures that arrived, changed or went
void nx_avatars_clear(void);     // the account was unlinked: no picture of anyone it knew stays on this device
void nx_avatars_held(int *count, long long *bytes);
// ---- for tests
void nx_avatars_set_limit(long long most_bytes);   // 0: NX_AVATAR_MAX_TOTAL
void nx_avatars_forget(void);                      // what is in memory goes (the files stay): as a new process

#endif
