#!/usr/bin/env python3
"""Build the probe as a native mkw-recomp plugin (src/mkw_plugin.h: mkw-recomp's plugin API version 1) with zig cc.

    python build_plugin.py [--zig PATH] [--version X.Y.Z] [--target linux|windows|all] [--test] [--test-ingame] [--test-ui] [--package]

Produces build/plugin/linux/mkwmp.so (x86_64-linux-gnu) and build/plugin/windows/mkwmp.dll (x86_64-windows-gnu, a
plain DLL, not the winmm.dll proxy): the core sources of build.py (minus the winmm loader and the COFF backend, as
build_linux.py), the plat files of the target (with its HTTP: WinHTTP, or libcurl loaded at run
time; and its TLS client for the game's ghost transfers: Schannel, or OpenSSL loaded at run time), the plugin's seat client (seatapi.c, seatd.c), the GameChat camera (camera.c, camcodec.c, camlib.c; plugin
API 3), the chat room on the relay (roomnet.c), the overlay trigger (overlay.c) and src/backend_plugin.c. No options page or
settings tab: the MKWMP launcher sets everything. Both export only mkw_plugin_init and mkw_ui_init (Linux: a version script, linked with --no-undefined). --test also builds tests/test_plugin.c and runs
it against the Linux .so (on a Linux host): a fake MkwPluginApi, no runtime needed. Runs in CI
(.github/workflows/probe-linux.yml).

The native UI (docs/native-ui/PHASE3-MOD-ONLINE.md): on a mkw-recomp with the "ui" extension (src/mkw_ui.h) and no
MKWMP launcher running, the mod registers its pages, tab and home items with the runtime, which draws them
(src/ui/), over an online core that needs no plugin API (src/online/): the start screen's process loads the library
for mkw_ui_init alone. --test-ui builds tests/test_ui_core.c for the host (Windows or Linux) with those sources and a
fake extension (tests/fake_ui.c) and runs it, then again against the host's plugin library (built first when this run
does not build it anyway): its mkw_ui_init with no MkwPluginApi. --test runs it too, on Linux.
src/mkw_plugin.h and src/mkw_ui.h are the fork's, copied by vendor_headers.py.

The in-game overlay (src/ingame.h, src/ingame/: the launcher's toasts and its overlay page drawn in the game's frames)
is C++: its sources and the vendored Dear ImGui 1.91.8 (third_party/imgui, as Infinity's overlay vendors it) are
compiled to objects with zig c++ (C++20, no exceptions, no RTTI; ours with -Wall -Wextra -Werror, ImGui's without
-Werror) and linked into the same library with zig's own libc++, statically (-lc++), so the mod still needs no runtime
library of its own. Nunito is embedded from third_party/fonts by src/ingame/fonts.c (C23 #embed). --test-ingame builds
tests/test_ingame.cpp for the host (Windows or Linux) and runs it: a fake plugin API 5 and a stub launcher, no game.

--package lays the mod out as mkw-recomp's Mods page imports it (and as `mkw --play --mod mkwmp` loads it from
<game>/mods/), with whatever was built, and zips it:

    build/plugin/mod/mkwmp/mod.json
    build/plugin/mod/mkwmp/i18n/<lang>.json              (the mod's texts, which the runtime reads: i18n/*.json but map.json)
    build/plugin/mod/mkwmp/CHANGELOG.md                  (the repository's, for Options > What's New)
    build/plugin/mod/mkwmp/plugin/mkwmp.dll, mkwmp.so    (only libraries with mkw_plugin_init go in plugin/: the
                                                         runtime loads every one there)
    build/plugin/mod/mkwmp/mkwmp-voice.dll, libmkwmp-voice.so   (when native/voice built them; the probe's home is
                                                         the mod folder, so it loads them from there)
    build/plugin/mod/mkwmp/mkwmp-camera.dll, libmkwmp-camera.so (when native/camera built them: the webcam capture)
    build/plugin/mkwmp-mod.zip
"""
import argparse
import pathlib
import platform
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.dont_write_bytecode = True   # importing build.py must not leave __pycache__ in the tree
sys.path.insert(0, str(HERE))
from build import CORE_FLAGS, MODCORE, SOURCES, source  # noqa: E402  (new core files are picked up from the Windows build's list)
from build_linux import WINDOWS_ONLY, POSIX  # noqa: E402

SRC = HERE / "src"
OUT = HERE / "build" / "plugin"
BACKEND = "backend_plugin.c"
# the plugin's own parts: its seat client (no launcher running), the camera, the friend room, the overlay trigger
PLUGIN_ONLY = ["seatapi.c", "seatd.c", "camera.c", "camcodec.c", "camlib.c", "chatroom.c", "roomnet.c", "overlay.c"]
# ghost data: the console's TLS service for the game's HTTP client (nnssl.c) and the log of its transfers (ghost.c)
PLUGIN_ONLY = PLUGIN_ONLY + ["nnssl.c", "ghost.c"]
WIN_PLAT = ["plat_win.c", "plat_net_win.c", "plat_http_win.c", "plat_tls_win.c", "plat_tls_name.c"]
POSIX_HTTP = ["plat_http_posix.c", "plat_tls_posix.c"]
# the two exports: the plugin API's entry, and the "ui" extension's (mkw_ui.h; the start screen looks for its name in
# the file before it loads the library)
VERSION_SCRIPT = "{ global: mkw_plugin_init; mkw_ui_init; local: *; };\n"
# the native UI: the online core (no plugin API in it) and the registrations through the "ui" extension
NATIVE_UI = ["online/core.c", "ui/ui.c", "ui/pages.c"]
# M1, the account: register, use a PIN, restore, delete, per-server PINs (online/account.c) and Options > Profile
NATIVE_UI = NATIVE_UI + ["online/account.c", "ui/page_profile.c"]
# M2, the servers: the beholder's list, ping median, ranking, hidden list (online/servers.c) and Options > Servers
NATIVE_UI = NATIVE_UI + ["online/servers.c", "ui/page_servers.c"]
# what those sources call outside themselves, for the host tests that link them alone (the library has all of it):
# the seat client and the target's HTTP
NATIVE_UI_NEEDS = ["seatapi.c"]
NATIVE_UI_NEEDS_WIN = ["plat_win.c", "plat_http_win.c"]
NATIVE_UI_NEEDS_POSIX = ["plat_posix.c", "plat_http_posix.c"]
NATIVE_UI_LIBS_WIN = ["-lwinhttp"]
NATIVE_UI_LIBS_POSIX = ["-lpthread", "-ldl"]
# M8, the account on the other network the game can play on: the sign-in in the browser, its tokens and the protected
# file of the refresh token (online/nextendo_auth.c), SHA-256 / base64url / PKCE (online/nx_crypto.c), a JSON reader
# (online/nx_json.c), friends and presence (online/nx_friends.c), profile pictures (online/nx_avatars.c), Options >
# Nextendo and the page "blocked" (ui/page_nextendo.c). They call sockets (the browser's answer on 127.0.0.1) and
# plat.h's secrets, random bytes and browser (plat_secret_*.c: the data protection API on Windows, crypt32).
NATIVE_UI = NATIVE_UI + ["online/nx_crypto.c", "online/nx_json.c", "online/nextendo_auth.c", "online/nx_friends.c",
                         "online/nx_avatars.c", "ui/page_nextendo.c", "ui/avatar_pic.c", "ui/stbi.c",
                         "ui/qrcodegen.c"]   # the sign-in's address as a QR code, for a phone (vendored, MIT)
NATIVE_UI_NEEDS_WIN = NATIVE_UI_NEEDS_WIN + ["plat_net_win.c", "plat_secret_win.c"]
NATIVE_UI_NEEDS_POSIX = NATIVE_UI_NEEDS_POSIX + ["plat_net_posix.c", "plat_secret_posix.c"]
NATIVE_UI_LIBS_WIN = NATIVE_UI_LIBS_WIN + ["-lws2_32", "-lcrypt32"]
# M4, friends on MKWMP servers: the presence and the long poll (online/friendsvc.c), the notifications' rules
# (online/friendwatch.c), the page "friends" for both networks with its home items and Options > Notifications
# (ui/page_friends.c). M5, the page "online" behind the overlay's tab: status, seat and queue, the hacks card
# (ui/page_online.c).
NATIVE_UI = NATIVE_UI + ["online/friendwatch.c", "online/friendsvc.c", "ui/page_friends.c", "ui/page_online.c"]
# M6, the lobby, the saved races and reports: the current lobby in memory (online/lobby.c), Previous Races, the last 5
# for 48 hours in races/races.json (online/races.c), Report Abuse (online/report.c), and their pages: Online > Current
# Lobby and "player" (ui/page_lobby.c, which rosterhook.c and achook.c feed in native mode), Online > Previous Races
# and "race" (ui/page_races.c), "report" (ui/page_report.c)
NATIVE_UI = NATIVE_UI + ["online/lobby.c", "online/races.c", "online/report.c", "ui/page_lobby.c", "ui/page_races.c",
                         "ui/page_report.c"]
# M7, voice and camera: the voice library's device lists, tests, room and mutes (online/voicedev.c), Options > Voice &
# Camera and Online > Voice (ui/page_voice.c), the camera test page (ui/page_camera_test.c) and the canvases' shared
# rectangles (ui/canvas.c). They call the camera library's loader (camlib.c), the log and the name hash.
NATIVE_UI = NATIVE_UI + ["online/voicedev.c", "ui/canvas.c", "ui/page_voice.c", "ui/page_camera_test.c"]
NATIVE_UI_NEEDS = NATIVE_UI_NEEDS + ["camlib.c", "log.c", "uuid5.c"]
# M3, welcome and privacy: the first-run page (network, server, gamertag with its PIN shown once, consent or the
# Nextendo sign-in), the home card while online play is not set up (ui/page_welcome.c), the privacy policy of the
# server and the consent (ui/page_privacy.c)
NATIVE_UI = NATIVE_UI + ["ui/page_privacy.c", "ui/page_welcome.c"]
# M11, updates: the release list and the hand-over to the mod's updater (online/update.c), Options > About with the
# update card (ui/page_about.c), and the version order both share with the updater (updater/upd_semver.c)
NATIVE_UI = NATIVE_UI + ["online/update.c", "ui/page_about.c", "updater/upd_semver.c"]
# Options > Anti-cheat: the switch of the real-time cheat checks (ui/page_anticheat.c; achook.c reads it)
NATIVE_UI = NATIVE_UI + ["ui/page_anticheat.c"]
# Options > What's New: CHANGELOG.md (put in the mod's folder by --package), a card per release (ui/page_whatsnew.c)
NATIVE_UI = NATIVE_UI + ["ui/page_whatsnew.c"]
# the Discord invitation, once per player from the overlay's tab Online, with the banner from assets/ (ui/page_community.c)
NATIVE_UI = NATIVE_UI + ["ui/page_community.c"]
ASSETS = HERE / "assets"
# Options > Support: Found a Bug? (the logs as a zip: online/bugreport.c, zipw.c), Debug Mode, Performance log
# (mkw.ini lines); plat_files_*.c: the Desktop, folders, a file shown in its folder
NATIVE_UI = NATIVE_UI + ["ui/page_support.c", "online/bugreport.c", "zipw.c"]
NATIVE_UI_NEEDS_WIN = NATIVE_UI_NEEDS_WIN + ["plat_files_win.c"]
NATIVE_UI_NEEDS_POSIX = NATIVE_UI_NEEDS_POSIX + ["plat_files_posix.c"]
WIN_PLAT = WIN_PLAT + ["plat_files_win.c"]
# "Your PC can't keep up": the game clock (plugin API 7) watched in online races (pace.c the measure, ui/pacewatch.c
# the thread and the toast)
NATIVE_UI = NATIVE_UI + ["pace.c", "ui/pacewatch.c", "ui/versionwatch.c"]
# "No answer to the network check": one log line per NAT check, a toast when it got no reply (natcheck.c, in the core,
# counts on the game's threads; ui/natwatch.c is the thread that reports)
NATIVE_UI = NATIVE_UI + ["ui/natwatch.c"]
NATIVE_UI_NEEDS = NATIVE_UI_NEEDS + ["natcheck.c"]
POSIX_HTTP = POSIX_HTTP + ["plat_files_posix.c"]
# M9, the texts in the menu language: ui/strings.c asks the runtime, which reads the mod's catalogs (i18n/<lang>.json,
# written by tools/i18n/mod_catalog.py, copied into the mod's folder by --package). No translation is compiled in.
STRINGS = ["ui/strings.c"]
I18N = HERE / "i18n"
NATIVE_UI = NATIVE_UI + STRINGS
# the updater itself, a program of its own in the mod's folder (src/updater/): mkwmp-updater.exe on Windows from these,
# mkwmp-updater.sh on Linux as it is
UPDATER = ["updater/updater.c", "updater/upd_crypto.c", "updater/upd_zip.c", "updater/upd_semver.c"]
UPDATER_SH = SRC / "updater" / "mkwmp-updater.sh"
WIN_PLAT = WIN_PLAT + ["plat_secret_win.c"]
POSIX_HTTP = POSIX_HTTP + ["plat_secret_posix.c"]
# the controller under Wine / Proton (XInput asked at load; a no-op elsewhere, so in both builds)
PLUGIN_ONLY = PLUGIN_ONLY + ["winepad.c"]
# the game's codes (Room ID) on the overlay's keyboard: nn::swkbd::ShowKeyboard (swkbdhook.c)
PLUGIN_ONLY = PLUGIN_ONLY + ["swkbdhook.c"]
PLUGIN_ONLY = PLUGIN_ONLY + NATIVE_UI
# the in-game overlay (src/ingame.h): its C part (the embedded fonts), its C++ parts, and the mod's own Dear ImGui
INGAME = SRC / "ingame"
IMGUI = HERE / "third_party" / "imgui"
INGAME_C = ["ingame/fonts.c"]
INGAME_CPP = ["core.cpp", "kit.cpp", "page.cpp", "toasts_exact.cpp", "toasts_basic.cpp"]
IMGUI_CPP = ["imgui.cpp", "imgui_draw.cpp", "imgui_tables.cpp", "imgui_widgets.cpp"]
CXX = ["-std=c++20", "-O2", "-fno-exceptions", "-fno-rtti", "-fvisibility=hidden",
       '-DIMGUI_USER_CONFIG="imconfig_mkwmp.h"', f"-I{INGAME}", f"-I{IMGUI}"]
WARN = ["-Wall", "-Wextra", "-Werror"]
EMBED = "-Wno-c23-extensions"   # fonts.c: #embed, in every C mode of zig's clang


def run(cmd, env=None):
    print("+", " ".join(cmd), flush=True)
    r = subprocess.run(cmd, env=env)
    if r.returncode != 0:
        sys.exit(r.returncode)


def test_env(folder, **more):
    """The environment of a test of the mod: no proxy for the loopback, and MKWMP_DATA_DIR in `folder` (a temporary
    one), so nothing a test starts (the other network's service, the saved races) reads or writes the user's own data
    folder (%LOCALAPPDATA%\\mkwmp, ~/.local/share/mkwmp)."""
    import os
    return dict(os.environ, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1",
                MKWMP_DATA_DIR=str(pathlib.Path(folder) / "env-data"), **more)


def ingame_objects(zig, target, out_dir):
    """The in-game overlay's C++ as objects for `target`, compiled side by side (zig caches each)."""
    from concurrent.futures import ThreadPoolExecutor
    obj = out_dir / "obj"
    obj.mkdir(parents=True, exist_ok=True)
    pic = ["-fPIC"] if "linux" in target else []
    jobs = []
    for folder, names, warn in ((IMGUI, IMGUI_CPP, []), (INGAME, INGAME_CPP, WARN)):
        for name in names:
            out = obj / (pathlib.Path(name).stem + ".o")
            jobs.append((out, [zig, "c++", "-target", target, "-c"] + CXX + pic + warn + ["-o", str(out), str(folder / name)]))

    def compile_one(job):
        print("+", " ".join(job[1]), flush=True)
        return subprocess.run(job[1]).returncode

    with ThreadPoolExecutor(max_workers=4) as pool:
        codes = list(pool.map(compile_one, jobs))
    if any(codes):
        sys.exit(next(c for c in codes if c))
    return [str(out) for out, _ in jobs]


def core():
    missing = WINDOWS_ONLY - set(SOURCES)
    if missing:
        sys.exit(f"build_plugin.py: WINDOWS_ONLY names files build.py no longer has: {sorted(missing)}")
    return [s for s in SOURCES if s not in WINDOWS_ONLY]


def build_linux(zig, version):
    out_dir = OUT / "linux"
    out_dir.mkdir(parents=True, exist_ok=True)
    script = out_dir / "mkwmp.map"
    script.write_text(VERSION_SCRIPT)
    out = out_dir / "mkwmp.so"
    objects = ingame_objects(zig, "x86_64-linux-gnu", out_dir)
    run([zig, "cc", "-target", "x86_64-linux-gnu", "-shared", "-fPIC", "-fvisibility=hidden", "-O2",
         "-Wall", "-Wextra", "-Werror", EMBED, *CORE_FLAGS, f'-DMKWMP_VERSION="{version}"',
         "-Wl,--no-undefined", "-Wl,--strip-debug", f"-Wl,--version-script={script}", "-o", str(out)]
        + [source(s) for s in core() + POSIX + POSIX_HTTP + PLUGIN_ONLY + INGAME_C + [BACKEND]] + objects
        + ["-lc++", "-lpthread", "-ldl"])
    print("built", out, out.stat().st_size, "bytes", flush=True)
    return out


def build_windows(zig, version):
    out_dir = OUT / "windows"
    out_dir.mkdir(parents=True, exist_ok=True)
    out = out_dir / "mkwmp.dll"
    objects = ingame_objects(zig, "x86_64-windows-gnu", out_dir)
    # only __declspec(dllexport) symbols are exported (mkw_plugin_init, mkw_ui_init), no import library is needed
    run([zig, "cc", "-target", "x86_64-windows-gnu", "-shared", "-O2",
         "-Wall", "-Wextra", "-Werror", EMBED, *CORE_FLAGS, f'-DMKWMP_VERSION="{version}"', "-o", str(out)]
        + [source(s) for s in core() + WIN_PLAT + PLUGIN_ONLY + INGAME_C + [BACKEND]] + objects
        + ["-lc++", "-lws2_32", "-lwinhttp", "-lsecur32", "-lcrypt32"])
    print("built", out, out.stat().st_size, "bytes", flush=True)
    return out


def test_ingame(zig):
    """tests/test_ingame.cpp for the host: the in-game overlay against a fake plugin API 5 and a stub launcher."""
    windows = platform.system() == "Windows"
    if not windows and (platform.system() != "Linux" or platform.machine() not in ("x86_64", "AMD64")):
        sys.exit("build_plugin.py --test-ingame: needs a Windows or an x86_64 Linux host")
    target = "x86_64-windows-gnu" if windows else "x86_64-linux-gnu"
    out_dir = OUT / "test-ingame"
    objects = ingame_objects(zig, target, out_dir)
    test_obj = out_dir / "obj" / "test_ingame.o"
    run([zig, "c++", "-target", target, "-c"] + CXX + WARN + ["-o", str(test_obj), str(HERE / "tests" / "test_ingame.cpp")])
    exe = out_dir / ("test_ingame.exe" if windows else "test_ingame")
    run([zig, "cc", "-target", target, "-O1", EMBED, "-o", str(exe), source(INGAME_C[0]), str(test_obj)] + objects
        + ["-lc++"] + ([] if windows else ["-lpthread"]))
    run([str(exe), str(HERE / "tests" / "data")])


def test_ui(zig, lib):
    """tests/test_ui_core.c for the host: mode choice, online core and registrations against the fake "ui" extension,
    then the plugin library's own mkw_ui_init (lib: the host's mkwmp.dll / mkwmp.so)."""
    import tempfile
    windows = platform.system() == "Windows"
    if not windows and (platform.system() != "Linux" or platform.machine() not in ("x86_64", "AMD64")):
        sys.exit("build_plugin.py --test-ui: needs a Windows or an x86_64 Linux host")
    target = "x86_64-windows-gnu" if windows else "x86_64-linux-gnu"
    out_dir = OUT / "test-ui"
    out_dir.mkdir(parents=True, exist_ok=True)
    exe = out_dir / ("test_ui_core.exe" if windows else "test_ui_core")
    # the sources alone, with the plat files they call: they must need nothing else of the mod (no plugin API, no log)
    run([zig, "cc", "-target", target, "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(exe),
         str(HERE / "tests" / "test_ui_core.c"), str(HERE / "tests" / "fake_ui.c")]
        + [source(s) for s in NATIVE_UI + NATIVE_UI_NEEDS + (NATIVE_UI_NEEDS_WIN if windows else NATIVE_UI_NEEDS_POSIX)]
        + (NATIVE_UI_LIBS_WIN if windows else NATIVE_UI_LIBS_POSIX))
    with tempfile.TemporaryDirectory() as tmp:
        mod_dir = pathlib.Path(tmp) / "mod"
        mod_dir.mkdir()
        run([str(exe), str(lib), str(mod_dir)], env=test_env(tmp))
    test_account(zig, windows, target, out_dir)
    test_servers(zig, windows, target, out_dir)
    test_nx_account(zig, windows, target, out_dir)
    test_friends_online(zig, windows, target, out_dir)
    test_voice_page(zig, windows, target, out_dir)
    test_welcome(zig, windows, target, out_dir)
    test_strings(zig, windows, target, out_dir)


def test_strings(zig, windows, target, out_dir):
    """tests/test_strings.c for the host (M9): the mod's keys through the runtime's catalogs for mods (the fake "ui"
    extension reads native/probe/i18n as the runtime reads mods/mkwmp/i18n): the chain of languages, formats, texts
    that do not fit, the page table copies, real pages and titles in English, pt-BR and ja, and a runtime from before
    the catalogs (English). Also tools/i18n/mod_catalog.py --check (the catalogs are complete and not stale) and
    tests/test_i18n.py (their rules)."""
    import tempfile
    exe = out_dir / ("test_strings.exe" if windows else "test_strings")
    run([sys.executable, "-I", str(HERE.parent.parent / "tools" / "i18n" / "mod_catalog.py"), "--check"])
    run([sys.executable, "-I", str(HERE / "tests" / "test_i18n.py")])
    run([zig, "cc", "-target", target, "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(exe),
         str(HERE / "tests" / "test_strings.c"), str(HERE / "tests" / "fake_ui.c")]
        + [source(s) for s in NATIVE_UI + NATIVE_UI_NEEDS + (NATIVE_UI_NEEDS_WIN if windows else NATIVE_UI_NEEDS_POSIX)]
        + (NATIVE_UI_LIBS_WIN if windows else NATIVE_UI_LIBS_POSIX))
    with tempfile.TemporaryDirectory() as tmp:
        bad = pathlib.Path(tmp) / "catalogs"
        bad.mkdir()
        run([str(exe), str(I18N), str(bad)], env=test_env(tmp))


def test_welcome(zig, windows, target, out_dir):
    """tests/test_welcome.c for the host (M3): the welcome page, the privacy page and the home card
    (ui/page_welcome.c, ui/page_privacy.c) against the fake "ui" extension, a fake seat server (tests/fake_seat.py) and
    a fake Nextendo provider (tests/fake_nextendo.py), both on 127.0.0.1: never a real one. Every file is under a
    temporary folder."""
    import os
    import tempfile
    import time
    exe = out_dir / ("test_welcome.exe" if windows else "test_welcome")
    run([zig, "cc", "-target", target, "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(exe),
         str(HERE / "tests" / "test_welcome.c"), str(HERE / "tests" / "fake_ui.c")]
        + [source(s) for s in NATIVE_UI + NATIVE_UI_NEEDS + (NATIVE_UI_NEEDS_WIN if windows else NATIVE_UI_NEEDS_POSIX)]
        + (NATIVE_UI_LIBS_WIN if windows else NATIVE_UI_LIBS_POSIX))
    with tempfile.TemporaryDirectory() as tmp:
        ports = []
        fakes = []
        try:
            for script in ("fake_seat.py", "fake_nextendo.py"):
                portfile = pathlib.Path(tmp) / ("port-" + script)
                fakes.append(subprocess.Popen([sys.executable, "-I", str(HERE / "tests" / script), str(portfile)]))
                ports.append(portfile)
            for portfile in ports:
                for _ in range(200):
                    if portfile.exists() and portfile.read_text():
                        break
                    time.sleep(0.05)
                else:
                    sys.exit("build_plugin.py: a fake server did not start")
            work = pathlib.Path(tmp) / "work"
            work.mkdir()
            env = dict(os.environ, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", MKWMP_DATA_DIR=str(work / "env-data"))
            cmd = [str(exe), f"http://127.0.0.1:{ports[0].read_text()}", f"http://127.0.0.1:{ports[1].read_text()}", str(work)]
            print("+", " ".join(cmd), flush=True)
            r = subprocess.run(cmd, env=env)
            if r.returncode:
                sys.exit(r.returncode)
        finally:
            for fake in fakes:
                fake.kill()


def test_voice_page(zig, windows, target, out_dir):
    """tests/test_voice_page.c for the host (M7): Options > Voice & Camera, Online > Voice and the camera test page
    (ui/page_voice.c, ui/page_camera_test.c, online/voicedev.c, camlib.c) against the fake "ui" extension and a fake
    voice library and camera library. With the voice library that native/voice built, its first ABI and its device
    tests are checked through the mod's own loader too. Every file is under a temporary folder."""
    import tempfile
    exe = out_dir / ("test_voice_page.exe" if windows else "test_voice_page")
    run([zig, "cc", "-target", target, "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(exe),
         str(HERE / "tests" / "test_voice_page.c"), str(HERE / "tests" / "fake_ui.c")]
        + [source(s) for s in NATIVE_UI + NATIVE_UI_NEEDS + (NATIVE_UI_NEEDS_WIN if windows else NATIVE_UI_NEEDS_POSIX)]
        + (NATIVE_UI_LIBS_WIN if windows else NATIVE_UI_LIBS_POSIX))
    voice_dir = VOICE if windows else VOICE / "linux"
    voice_lib = voice_dir / ("mkwmp-voice.dll" if windows else "libmkwmp-voice.so")
    with tempfile.TemporaryDirectory() as tmp:
        work = pathlib.Path(tmp) / "work"
        mod_dir = pathlib.Path(tmp) / "mod"
        work.mkdir()
        mod_dir.mkdir()
        cmd = [str(exe), str(work), str(mod_dir)] + ([str(voice_dir)] if voice_lib.exists() else [])
        run(cmd, env=test_env(tmp))


def test_friends_online(zig, windows, target, out_dir):
    """tests/test_friendsvc.c (M4: online/friendwatch.c, online/friendsvc.c, ui/page_friends.c) and
    tests/test_page_online.c (M5: ui/page_online.c) for the host, each against the fake "ui" extension and a fake
    seat server of its own on 127.0.0.1 (tests/fake_seat.py, with its long poll). The other network's address is one
    nothing listens on, and every file is under a temporary folder."""
    import os
    import tempfile
    import time
    for name in ("test_friendsvc", "test_page_online", "test_lobby"):
        exe = out_dir / (name + (".exe" if windows else ""))
        run([zig, "cc", "-target", target, "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(exe),
             str(HERE / "tests" / (name + ".c")), str(HERE / "tests" / "fake_ui.c")]
            + [source(s) for s in NATIVE_UI + NATIVE_UI_NEEDS + (NATIVE_UI_NEEDS_WIN if windows else NATIVE_UI_NEEDS_POSIX)]
            + (NATIVE_UI_LIBS_WIN if windows else NATIVE_UI_LIBS_POSIX))
        with tempfile.TemporaryDirectory() as tmp:
            portfile = pathlib.Path(tmp) / "port"
            server = subprocess.Popen([sys.executable, "-I", str(HERE / "tests" / "fake_seat.py"), str(portfile)])
            try:
                for _ in range(200):
                    if portfile.exists() and portfile.read_text():
                        break
                    time.sleep(0.05)
                else:
                    sys.exit("build_plugin.py: tests/fake_seat.py did not start")
                work = pathlib.Path(tmp) / "work"
                work.mkdir()
                env = dict(os.environ, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", MKWMP_DATA_DIR=str(work / "env-data"))
                cmd = [str(exe), f"http://127.0.0.1:{portfile.read_text()}", str(work)]
                print("+", " ".join(cmd), flush=True)
                r = subprocess.run(cmd, env=env)
                if r.returncode:
                    sys.exit(r.returncode)
            finally:
                server.kill()


def test_account(zig, windows, target, out_dir):
    """tests/test_account.c for the host (M1): the account (online/account.c) and Options > Profile
    (ui/page_profile.c) against the fake "ui" extension and a fake seat server on 127.0.0.1 (tests/fake_seat.py)."""
    import os
    import tempfile
    import time
    exe = out_dir / ("test_account.exe" if windows else "test_account")
    run([zig, "cc", "-target", target, "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(exe),
         str(HERE / "tests" / "test_account.c"), str(HERE / "tests" / "fake_ui.c")]
        + [source(s) for s in NATIVE_UI + NATIVE_UI_NEEDS + (NATIVE_UI_NEEDS_WIN if windows else NATIVE_UI_NEEDS_POSIX)]
        + (NATIVE_UI_LIBS_WIN if windows else NATIVE_UI_LIBS_POSIX))
    with tempfile.TemporaryDirectory() as tmp:
        portfile = pathlib.Path(tmp) / "port"
        server = subprocess.Popen([sys.executable, "-I", str(HERE / "tests" / "fake_seat.py"), str(portfile)])
        try:
            for _ in range(200):
                if portfile.exists() and portfile.read_text():
                    break
                time.sleep(0.05)
            else:
                sys.exit("build_plugin.py: tests/fake_seat.py did not start")
            env = test_env(tmp)
            cmd = [str(exe), f"http://127.0.0.1:{portfile.read_text()}"]
            print("+", " ".join(cmd), flush=True)
            r = subprocess.run(cmd, env=env)
            if r.returncode:
                sys.exit(r.returncode)
        finally:
            server.kill()

def test_servers(zig, windows, target, out_dir):
    """tests/test_servers.c for the host (M2): the server list (online/servers.c) and Options > Servers
    (ui/page_servers.c) against the fake "ui" extension and two fake beholders with fake servers on 127.0.0.1
    (tests/fake_beholder.py: 7 servers 60 ms apart, and 60 at once)."""
    import os
    import tempfile
    import time
    exe = out_dir / ("test_servers.exe" if windows else "test_servers")
    plat = NATIVE_UI_NEEDS_WIN if windows else NATIVE_UI_NEEDS_POSIX
    run([zig, "cc", "-target", target, "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(exe),
         str(HERE / "tests" / "test_servers.c"), str(HERE / "tests" / "fake_ui.c")]
        + [source(s) for s in NEXTENDO_TEST + ["online/servers.c", "ui/page_servers.c"] + plat]
        + (NATIVE_UI_LIBS_WIN if windows else NATIVE_UI_LIBS_POSIX))
    with tempfile.TemporaryDirectory() as tmp:
        fakes = []
        try:
            files = []
            for name, n, gap in (("a", 7, 60), ("b", 60, 0)):
                portfile = pathlib.Path(tmp) / f"ports-{name}"
                fakes.append(subprocess.Popen([sys.executable, "-I", str(HERE / "tests" / "fake_beholder.py"),
                                               str(portfile), str(n), str(gap)]))
                files.append(portfile)
            for portfile in files:
                for _ in range(200):
                    if portfile.exists() and portfile.read_text():
                        break
                    time.sleep(0.05)
                else:
                    sys.exit("build_plugin.py: tests/fake_beholder.py did not start")
            work = pathlib.Path(tmp) / "work"
            work.mkdir()
            env = test_env(tmp)
            cmd = [str(exe), str(files[0]), str(files[1]), str(work)]
            print("+", " ".join(cmd), flush=True)
            r = subprocess.run(cmd, env=env)
            if r.returncode:
                sys.exit(r.returncode)
        finally:
            for fake in fakes:
                fake.kill()


NEXTENDO_TEST = ["online/core.c", "ui/ui.c", "online/nx_crypto.c", "online/nx_json.c", "online/nextendo_auth.c",
                 "online/nx_friends.c", "online/nx_avatars.c", "ui/page_nextendo.c", "ui/avatar_pic.c", "ui/stbi.c", "ui/qrcodegen.c", "ui/canvas.c", "online/account.c",
                 "ui/page_profile.c", "online/voicedev.c", "uuid5.c", "seatapi.c"] + STRINGS


def test_nx_account(zig, windows, target, out_dir):
    """tests/test_nx_account.c for the host (M8): the account on the other network (online/nextendo_auth.c, nx_*.c) and
    Options > Servers with the provider Nextendo (ui/page_nextendo.c) against the fake "ui" extension and a fake provider on 127.0.0.1
    (tests/fake_nextendo.py): never the real one. Every file it writes is under a temporary folder."""
    import os
    import tempfile
    import time
    exe = out_dir / ("test_nx_account.exe" if windows else "test_nx_account")
    plat = NATIVE_UI_NEEDS_WIN if windows else NATIVE_UI_NEEDS_POSIX
    run([zig, "cc", "-target", target, "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(exe),
         str(HERE / "tests" / "test_nx_account.c"), str(HERE / "tests" / "fake_ui.c")]
        + [source(s) for s in NEXTENDO_TEST + ["online/servers.c", "ui/page_servers.c"] + plat]
        + (NATIVE_UI_LIBS_WIN if windows else NATIVE_UI_LIBS_POSIX))
    with tempfile.TemporaryDirectory() as tmp:
        portfile = pathlib.Path(tmp) / "port"
        server = subprocess.Popen([sys.executable, "-I", str(HERE / "tests" / "fake_nextendo.py"), str(portfile)])
        try:
            for _ in range(200):
                if portfile.exists() and portfile.read_text():
                    break
                time.sleep(0.05)
            else:
                sys.exit("build_plugin.py: tests/fake_nextendo.py did not start")
            work = pathlib.Path(tmp) / "work"
            work.mkdir()
            # no proxy for the loopback, and no data folder of the user's: the test names its own
            env = dict(os.environ, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", MKWMP_DATA_DIR=str(work / "env-data"))
            cmd = [str(exe), f"http://127.0.0.1:{portfile.read_text()}", str(work)]
            print("+", " ".join(cmd), flush=True)
            r = subprocess.run(cmd, env=env)
            if r.returncode:
                sys.exit(r.returncode)
        finally:
            server.kill()


def test(zig, so):
    if platform.system() != "Linux" or platform.machine() not in ("x86_64", "AMD64"):
        sys.exit("build_plugin.py --test: runs the x86_64 Linux .so, so it needs an x86_64 Linux host")
    exe = OUT / "linux" / "test_plugin"
    run([zig, "cc", "-target", "x86_64-linux-gnu", "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(exe),
         str(HERE / "tests" / "test_plugin.c"), str(HERE / "tests" / "fake_ui.c"), "-ldl", "-lpthread"])
    # the plugin's own sign-in (the launcher's settings) against a fake seat server (tests/fake_seat.py, plain HTTP)
    import os
    import tempfile
    import time
    with tempfile.TemporaryDirectory() as tmp:
        portfile = pathlib.Path(tmp) / "port"
        server = subprocess.Popen([sys.executable, "-I", str(HERE / "tests" / "fake_seat.py"), str(portfile)])
        try:
            for _ in range(100):
                if portfile.exists() and portfile.read_text():
                    break
                time.sleep(0.05)
            env = test_env(tmp, MKWMP_TEST_SERVER=f"http://127.0.0.1:{portfile.read_text()}")
            print("+", exe, so, flush=True)
            r = subprocess.run([str(exe), str(so), str(SRC / "npln.c")], env=env)
            if r.returncode:
                sys.exit(r.returncode)
            # the GameChat camera's gate: plugin API 3 + game 1.8.0 or 1.9.0 registers it, anything else leaves it off
            cam = OUT / "linux" / "test_plugin_camera"
            run([zig, "cc", "-target", "x86_64-linux-gnu", "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(cam),
                 str(HERE / "tests" / "test_plugin_camera.c"), "-ldl"])
            for mode in ("v3", "v2", "game100"):
                mod_dir = pathlib.Path(tmp) / f"camera-{mode}"
                mod_dir.mkdir()
                run([str(cam), str(so), str(mod_dir), mode], env=env)
            # seatd.c alone (not exported by the .so): with the core sources it needs
            seatd = OUT / "linux" / "test_seatd"
            run([zig, "cc", "-target", "x86_64-linux-gnu", "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(seatd),
                 str(HERE / "tests" / "test_seatd.c"), str(HERE / "tests" / "stub_rtapi.c")]
                + [source(s) for s in ["seatd.c", "seatapi.c", "seat.c", "config.c", "log.c", "launcher.c",
                                          "notify.c", "plat_posix.c", "plat_net_posix.c", "plat_http_posix.c"]]
                + ["-lpthread", "-ldl"])
            home = pathlib.Path(tmp) / "home"
            home.mkdir()
            run([str(seatd), env["MKWMP_TEST_SERVER"], str(home)], env=env)
        finally:
            server.kill()


VOICE = HERE.parent / "voice" / "build"
CAMERA = HERE.parent / "camera" / "build"


def package(version):
    import json
    import zipfile
    root = OUT / "mod"
    mod = root / "mkwmp"
    if mod.exists():
        shutil.rmtree(mod)
    (mod / "plugin").mkdir(parents=True)
    libs = [(OUT / "windows" / "mkwmp.dll", mod / "plugin" / "mkwmp.dll"),
            (OUT / "linux" / "mkwmp.so", mod / "plugin" / "mkwmp.so"),
            (VOICE / "mkwmp-voice.dll", mod / "mkwmp-voice.dll"),
            (VOICE / "linux" / "libmkwmp-voice.so", mod / "libmkwmp-voice.so"),
            (CAMERA / "mkwmp-camera.dll", mod / "mkwmp-camera.dll"),
            (CAMERA / "linux" / "libmkwmp-camera.so", mod / "libmkwmp-camera.so")]
    for src, dst in libs:
        if src.exists():
            shutil.copy2(src, dst)
            print("package:", dst.relative_to(root), flush=True)
    if not any((mod / "plugin").iterdir()):
        sys.exit("build_plugin.py --package: no plugin library was built")
    package_catalogs(root, mod)
    package_updater(root, mod)
    # Options > What's New reads it from the mod's folder (ui/page_whatsnew.c); LF only, as the repository's text
    changelog = HERE.parent.parent / "CHANGELOG.md"
    (mod / "CHANGELOG.md").write_bytes(changelog.read_bytes().replace(b"\r\n", b"\n"))
    print("package:", (mod / "CHANGELOG.md").relative_to(root), flush=True)
    # the pictures the pages read from the mod's folder (ui/page_community.c: assets/community-*.{jpg,png})
    shutil.copytree(ASSETS, mod / "assets")
    print("package:", (mod / "assets").relative_to(root), flush=True)
    meta = {"title": "MKWMP online play", "version": version, "has_plugin": True}
    (mod / "mod.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
    z = OUT / "mkwmp-mod.zip"
    with zipfile.ZipFile(z, "w", zipfile.ZIP_DEFLATED) as out:
        for f in sorted(mod.rglob("*")):
            if f.is_file():
                # the Unix modes are set here: a zip made on Windows says 0666 for every file, which unzip on Linux
                # keeps (the libraries writable by everyone, seen on a Deck) and leaves the updater's script without x
                info = zipfile.ZipInfo.from_file(f, f.relative_to(root).as_posix())
                info.create_system, info.compress_type = 3, zipfile.ZIP_DEFLATED
                info.external_attr = (0o100755 if f.suffix == ".sh" else 0o100644) << 16
                out.writestr(info, f.read_bytes())
    print("packaged", z, z.stat().st_size, "bytes", flush=True)


def package_catalogs(root, mod):
    """The mod's texts, where the runtime reads them: mods/mkwmp/i18n/<lang>.json, one per menu language the mod has
    (i18n/en.json and the launcher's languages under the runtime's codes; map.json and src/ are the generator's)."""
    sys.path.insert(0, str(HERE.parent.parent / "tools" / "i18n"))
    import mod_catalog
    names = sorted(n for n in mod_catalog.generated_names() if n.endswith(".json"))
    missing = [n for n in names if not (I18N / n).exists()]
    if missing:
        sys.exit("build_plugin.py --package: no i18n/" + ", ".join(missing) + " (run tools/i18n/mod_catalog.py)")
    (mod / "i18n").mkdir()
    for n in names:
        shutil.copy2(I18N / n, mod / "i18n" / n)
    print("package:", (mod / "i18n").relative_to(root), len(names), "catalogs", flush=True)


RUNTIME_PIN = HERE / "runtime.pin"


def build_updater(zig):
    """build/plugin/windows/mkwmp-updater.exe: the mod's updater as it ships (src/updater/updater.c says what it does).
    A program of the window subsystem (no console flashes when the mod starts it), with the release key only."""
    out_dir = OUT / "windows"
    out_dir.mkdir(parents=True, exist_ok=True)
    out = out_dir / "mkwmp-updater.exe"
    run([zig, "cc", "-target", "x86_64-windows-gnu", "-O2", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-Wl,--subsystem,windows", "-o", str(out)]
        + [source(s) for s in UPDATER] + ["-lwinhttp", "-lshell32", "-luser32", "-lgdi32"])
    print("built", out, out.stat().st_size, "bytes", flush=True)
    return out


def check_updater_linux(zig):
    """The updater's C sources for Linux, -Werror (they build there for the tests; Linux ships the shell script)."""
    out_dir = OUT / "linux"
    out_dir.mkdir(parents=True, exist_ok=True)
    run([zig, "cc", "-target", "x86_64-linux-gnu", "-O2", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(out_dir / "mkwmp-updater-check")]
        + [source(s) for s in UPDATER])


def package_updater(root, mod):
    """The updater into the mod's folder: mkwmp-updater.exe (when built), mkwmp-updater.sh, and runtime.pin when
    native/probe/runtime.pin exists: the mkw-recomp build this mod version needs, which the updater installs when the
    player's is another (the file's keys: src/updater/updater.c, step 3). Without the file an update is the mod's
    files alone."""
    for src, name in ((OUT / "windows" / "mkwmp-updater.exe", "mkwmp-updater.exe"), (UPDATER_SH, "mkwmp-updater.sh"),
                      (RUNTIME_PIN, "runtime.pin")):
        if src.exists():
            (mod / name).write_bytes(src.read_bytes().replace(b"\r\n", b"\n") if name.endswith((".sh", ".pin")) else src.read_bytes())
            print("package:", (mod / name).relative_to(root), flush=True)


def test_update(zig, windows, target, out_dir):
    """M11. tests/test_update.c for the host (online/update.c, ui/page_about.c) against the fake "ui" extension and a
    fake release list on 127.0.0.1 (tests/fake_release.py serve); then tests/test_updater.py: the updater itself
    (src/updater/) against fake install folders and fake releases signed with the tests' key, as a test build (that
    key added, a step of the swap can be made to fail), as it ships (the release key only) and, on Linux, the shell
    script. Never GitHub, never a real server; every file under a temporary folder."""
    import tempfile
    import time
    exe = out_dir / ("test_update.exe" if windows else "test_update")
    run([zig, "cc", "-target", target, "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(exe),
         str(HERE / "tests" / "test_update.c"), str(HERE / "tests" / "fake_ui.c")]
        + [source(s) for s in NATIVE_UI + NATIVE_UI_NEEDS + (NATIVE_UI_NEEDS_WIN if windows else NATIVE_UI_NEEDS_POSIX)]
        + (NATIVE_UI_LIBS_WIN if windows else NATIVE_UI_LIBS_POSIX))
    fake = HERE / "tests" / "fake_release.py"
    with tempfile.TemporaryDirectory() as tmp:
        portfile = pathlib.Path(tmp) / "port"
        server = subprocess.Popen([sys.executable, "-I", str(fake), "serve", str(portfile)])
        try:
            for _ in range(200):
                if portfile.exists() and portfile.read_text():
                    break
                time.sleep(0.05)
            else:
                sys.exit("build_plugin.py: tests/fake_release.py did not start")
            work = pathlib.Path(tmp) / "work"
            work.mkdir()
            run([str(exe), f"http://127.0.0.1:{portfile.read_text()}", str(work)], env=test_env(tmp))
        finally:
            server.kill()
    key = subprocess.run([sys.executable, "-I", str(fake), "key"], capture_output=True, text=True, check=True).stdout.strip()
    libs = ["-lwinhttp", "-lshell32", "-luser32", "-lgdi32"] if windows else []
    suffix = ".exe" if windows else ""
    built = {}
    for name, define in (("mkwmp-updater-test", [f'-DUPDATER_TEST_KEY="{key}"']), ("mkwmp-updater-shipped", [])):
        built[name] = out_dir / (name + suffix)
        run([zig, "cc", "-target", target, "-O1", "-Wall", "-Wextra", "-Werror", *CORE_FLAGS] + define + ["-o", str(built[name])]
            + [source(s) for s in UPDATER] + libs)
    with tempfile.TemporaryDirectory() as tmp:
        run([sys.executable, "-I", str(HERE / "tests" / "test_updater.py"), "--updater", str(built["mkwmp-updater-test"]),
             "--shipped", str(built["mkwmp-updater-shipped"]), "--sh", str(UPDATER_SH)], env=test_env(tmp, TMP=tmp, TEMP=tmp, TMPDIR=tmp))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--zig", default=None, help="zig executable (default: zig on PATH)")
    ap.add_argument("--version", default="dev", help="version string logged by the probe (release tag)")
    ap.add_argument("--target", choices=["linux", "windows", "all"], default="all")
    ap.add_argument("--test", action="store_true", help="also build and run tests/test_plugin.c (Linux .so)")
    ap.add_argument("--test-ingame", action="store_true",
                    help="build and run tests/test_ingame.cpp on the host (the in-game overlay; with it alone, "
                         "no library is built)")
    ap.add_argument("--test-ui", action="store_true",
                    help="build and run tests/test_ui_core.c on the host (the native UI's wiring, then the host's "
                         "plugin library; with it alone, only that library is built)")
    ap.add_argument("--package", action="store_true", help="lay out build/plugin/mod/mkwmp/ and zip it")
    args = ap.parse_args()
    zig = args.zig or shutil.which("zig")
    if not zig:
        sys.exit("zig not found (Zig 0.15)")
    so = dll = None
    windows_host = platform.system() == "Windows"
    # only host tests asked for: no library is built but the one --test-ui runs against
    only_host = (args.test_ingame or args.test_ui) and not args.test and not args.package and not any(a.startswith("--target") for a in sys.argv)
    ui_test = args.test_ui or (args.test and platform.system() == "Linux")
    if (not only_host and (args.target in ("linux", "all") or args.test)) or (ui_test and not windows_host):
        so = build_linux(zig, args.version)
    if (not only_host and args.target in ("windows", "all")) or (ui_test and windows_host):
        dll = build_windows(zig, args.version)
    if so and not only_host:
        check_updater_linux(zig)
    if dll and not only_host:
        build_updater(zig)
    if args.test_ingame or (args.test and platform.system() == "Linux"):
        test_ingame(zig)
    if ui_test:
        test_ui(zig, dll if windows_host else so)
        test_update(zig, windows_host, "x86_64-windows-gnu" if windows_host else "x86_64-linux-gnu", OUT / "test-ui")
    if args.test:
        test(zig, so)
    if args.package:
        package(args.version)


if __name__ == "__main__":
    main()
