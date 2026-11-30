// Options > Voice & Camera and the entry "Voice" of the Online tab (work package M7 of
// docs/native-ui/PHASE3-MOD-ONLINE.md): the descriptors over online/voicedev.c (the voice library: device lists, tests,
// the voice room, the muted players) and camlib.c (the camera library: device list, preview). Settings are the mod's
// own keys, which the game reads while it runs (seatd.c every 2 s, camera.c at its start):
//   voice 0/1 (default 1), voice_input, voice_output (device ids, "" the system default), voice_in_gain,
//   voice_out_gain (1..100, default 100), camera 0/1 (my camera is shown), camera_view 0/1 (I see friends'),
//   camera_mirror 0/1, camera_device (id, "" the first), consent18 (read only: the camera needs it).
// There is no push-to-talk: the launcher had none either (the engine opens the microphone by voice activity).
#ifndef MKWMP_UI_PAGE_VOICE_H
#define MKWMP_UI_PAGE_VOICE_H

#include <stddef.h>

// The settings above as the pages last read them (a worker job reads; a build only copies).
typedef struct VoiceUiSettings {
    int loaded;          // read at least once since the page came on screen
    int voice, camera, view, mirror, consent;
    int in_gain, out_gain;
    char input[256], output[256], camera_device[256];
} VoiceUiSettings;
void page_voice_settings(VoiceUiSettings *out);
// Queues a read of the settings (a page came on screen).
void page_voice_settings_read(void);
// The camera test page's mirror switch: stored and written (keys camera_mirror).
void page_voice_set_mirror(int on);

// Registers the sidebar entry options/voice (replacing the placeholder: same id), the Online tab's entry online/voice
// (replacing page_online.c's, so call this after mkwmp_page_online_register) and the page "camera-test"
// (page_camera_test.c). `order` is the position in the Options sidebar. Points the voice library at the mod's folder.
// 1 done.
int mkwmp_page_voice_register(int order, int online_order);

#endif
