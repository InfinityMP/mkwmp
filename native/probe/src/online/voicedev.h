// The voice library seen from the mod's pages (docs/native-ui/PHASE3-MOD-ONLINE.md, section 4.9, work package M7): the
// microphone and output lists, the device tests (level, hear myself, chime), who is in the voice room, and the players the
// player muted. Works in both hosts: the library (mkwmp-voice.dll / libmkwmp-voice.so, native/voice) is loaded from the
// mod's folder the first time a page asks, on the online core's worker, because loading it and listing devices can take
// a while (Linux: up to 3 s) and a page's build never waits. In the game the library is the one voice.c drives (the same
// file, one instance); in the start screen it is loaded for the settings page only and nothing is connected to a relay.
//
// Threads: voicedev_refresh, voicedev_mic_test, voicedev_chime and voicedev_mute queue jobs on the core's worker (so the
// core must run). Everything else returns at once and may be called from a build or a canvas's draw: it copies state or
// reads the library's atomics (mkwmp_voice_test_level and _status, mkwmp_voice_peers: "every call returns at once").
//
// Persistent state is the mod's settings, as the game reads it (seatd.c's voice_get, every 2 s while online):
//   voice (0/1), voice_input, voice_output (device ids), voice_in_gain, voice_out_gain (1..100): page_voice.c
//   mutes.1 .. mutes.3: "account:name,..." (seatd.c's format), kept here
#ifndef MKWMP_ONLINE_VOICEDEV_H
#define MKWMP_ONLINE_VOICEDEV_H

#include <stddef.h>
#include <stdint.h>

enum { VOICEDEV_MAX = 64, VOICEDEV_ID = 256, VOICEDEV_NAME = 96, VOICEDEV_MUTES_MAX = 64, VOICEDEV_PEERS_MAX = 24 };

typedef struct VoiceDevice {
    char id[VOICEDEV_ID];     // "" is never listed: the system default is the page's own first choice
    char name[VOICEDEV_NAME];
} VoiceDevice;

typedef struct VoiceMute {
    uint64_t account;
    char name[40];   // "" when it was not known
} VoiceMute;

// What a library gives the page: where it came from and what it can do.
enum {
    VOICEDEV_LIB_UNKNOWN = 0,   // nobody asked yet
    VOICEDEV_LIB_LOADING,       // the first load or listing is queued or runs
    VOICEDEV_LIB_MISSING,       // no library file, another version, or an export of the first ABI is missing
    VOICEDEV_LIB_READY,         // devices are listed; test_api says whether tests exist
};

typedef struct VoiceDevView {
    int lib;                 // VOICEDEV_LIB_*
    int listed;              // the lists were read at least once
    int listing;             // a listing is queued or runs
    int n_in, n_out;         // devices listed (the page reads them with voicedev_device)
    int test_api;            // the library has the device tests (MKWMP_VOICE_TEST_API >= 1)
    int mic_wanted, hear_wanted;   // what the player asked: the test and "hear myself"
    int test_busy;           // a test job is queued or runs
    int n_mutes;
    uint32_t rev;            // counts changes of the above and of the mutes
} VoiceDevView;

// The library's functions this module calls. The library fills it; the tests give their own (voicedev_test_library).
typedef struct VoiceDevFns {
    int (*abi)(void);
    int (*devices_json)(char *buf, int cap);
    int (*test_api)(void);   // optional (NULL: an older library without tests)
    int (*test_mic)(int on, int hear, const char *input, const char *output, int input_gain, int output_gain);
    int (*test_chime)(const char *output, int output_gain);
    int (*test_level)(void);
    int (*test_status)(void);
    void (*test_stop)(void);
    // optional: who is in the voice room (the game's, through the same library instance voice.c drives)
    int (*peers)(void *out, int cap);          // mkwmp_voice_peer array
    int (*room_state)(void *out);              // mkwmp_voice_room
    int (*status)(void);
} VoiceDevFns;

// The folder of the library (the mod's folder, MkwUiApi.mod_dir); "" is the probe's home.
void voicedev_set_dir(const char *dir);
// Tests: use these functions in place of the library file. NULL goes back to the file.
void voicedev_test_library(const VoiceDevFns *fns);

void voicedev_view(VoiceDevView *out);
// The entries of `"key":[{"id":"..","name":".."},...]` in a library's device JSON (voice: "inputs" and "outputs",
// camera: "devices"), JSON escapes undone, at most max. Returns how many. Pure.
int voicedev_parse_list(const char *json, const char *key, VoiceDevice *dst, int max);
// Device i of the list (input: 1 microphones, 0 outputs). 1 when there is one.
int voicedev_device(int input, int i, VoiceDevice *out);
// Queues the library's load and a listing of the devices (a page came on screen, or the player asked again). 1 queued
// or already so; 0 when the core does not run.
int voicedev_refresh(void);

// ---- the device tests. The settings of the moment (devices and levels in the mod's settings) are used each time.
// Switches the microphone test and "hear myself" (hear implies the test). Queued; the view's *_wanted says what the
// player asked, voicedev_test_status what the library does.
int voicedev_mic_test(int on, int hear);
// The settings changed during a test (a device, a level): the library gets them. Queued.
int voicedev_test_apply(void);
int voicedev_chime(void);
// MKWMP_VOICE_TEST_* of the library now (0 without tests or without a library); at once.
int voicedev_test_status(void);
// The microphone's loudest part since the last call, 0..100; at once. Only the meter reads it.
int voicedev_test_level(void);
// Everything of the tests ended (the page went away). Queued; ended at once when the library is at hand.
void voicedev_test_end(void);

// ---- who is in the voice room (game only; empty elsewhere)
typedef struct VoicePeer {
    uint64_t account;
    int talking, muted, self;
} VoicePeer;
typedef struct VoiceRoom {
    int known;          // the relay has said (room mode on and a state came)
    int relay;          // its state version: 1 knows no friend rooms, 2 does
    uint64_t room_id;   // 0: in no friend room
    int subscribed, running, sending, listen_only;   // MKWMP_VOICE_* of the library
    int n;              // peers
    VoicePeer peer[VOICEDEV_PEERS_MAX];
} VoiceRoom;
void voicedev_room(VoiceRoom *out);

// ---- the muted players (settings mutes.1..3, the game reads them every 2 s)
int voicedev_mutes(VoiceMute *out, int max);
int voicedev_is_muted(uint64_t account);
// Mutes or unmutes; queued (the settings are written on the worker). The name is kept for the list.
int voicedev_mute(uint64_t account, const char *name, int muted);
// Reads the list from the settings again (a page came on screen). Queued.
void voicedev_mutes_reload(void);
// Called right after account_delete(): the worker runs both in that order. Once the profile is deleted, the players it
// muted are forgotten with it.
void voicedev_mutes_forget(void);

// The account id the server and the lobby derive from a name (friends.c's friends_account_id, the same bytes).
uint64_t voicedev_account_of(const char *name);

#endif
