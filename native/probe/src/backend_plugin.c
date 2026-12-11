// The plugin backend of rtapi.h: mkw-recomp's native plugin API, version 1 (mkw_plugin.h: upstream's header as it
// is, runtime/plugin/mkw_plugin.h of adriadam10/mkw-recomp), Windows and Linux.
//
// The runtime loads mods/<mod>/plugin/mkwmp.dll (mkwmp.so) when the player has the mod enabled and calls
// mkw_plugin_init once, on the main thread, before the game code is loaded. We fill g_rt from its table and run the
// start-up shared with the winmm.dll proxy (probe.c). What the COFF backend dug out of mkw.exe (symbols, the .ovr
// table, g_host, the rt_dispatch import) is an API entry here, with two differences:
//   - indirect-call hooks are per address (override_address) and only while the game is being loaded, so the probe's
//     version-specific hooks (npln_address_hooks, camera_game_loaded) go in from on_game_loaded, not lazily online;
//   - the mod draws nothing of its own into the game: no labels, no notices (api->notice), no keypad (mkw-recomp
//     draws its own number pad for the software keyboard). What it does draw is the launcher's: its toasts and, on
//     plugin API 5, its overlay page, in the game's own frames (ingame.h; the launcher decides, the mod only draws).
//     The overlay trigger (overlay.h) is the one input of its own.
//
// Folders: the probe's home (mkwmp.log, mkwmp.env, the voice library) is the mod's folder, mods/<mod>/. mkwmp.toml
// and the lobby CA are read from there, else from the game's folder, where the MKWMP launcher writes them
// (config.c).
//
// Camera: with plugin API 3 and game 1.8.0, camera.c answers the game's GameChat calls (nn::chat) and fills the images
// it shows above the karts; on anything older nothing of it is registered.
//
// Accounts: everything is set up in the MKWMP launcher. The mod has no pages or tabs of its own in mkw-recomp's menus;
// the launcher writes the account it signed in with (consent18, server, pin, pin_name), the voice switch, devices and
// volumes and the camera switches into the mod's settings (plugin API 2: <player>/mod-settings/mkwmp.ini) whenever the
// game is closed (launcher/src/Mkwmp.Core/Launcher.ModSettings.cs). Started without the launcher, the mod signs in
// itself with them (seatd.c answers the launcher's local API in-process). A mkwmp.toml with a running launcher still
// wins; API 1 runtimes use mkwmp.toml only.
//
// Types: the probe's Cpu (recomp.h) starts with MkwCpu's guaranteed prefix (x0..x31, sp, pc), and both are passed by
// pointer, so a GuestFn is handed to the runtime as an MkwGuestFn as it is. Nothing here reads past that prefix.
//
// Modes (docs/native-ui/PHASE3-MOD-ONLINE.md section 6.1; ui/ui.h), chosen once per process: "launcher" (a running
// MKWMP launcher: everything above, untouched), "direct" (no launcher, a runtime without the "ui" extension: the mod's
// own sign-in above, untouched) and "native" (no launcher, a runtime with the extension, mkw_ui.h): as direct, plus
// the online core (online/core.h) and the mod's pages, tab and home items, drawn by the runtime from descriptors. The
// start screen is a process of its own that loads this library for its second export, mkw_ui_init, with no
// MkwPluginApi: nothing of the game is touched there.
#include "mkw_ui.h"   // brings mkw_plugin.h
#include "winepad.h"   // the controller under Wine / Proton: XInput asked at load (winepad.h)

#include "breadcrumbs.h"
#include "camera.h"
#include "camlib.h"
#include "config.h"
#include "crash.h"
#include "friends.h"
#include "guesthook.h"
#include "hacks.h"
#include "ingame.h"
#include "launcher.h"
#include "log.h"
#include "nextendo.h"
#include "nnssl.h"
#include "online/friendsvc.h"    // native mode: the friends list the game's own friend list reads
#include "online/nx_friends.h"   // native mode on the other network: the mod's own account (brings nextendo_auth.h)
#include "online/update.h"       // native mode: a required update holds online play; the updater's quit
#include "overlay.h"
#include "plat.h"
#include "probe.h"
#include "roomnet.h"
#include "rtapi.h"
#include "seatapi.h"
#include "seat.h"
#include "seatd.h"
#include "swkbdhook.h"
#include "ui/page_lobby.h"       // native mode: the lobby and the cheat flags kept by the mod (brings achook.h, rosterhook.h)
#include "ui/page_anticheat.h"     // the switch of the real-time cheat checks (achook.h)
#include "ui/page_community.h"     // the Discord invitation over the game (the runtime's menu_open)
#include "ui/page_online.h"
#include "ui/pacewatch.h"        // "Your PC can't keep up" (plugin API 7's game clock)
#include "ui/natwatch.h"         // "No answer to the network check" (natcheck.h)
#include "ui/versionwatch.h"     // "Nextendo doesn't accept this game version" (grpctrace.h)
#include "grpctrace.h"
#include "ui/page_support.h"     // Debug Mode's setting (Options > Support)
#ifndef MKWMP_BUILTIN
#include "online/bugreport.h"    // the performance log's state (mkw.ini)
#endif
#include "ui/ui.h"
#include "voice.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// The mkw-recomp releases the mod runs on: MKWMP_RECOMP_MIN or any later one, whatever follows the version number
// (MKWMP's fork "0.1.20-mkwmp.1", git describe's "0.1.22-3-gabcdef", "-dirty"). 0.1.20 is the first with the plugin
// API the mod needs and stays for the installs the MKWMP launcher made; 0.1.21 the first official release with the
// native interface. A newer release is accepted without a new mod release: what the runtime can do is never read from
// this string, every entry is taken by the size of its table (overlay.c, ingame.h, camera.c, pace.c), and what the
// game's code looks like by the build's address row and its guards (gameaddrs.c). MKWMP_RECOMP_TESTED, the newest
// release the mod was checked on, is only logged.
#define MKWMP_RECOMP_MIN "0.1.20"
#define MKWMP_RECOMP_TESTED "0.1.24"

#ifndef MKWMP_VERSION
#define MKWMP_VERSION "dev"
#endif

// "major.minor.patch" at the start of v -> 1 and out[3]; 0 when v does not start with three numbers ("dev", a commit).
static int recomp_parse(const char *v, unsigned out[3]) {
    for (int i = 0; i < 3; i++) {
        if (!v || *v < '0' || *v > '9') return 0;
        unsigned n = 0;
        while (*v >= '0' && *v <= '9') {
            if (n > 100000) return 0;
            n = n * 10 + (unsigned)(*v++ - '0');
        }
        out[i] = n;
        if (i < 2 && *v++ != '.') return 0;
    }
    return *v == 0 || *v == '-' || *v == '+';   // "0.1.200" is a number; "0.1.2x" is not a version
}

static int recomp_cmp(const unsigned a[3], const unsigned b[3]) {
    for (int i = 0; i < 3; i++)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

// 1: run on it; 0: older than MKWMP_RECOMP_MIN; -1: no version number to compare (a source build): run on it, the
// tables decide (logged).
static int recomp_supported(const char *version) {
#ifdef MKWMP_BUILTIN
    // a host that builds the mod into its own executable (build_builtin.py): the runtime it runs on is the one it
    // was built with, whatever its version string says (the host's, not mkw-recomp's)
    (void)version;
    return 1;
#else
    unsigned v[3], min[3];
    recomp_parse(MKWMP_RECOMP_MIN, min);
    if (!recomp_parse(version, v)) return -1;
    return recomp_cmp(v, min) >= 0;
#endif
}

// The game's display versions (MkwPluginApi.game_version) with an address table here (gameaddrs.c): 1.0.0, 1.8.0 and
// 1.9.0. Each plays online only with its own version (the servers keep them apart). A host that builds the mod in
// (MKWMP_BUILTIN) runs the game it was built for.
static int game_version_supported(const char *v) {
#ifdef MKWMP_BUILTIN
    (void)v;
    return 1;
#else
    return !strcmp(v, "1.9.0") || !strcmp(v, "1.8.0") || !strcmp(v, "1.0.0");
#endif
}

RtApi g_rt;

static const MkwPluginApi *g_api;
static int g_active;                     // probe_register registered overrides (mkwmp.toml or MKWMP_ENABLE)
static int g_needs_setup;                // enabled, but no account set up by the launcher: said at game load
static int g_seat_early;                 // take the seat when the game loads (seat mode "start")
static MkwmpMode g_mode;                 // launcher, native or direct: chosen once (mkw_plugin_init, or mkw_ui_init in
                                         // the start screen)

// The SDK names whose stock handlers the fs overrides chain to: npln.c's kRegs entries for ov_fs_open_file ...
// (the COFF backend takes the same handlers from mkw.exe's ov_open_file ... symbols).
static const char kFsOpenFile[] = "_ZN2nn2fs8OpenFileEPNS0_10FileHandleEPKci";
static const char kFsEntryType[] = "_ZN2nn2fs12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc";
static const char kFsReadFile[] = "_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvm";
static const char kFsFileSize[] = "_ZN2nn2fs11GetFileSizeEPlNS0_10FileHandleE";
static const char kFsCloseFile[] = "_ZN2nn2fs9CloseFileENS0_10FileHandleE";

static MkwGuestFn to_api(GuestFn fn) { return (MkwGuestFn)(void (*)(void))fn; }
static GuestFn to_guest(MkwGuestFn fn) { return (GuestFn)(void (*)(void))fn; }

// ---- g_rt entries that adapt an API entry (the API's 1 is success, as g_rt's)
static void pl_override(const char *name, GuestFn fn) {
    if (!g_api->override_symbol(name, to_api(fn))) mkwmp_log("plugin: override of %s refused by the runtime", name);
}

static uint64_t pl_call(Cpu *c, uint64_t fn, int n, ...) {
    uint64_t a[8] = {0};
    if (n < 0) n = 0;
    if (n > 8) n = 8;
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) a[i] = va_arg(ap, uint64_t);
    va_end(ap);
    return g_api->call((MkwCpu *)(void *)c, fn, n, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
}

static GuestFn pl_stock(const char *name) { return to_guest(g_api->stock(name)); }

static int pl_override_address(uint64_t addr, GuestFn fn) {
    return g_api->override_address(addr, to_api(fn)) != 0;
}

static uint64_t pl_call_original(Cpu *c) { return g_api->call_original((MkwCpu *)(void *)c); }

static int pl_guest_thread(Cpu *c) {
    (void)c;
    return 1;   // the API calls every override on the guest thread that made the call
}

// ---- the game is loaded: main is mapped, no guest instruction has run, override_address still answers
static void on_game_loaded(void *user) {
    (void)user;
    uint64_t main = g_api->module_base ? g_api->module_base("main") : 0;
    mkwmp_event("plugin: game %s loaded (build id %s, main at %#llx)", g_api->game_version ? g_api->game_version : "?",
              g_api->game_id ? g_api->game_id : "?", (unsigned long long)main);
    // connecting... / in line / connected, in the menus already. Native mode has no seat mode "start": the seat is taken
    // when the game asks for the network (Online Play), and the queue shows as a toast and in the Online tab.
    if (g_seat_early && g_active && g_mode != MKWMP_MODE_NATIVE) seat_take_early();
    if (g_needs_setup)
        mkwmp_log("plugin: online play is not set up: sign in with the MKWMP launcher (it writes the mod's settings)");
    if (main && main != GUEST_MAIN(0))
        mkwmp_log("plugin: main is not at %#llx: every version-specific hook stays off", (unsigned long long)GUEST_MAIN(0));
    else if (g_active) {
        npln_address_hooks();   // error skips, idle-kick guard, BulkGet / Pia / matchmake traces (by game build)
        camera_game_loaded();   // the game's "Use the camera?" prompt (nothing unless the camera is installed)
    }
    g_rt.override_address = NULL;   // closed from here on: a later install attempt sees no means and stays off
}

// ---- the mod's settings (plugin API 2), written by the MKWMP launcher while the game is closed
static int has_settings(const MkwPluginApi *api) {
    return api->size >= offsetof(MkwPluginApi, setting_set) + sizeof api->setting_set && api->setting_get;
}

static void game_exiting(void *user) {
    (void)user;
    // the devices closed before the process goes: the webcam, then the microphone and output (the relay is left)
    camlib_stop_now();
    voice_shutdown();
    seatd_stop();
    // the plugin goes: the runtime's menu keys are its own again (native mode never took them)
    if (g_mode != MKWMP_MODE_NATIVE) overlay_menu_redirect(g_api, 0);
    hacks_offline();
    log_flush();   // the session's last lines in mkwmp.log before the process ends (the writer thread ends with it)
}

// The network the mod's settings name, set up as the start of the game does it: 1 when one is (Nextendo Network with a
// linked account, or an MKWMP server with a signed-up name, its PIN and the consent), 0 when nothing is. Read at the
// start (use_settings), and again at the player's first Online Play when nothing was set up then and the mod's pages
// can set it up in the game (online_decide: npln_engage_unconfigured).
static int g_native_capable;   // no launcher in charge and a runtime with the "ui" extension (the mod's pages)
static int g_undecided;        // nothing set up at the start: the player's first Online Play decides (online_decide)
static int g_set_up;           // the last decide_settings set a network up (a seat service, or the Nextendo account)
static int g_camera;           // use_camera ran: the camera was installed for an MKWMP server at the start

// The settings a decision reads, as one string: what the player can change in the mod's pages (the network, the
// server and the Identity Provider it names, the account, the consent). Kept in memory only, never logged (the PIN is in it).
enum { SETUP_KEY_MAX = 800 };
static void setup_key(const MkwPluginApi *api, char *out, size_t cap) {
    static const char *const keys[] = {"play_on", "server", "identity", "pin_name", "pin", "consent18", "nx_pid"};
    size_t n = 0;
    out[0] = 0;
    for (size_t i = 0; i < sizeof keys / sizeof keys[0] && n + 1 < cap; i++) {
        char v[256] = "";
        api->setting_get(keys[i], v, sizeof v);
        int w = snprintf(out + n, cap - n, "%s\x1f", v);
        if (w < 0) break;
        n += (size_t)w < cap - n ? (size_t)w : cap - n - 1;
    }
}
static char g_decided_key[SETUP_KEY_MAX];   // setup_key at the last decision

static int decide_settings(const MkwPluginApi *api) {
    setup_key(api, g_decided_key, sizeof g_decided_key);
    char consent[8] = "", server[256] = "", pin[16] = "", pin_name[64] = "", voice[8] = "";
    api->setting_get("consent18", consent, sizeof consent);
    api->setting_get("server", server, sizeof server);
    api->setting_get("pin", pin, sizeof pin);
    api->setting_get("pin_name", pin_name, sizeof pin_name);
    int voice_on = api->setting_get("voice", voice, sizeof voice) && !strcmp(voice, "1");   // off until turned on
    // The MKWMP name is the one the launcher signed in with (pin_name), not the game's profile name.
    const char *name = pin_name;
    // Native mode on Nextendo Network (work package M8): no launcher, a runtime with the "ui" extension (the mod's own
    // pages hold the account; the entry is only looked at here, asking is the mode's job below), and the player's
    // settings say PLAY goes there. With a linked account the mod's own sign-in answers what the launcher did (the
    // session, the friends the game can know); without one the game stays offline and no MKWMP server is contacted,
    // whatever `server` holds (NEXTENDO_API.md section 2). A runtime without the extension never gets here.
    if (g_native_capable) {
        char play_on[16] = "", nx_pid[24] = "", nx_name[64] = "";
        api->setting_get("play_on", play_on, sizeof play_on);
        api->setting_get("nx_pid", nx_pid, sizeof nx_pid);
        api->setting_get("nx_username", nx_name, sizeof nx_name);
        if (nextendo_mode_of(play_on, nx_pid, server, pin)) {
            mkwmp_config_use_nextendo(nx_name);
            launcher_set_direct(nx_local_request);
            nextendo_set_source(nextendo_auth_session);
            mkwmp_log("plugin: online play goes to Nextendo Network with the account linked in the mod's pages: no MKWRecompMP "
                      "server is contacted, no seat is taken");   // never who: logs go into reports
            return 1;
        }
        if (nextendo_play_on(play_on, server, pin) == NX_PLAY_NEXTENDO) {
            mkwmp_log("plugin: online play is set to Nextendo Network and no account is linked: the game stays offline "
                      "(link one in the Online tab or Mods > MKWRecompMP > Options > Profile)");
            return 0;
        }
    }
    int lang_pt = api->language && (!strcmp(api->language, "pt-BR") || !strcmp(api->language, "pt"));
    if (strcmp(consent, "1") || !seatapi_name_ok(name) || !seatapi_pin_ok(pin)) {
        g_needs_setup = !mkwmp_config()->present;   // a mkwmp.toml (the launcher's) still works without them
        mkwmp_log("plugin: no MKWRecompMP account in the mod's settings (consent %s, %s): %s",
                  strcmp(consent, "1") ? "no" : "yes", seatapi_name_ok(name) && seatapi_pin_ok(pin) ? "signed up" : "not signed up",
                  g_needs_setup ? "online play stays off" : "using mkwmp.toml");
        return 0;
    }
    mkwmp_config_use_direct(name);
    if (!mkwmp_config()->direct) {
        mkwmp_log("plugin: mkwmp.toml names a launcher: it holds the seat, the mod's settings wait");
        return 0;
    }
    g_needs_setup = 0;
    SeatdConfig c = {0};
    seatapi_base(server, c.server, sizeof c.server);
    char identity[256] = "";   // the server's Identity Provider, when it names one: the account is there
    api->setting_get("identity", identity, sizeof identity);
    if (!seatapi_accounts_base(c.server, identity, c.accounts, sizeof c.accounts))
        snprintf(c.accounts, sizeof c.accounts, "%s", c.server);
    snprintf(c.name, sizeof c.name, "%s", name);
    snprintf(c.pin, sizeof c.pin, "%s", pin);
    c.voice = voice_on;
    c.setting_get = api->setting_get;
    c.setting_set = api->setting_set;
    // presence and the friends list (their changes are logged, not shown in the game): started once the mode is known
    // (seatd_watch_friends below), because in native mode the mod's own friends service holds both
    c.watch_friends = 0;
    c.lang_pt = lang_pt;
    seatd_start(&c);
    launcher_set_direct(seatd_request);
    char mode[16] = "";
    api->setting_get("seat_mode", mode, sizeof mode);
    g_seat_early = strcmp(mode, "online") != 0;   // "start" (default, as the launcher's): the seat when the game loads
    return 1;
}

// npln_recheck_at_online: the setup the mod's pages hold differs from the one decided (the player switched the network,
// the server or the account in the game; it has not gone online yet). On the game's thread.
static int setup_changed(void) {
    char now[SETUP_KEY_MAX];
    setup_key(g_api, now, sizeof now);
    int changed = strcmp(now, g_decided_key) != 0;
    memset(now, 0, sizeof now);
    return changed;
}

// npln_engage_unconfigured: the player's Online Play found nothing set up at the start, or a setup the player changed
// in the game since (npln_recheck_at_online); what the mod's pages hold now. On the game's thread, before the seat or
// the session is asked for.
static int online_decide(void) {
    if (g_set_up) {   // what the last decision set up goes first: its seat, its account, its backend
        mkwmp_log("plugin: the network or account changed in the game since the start: the old setup is let go");
        seatd_stop();
        mkwmp_config_forget_account();
        g_set_up = 0;
    }
    if (!(g_set_up = decide_settings(g_api))) return 0;
    // what mkw_plugin_init did after the mode for a network set up from the start
    if (mkwmp_config_nextendo()) {
        friends_set_source(NULL);   // the session's friends (nx_local_request), not the MKWMP friends service's
        camera_set_off_reason("not available on Nextendo Network");
    } else {
        if (g_mode == MKWMP_MODE_NATIVE) friends_set_source(friendsvc_local_request);
        // the camera goes in before the game loads: started on Nextendo, it stays off for this run
        if (!g_camera) camera_set_off_reason("the network was switched in the game: start the game again for the camera");
    }
    return 1;
}

// With the player's consent and a signed-up name (from the launcher, or the mod's pages), the plugin signs in itself
// (seatd.c) unless a running launcher started the game.
static void use_settings(const MkwPluginApi *api) {
    if (!has_settings(api)) {
        mkwmp_log("plugin: runtime without mod settings (plugin API 1): mkwmp.toml and the MKWMP launcher only");
        return;
    }
    // A mkwmp.toml the MKWMP launcher left beside mkw.exe names its local API; the launcher keeps it when it hands the
    // game over to the mod. Started without the launcher (mkw-recomp's own start screen), nobody answers there: the
    // mod's own settings and sign-in take over instead of waiting on a launcher that is not running.
    if (mkwmp_config()->launcher_port && !launcher_alive()) {
        mkwmp_log("plugin: mkwmp.toml names a launcher at port %d, but none is running: the mod's own settings apply",
                  mkwmp_config()->launcher_port);
        mkwmp_config_ignore_launcher();
    }
    g_native_capable = !mkwmp_config()->launcher_port &&
                       api->size >= offsetof(MkwPluginApi, extension) + sizeof api->extension && api->extension;
    // the seat given back when the game ends (else the server frees it after 60 s): also when online play is set up
    // later in the game
    if (api->size >= offsetof(MkwPluginApi, on_exit) + sizeof api->on_exit && api->on_exit)
        api->on_exit(game_exiting, NULL);
    else
        mkwmp_log("plugin: runtime without on_exit: the seat is freed by the server's timeout");
    g_set_up = decide_settings(api);
    if (g_native_capable) {
        // The mod's pages can change the setup in the game until it goes online (the runtime's overlay: a console has
        // no start screen). Online Play takes what they hold then: decided anew when it differs (online_decide).
        npln_engage_unconfigured(online_decide);
        npln_recheck_at_online(setup_changed);
    }
    if (g_set_up || !g_native_capable) return;
    // Nothing set up: the overrides go in dormant all the same, and the player's Online Play decides (online_decide).
    g_needs_setup = 0;
    g_undecided = 1;
    mkwmp_log("plugin: online play is not set up yet: it can be in the game (the Online tab); Online Play decides");
}

// ---- the GameChat camera (camera.c; plugin API 3, game 1.8.0): what it asks of the session
static uint64_t cam_self_account(void) {
    // npln.c's nsa_id: on Nextendo the session's account id, the one other players' games know this player by
    uint64_t account = mkwmp_config_nextendo() ? nextendo_account() : 0;
    if (account) return account;
    const char *name = mkwmp_config()->name;
    return name[0] ? friends_account_id(name) : 0x1122334455667788ull;   // FAKE_NSA_ID without a name
}
static const char *cam_self_name(void) {
    // on Nextendo the account's username, as GetNickname gives the game (npln.c ov_nickname)
    static char username[64];
    if (mkwmp_config_nextendo() && nextendo_username(username, sizeof username) && username[0]) return username;
    const char *name = mkwmp_config()->name;
    return name[0] ? name : g_api->size > offsetof(MkwPluginApi, profile_name) && g_api->profile_name ? g_api->profile_name : "";
}

static void use_camera(const MkwPluginApi *api, uint32_t api_version) {
    int v3 = api->size >= offsetof(MkwPluginApi, native_image_touch) + sizeof(void *);
    CameraHost h = {
        .api_version = api_version,
        .game_version = api->game_version,
        .native_image_create = v3 ? api->native_image_create : NULL,
        .native_image_touch = v3 ? api->native_image_touch : NULL,
        .setting_get = has_settings(api) ? api->setting_get : NULL,
        .mod_dir = api->mod_dir,
        .online = voice_is_online,
        .friends = friends_accounts,
        .muted = voice_is_muted,
        .self_account = cam_self_account,
        .self_name = cam_self_name,
        .account_of = friends_account_id,
    };
    // room mode (voice in a friend room only) is wanted also where the camera cannot work (an older runtime or game)
    ChatRoomHost room = {.self_account = cam_self_account, .friends = friends_accounts};
    chatroom_install(&room);
    roomnet_start();   // the friend room on the relay: room mode, its state, the camera's frames (nothing with the loopback)
    camera_install(&h);   // off: the reason is logged (camera_off_reason)
}

// ---- entry
// hacks.h: a refused online session is told where the launcher's toasts are drawn in the game (mkwmp.log has it anyway)
static void hacks_toast(const char *title, const char *body) {
    if (g_mode == MKWMP_MODE_NATIVE) {   // the runtime's own toasts (the registry's), not the launcher's card
        if (!ui_toast(MKW_UI_TONE_WARN, "hacks", title, body)) mkwmp_log("hacks: the mod's pages are closed: the refusal is in this log only");
        return;
    }
    if (!ingame_toast("warning", title, body)) mkwmp_log("hacks: no in-game toasts on this runtime now: the refusal is in this log only");
}

// Native mode: what keeps the game offline, on the Online tab's Status entry (hacks.h's report; 0: nothing does).
static void hacks_card(unsigned mask) {
    char text[400];
    mkwmp_online_hacks(hacks_refusal_text(mask, 1, text, sizeof text) ? text : NULL);
}

// npln.c: the player opened Online Play (the game's thread; never waits: the check is a job of the core's worker)
static void online_requested(void) { update_check_once(); }

// npln.c: the player picked Online Play (the game's thread; never waits): the toast "Playing as ...", or the overlay's
// Online tab while online play is not set up (ui/page_online.h)
static void online_click(int active) {
    // the runtime's menu (plugin API 4), which the Discord invitation opens over the game: a page a mod asks for while
    // the game has the screen is dropped (ui/page_community.c)
    if (g_mode == MKWMP_MODE_NATIVE && g_api->size >= offsetof(MkwPluginApi, menu_open) + sizeof(void *) && g_api->menu_open)
        mkwmp_community_set_menu_open(g_api->menu_open);
    const int nextendo = mkwmp_config_nextendo();
    char name[64] = "";
    if (nextendo) nextendo_username(name, sizeof name);   // the session's (or the linked account's) username
    if (!name[0]) snprintf(name, sizeof name, "%s", mkwmp_config()->name);   // the gamertag the seat signs in with
    mkwmp_online_play_clicked(active, name, nextendo);
}

// npln.c: the game went online for the first time in this run (the game's thread, at the Online Play that took). The
// install writes (it flushes mkwmp.log, trims mkwmp-crash.log): a thread of its own, never the game's.
static void crash_on(void *arg) {
    (void)arg;
    crash_install(NULL, 0);   // the runtime's fault handler comes after it: it only remembers what that one may repair
    mkwmp_log("plugin: online: crash records on (mkwmp-crash.log); offline play had none of the mod's handlers");
}
static void on_online(void) {
    if (!plat_thread_start(crash_on, NULL)) mkwmp_log("plugin: online: no thread for the crash records: they stay off");
    natwatch_start(g_mode == MKWMP_MODE_NATIVE, mkwmp_config_nextendo);   // issue #46: every mode logs, native mode says it
    // "Your PC can't keep up" in online races (plugin API 7's game clock; the runtime's toasts: native mode). Not in a
    // host that builds the mod in: its advice (mkw-recomp's graphics settings, other programs) is a PC's.
#ifndef MKWMP_BUILTIN
    if (g_mode == MKWMP_MODE_NATIVE) {
        if (g_api->size >= offsetof(MkwPluginApi, game_clock) + sizeof(void *) && g_api->game_clock)
            pacewatch_start(g_api->game_clock, npln_race_seen);
        else
            mkwmp_log("plugin: online: this mkw-recomp has no game clock (plugin API 7): the race speed is not watched");
        versionwatch_start(grpctrace_version_refused, g_api->game_version);   // issue #36
    }
#endif
}

static int refuse(const char **message, const char *reason) {
    static char kept[256];   // the runtime reads it after we return
    snprintf(kept, sizeof kept, "%s", reason);
    if (message) *message = kept;
    mkwmp_log("plugin: declined: %s", reason);
    return 1;
}

MKW_PLUGIN_EXPORT int mkw_plugin_init(const MkwPluginApi *api, uint32_t api_version, const char **message) {
    if (!api) return 1;
    // version 1's table ends with the overlay; version 2 adds the player, the language and the mod's settings
    if (api_version < 1 || api->size < offsetof(MkwPluginApi, language))
        return refuse(message, "MKWRecompMP needs a newer mkw-recomp (plugin API version 1)");

    plat_set_home(api->mod_dir);   // mkwmp.log, mkwmp.env, the voice library: the mod's folder
    probe_log_start();
    mkwmp_log("plugin: mkw-recomp %s, plugin API %u (table %u bytes), game %s, mod %s in %s",
              api->port_version ? api->port_version : "?", (unsigned)api_version, (unsigned)api->size,
              api->game_version ? api->game_version : "?", api->mod_name ? api->mod_name : "?",
              api->mod_dir ? api->mod_dir : "(none)");
    // MKWMP runs on mkw-recomp MKWMP_RECOMP_MIN and every later release (see recomp_supported). An older one is
    // refused; a developer's build of one may still be wanted: MKWMP_DEV_RECOMP=1 accepts it.
    int recomp = recomp_supported(api->port_version);
    if (recomp < 0) {
        mkwmp_log("plugin: mkw-recomp \"%s\" has no version number: accepted, its plugin API tables decide",
                  api->port_version ? api->port_version : "");
    } else if (!recomp) {
        char dev[8];
        if (plat_getenv("MKWMP_DEV_RECOMP", dev, sizeof dev) && !strcmp(dev, "1")) {
            mkwmp_log("plugin: mkw-recomp %s is older than %s: accepted as a development build (MKWMP_DEV_RECOMP=1)",
                      api->port_version, MKWMP_RECOMP_MIN);
        } else {
            char reason[160];
            snprintf(reason, sizeof reason, "MKWRecompMP needs mkw-recomp %s or newer (this is %s): update mkw-recomp",
                     MKWMP_RECOMP_MIN, api->port_version);
            return refuse(message, reason);
        }
    } else {
        unsigned v[3], tested[3];
        if (recomp_parse(api->port_version, v) && recomp_parse(MKWMP_RECOMP_TESTED, tested) && recomp_cmp(v, tested) > 0)
            mkwmp_log("plugin: mkw-recomp %s is newer than %s, the last one this mod was checked on: its plugin API "
                      "tables and the game build's guards decide what runs", api->port_version, MKWMP_RECOMP_TESTED);
    }
    // The game versions the mod has addresses for (gameaddrs.c, the guest hooks). Any other is refused: the hooks by
    // address would land in moved code. A runtime too old to say (NULL) is left to game_build()'s check.
    if (api->game_version && !game_version_supported(api->game_version)) {
        char reason[160];
        snprintf(reason, sizeof reason,
                 "MKWRecompMP does not support MKW %s yet: play version 1.9.0 or 1.8.0 to play online",
                 api->game_version);
        return refuse(message, reason);
    }
    // Crash records (crash.h): <game folder>\mkwmp-crash.log and a minidump, for a report. Installed when the game first
    // goes online, not here: offline play has none of the mod's handlers in the way of the game's faults (the runtime's
    // own reporter, logs/mkw.log, covers it). The breadcrumbs below are kept from the start for that record.
    npln_on_active(on_online);
    crumb_state("loader", "mod");
    crumb_state("recomp", "%s (plugin API %u)", api->port_version ? api->port_version : "?", (unsigned)api_version);
    crumb_state("game", "%s", api->game_version ? api->game_version : "?");
    nextendo_set_game_version(api->game_version);   // the Nextendo token's tv: each game version plays with its own
    winepad_start();   // under Wine only, before the runtime's input starts SDL's gamepads (at its first poll)

    const char *missing = !api->override_symbol ? "override_symbol" : !api->guest_symbol ? "guest_symbol"
                        : !api->log ? "log" : !api->call ? "call" : !api->cfg_get ? "cfg_get"
                        : !api->core_away ? "core_away" : !api->core_back ? "core_back"
                        : !api->guest_modules ? "guest_modules" : !api->on_game_loaded ? "on_game_loaded" : NULL;
    if (missing) {
        char reason[128];
        snprintf(reason, sizeof reason, "MKWRecompMP: this mkw-recomp's plugin API has no %s; online play is off", missing);
        return refuse(message, reason);
    }
    g_api = api;

    // ---- required
    g_rt.override = pl_override;
    g_rt.guest_modules = api->guest_modules;   // 0 until the loader binds the game: overrides only during init
    g_rt.guest_symbol = api->guest_symbol;
    g_rt.log = api->log;
    g_rt.call = pl_call;
    g_rt.cfg_get = api->cfg_get;
    // ---- optional
    g_rt.core_away = api->core_away;
    g_rt.core_back = api->core_back;
    g_rt.stock = api->stock ? pl_stock : NULL;
    if (api->stock) {   // the fs overrides log, then call these (call-original through the stock handler)
        g_rt.fs_open_file = pl_stock(kFsOpenFile);
        g_rt.fs_entry_type = pl_stock(kFsEntryType);
        g_rt.fs_read_file = pl_stock(kFsReadFile);
        g_rt.fs_file_size = pl_stock(kFsFileSize);
        g_rt.fs_close_file = pl_stock(kFsCloseFile);
    }
    g_rt.game_code_loaded = api->guest_modules;   // the game's code is loaded with its modules
    g_rt.guest_thread = pl_guest_thread;
    // host_fn_at and dispatch_hook stay NULL: v1 hooks indirect calls per address
    g_rt.override_address = api->override_address ? pl_override_address : NULL;
    g_rt.call_original = api->call_original ? pl_call_original : NULL;

    api->on_game_loaded(on_game_loaded, NULL);
    // api->notice is not used: the mod's status (connected, in line, friends online) is mkwmp.log's and the launcher's,
    // never a toast over the game (notify.c keeps it in the log only)

    use_settings(api);
    // the player's switch of the real-time cheat checks (Options > Anti-cheat; on unless turned off)
    if (has_settings(api)) {
        char ac[8] = "";
        int on = !api->setting_get(MKWMP_ANTICHEAT_SETTING, ac, sizeof ac) || mkwmp_anticheat_setting_on(ac);
        ac_set_enabled(on);
        if (!on) mkwmp_log("anticheat: real-time checks off in the mod's settings (Options > Anti-cheat)");
    }

    // Options > Support > Debug Mode: the mod's detailed trace for this run, as the launcher started the game with it
    // (MKWMP_TRACE_EDGES=1; read by what probe_register installs, so set before it)
    if (has_settings(api)) {
        char dbg[8] = "";
        if (api->setting_get(MKWMP_DEBUG_SETTING, dbg, sizeof dbg) && mkwmp_debug_setting_on(dbg)) {
            plat_setenv("MKWMP_TRACE_EDGES", "1");
            mkwmp_log("plugin: Debug Mode is on (Mods > MKWRecompMP > Options > Support): the mod's detailed trace, slower, larger logs");
        }
    }
#ifndef MKWMP_BUILTIN
    // Options > Support > Performance log: this run's slow-frame dumps only (each run names them by frame)
    mkwmp_support_runtime();
    if (perflog_state(NULL) == 1) {
        perflog_fresh(NULL);
        mkwmp_log("plugin: Performance log is on (mkw.ini): frame timings in logs/mkw.log, slow frames in logs/perf");
    }
#endif

    log_line("runtime resolved from the plugin API");
    int n = probe_register();
    if (n < 0) return refuse(message, "MKWRecompMP does not fit this mkw-recomp (see mods/<mod>/mkwmp.log); online play is off");
    g_active = n > 0;
    // The mode: after the last refusal (none above leaves a UI to take back), before what depends on it. A launcher is
    // in charge when mkwmp.toml still names one here: use_settings forgot one that does not answer (on plugin API 1 it
    // cannot tell, and such a runtime has no extension either).
    const MkwUiApi *ui = NULL;
    mkwmp_ui_set_plugin_api(api_version);   // Options > About says it
    mkwmp_page_anticheat_on_change(ac_set_enabled);   // the switch takes effect at once in the game
    g_mode = mkwmp_mode_game(mkwmp_config()->launcher_port != 0, api, &ui);
    if (g_mode == MKWMP_MODE_NATIVE && !mkwmp_ui_start(ui, MKWMP_VERSION)) {
        mkwmp_log("plugin: the runtime's \"ui\" extension did not take the mod's pages: direct mode");
        g_mode = MKWMP_MODE_DIRECT;
    }
    mkwmp_log("plugin: mode %s%s", mkwmp_mode_name(g_mode),
              g_mode == MKWMP_MODE_NATIVE ? " (the runtime draws the mod's pages: \"ui\" extension)"
              : g_mode == MKWMP_MODE_LAUNCHER ? " (the MKWMP launcher is in charge)" : " (no launcher, no \"ui\" extension)");
    if (g_mode == MKWMP_MODE_NATIVE) {
        // The runtime's own overlay is the in-game menu and shows the mod's tab and toasts: no launcher window over the
        // game, no overlay host, none of the mod's own drawing, and mkw-recomp's menu keys stay its own (no
        // menu_redirect). The seat and the friends list are the mod's pages' to show.
        mkwmp_log("overlay: off in native mode: the runtime's overlay shows the mod's Online tab and its toasts");
        seatd_on_seat(mkwmp_online_seat);
        seatd_on_join(update_online_gate);   // a required update holds online play only (online/update.h, decision D6)
        // the first Online Play of the run: one check for a newer mod on the core's worker, a toast when there is one
        npln_on_online_requested(online_requested);
        // every Online Play: "Playing as ..." once online, or the overlay's Online tab while online play is not set up
        npln_on_online_click(online_click);
        if (api->size >= offsetof(MkwPluginApi, quit) + sizeof api->quit && api->quit)
            update_set_quit(api->quit);   // "Update and restart": the game ends itself, then the updater swaps
        if (!mkwmp_config_nextendo()) friends_set_source(friendsvc_local_request);   // the service's list, not a second sign-in
        // the lobby's members and the cheat checks' flags stay in the process: Current Lobby, Previous Races (ui/page_lobby.h)
        roster_set_sink(mkwmp_lobby_roster);
        ac_set_sink(mkwmp_lobby_flag);
    } else {
        seatd_watch_friends();   // direct mode: seatd's own watcher (nothing unless seatd was started)
        // Guide / Select+Start / Select held bring the launcher over the game (overlay.h); the launcher's toasts and, on
        // plugin API 5, its overlay page are drawn in the game's own frames (ingame.h)
        overlay_install(api);
    }
    swkbd_install();   // the game's codes (Room ID) on the overlay's keyboard: letters for Nextendo's (swkbdhook.h)
    // plugin API 6: mkw-recomp's in-game menu never opens; its keys open the overlay
    if (g_mode != MKWMP_MODE_NATIVE) overlay_menu_redirect(api, 1);
    // no online play with mkw-recomp's cheating hacks: its settings on every runtime, its hacks_lock on plugin API 6 (by the
    // table's size)
    {
        const int has_lock = api->size >= offsetof(MkwPluginApi, hacks_lock) + sizeof api->hacks_lock && api->hacks_lock;
        hacks_set_runtime(has_lock ? api->hacks_lock : NULL, hacks_toast);
        mkwmp_log("hacks: online play is refused while Turbo, Freeze keys, a seed, an input script or another logic rate is on%s",
                  has_lock ? " (plugin API 6: the runtime neutralises the live ones while online)" : "");
        if (g_mode == MKWMP_MODE_NATIVE) {   // said before the player tries: the card, and where to turn them off
            hacks_set_native(1, hacks_card);
            hacks_card(hacks_preview());
        }
    }
    if (g_active && mkwmp_config_nextendo()) {
        // Nextendo Network has no MKWMP relay: no friend room, no camera, no voice (NEXTENDO_API.md section 5)
        mkwmp_log("camera: off: not available on Nextendo Network");
        camera_set_off_reason("not available on Nextendo Network");
        nnssl_register();   // ghost data: the game's HTTPS transfers of document attachments (nnssl.h)
    } else if (g_active) {
        use_camera(api, api_version);   // the GameChat camera: 1.8.0 on plugin API 3, else off (logged)
        g_camera = 1;
        // Online Play may still decide on Nextendo (nothing set up yet, or the network switched in the mod's pages):
        // Nextendo's ghost transfers too, which only go in before the game loads; online_decide turns the camera off
        // if it is Nextendo. MKWMP servers issue no attachment links: the overrides stay unused there.
        if (g_undecided || g_native_capable) nnssl_register();
    }
    else {
        mkwmp_log("camera: off: online play is not set up");
        camera_set_off_reason("online play is not set up (sign in with the MKWMP launcher)");
    }
    return 0;
}

// ---- the second export (mkw_ui.h): the runtime's "ui" extension, in both processes
// The start screen (ui->host MKW_UI_HOST_LAUNCHER) loads the library for this alone: mkw_plugin_init is not called,
// there is no MkwPluginApi and no game, so nothing here reaches g_api, g_rt or a hook, and the session log stays the
// game's (the start screen's process outlives it on Windows): what happens is in the runtime's launcher.log. In the
// game it is called after mkw_plugin_init returned 0, with the table extension("ui", 1) gave: the mode is chosen by
// then, and in native mode the UI already runs on that table.
// Returns 0 also when the mod registers nothing (launcher mode): declining would tell the player something is wrong.
MKW_PLUGIN_EXPORT int mkw_ui_init(const MkwUiApi *ui, uint32_t ui_version, const char **message) {
    static const char too_old[] = "MKWRecompMP needs a newer mkw-recomp for its pages (\"ui\" extension version 1)";
    static const char no_start[] = "MKWRecompMP could not start its pages (see the log)";
    if (!ui || ui_version < MKW_UI_VERSION || !mkwmp_ui_table_ok(ui)) {
        if (message) *message = too_old;
        return 1;
    }
    if (ui->host == MKW_UI_HOST_GAME) {
        if (g_mode != MKWMP_MODE_NATIVE || mkwmp_ui_running()) return 0;   // not ours to show, or shown already
        if (mkwmp_ui_start(ui, MKWMP_VERSION)) return 0;                   // closed since (never today): again
        if (message) *message = no_start;
        return 1;
    }
    if (g_mode == MKWMP_MODE_NONE) {   // once per start screen; a mod turned off and on again keeps its mode
        plat_set_home(ui->mod_dir);    // mkwmp.toml: the mod's folder, else the game's (config.c)
        g_mode = mkwmp_mode_start_screen(mkwmp_config()->launcher_port && launcher_alive(), ui);
        ui->log(ui->ctx, "start screen: mode %s%s", mkwmp_mode_name(g_mode),
                g_mode == MKWMP_MODE_LAUNCHER ? " (the MKWMP launcher runs: it shows online play, the mod registers nothing)" : "");
    }
    if (g_mode != MKWMP_MODE_NATIVE || mkwmp_ui_start(ui, MKWMP_VERSION)) return 0;
    if (message) *message = no_start;
    return 1;
}
