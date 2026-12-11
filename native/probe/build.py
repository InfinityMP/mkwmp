#!/usr/bin/env python3
"""Build the proxy winmm.dll probe with zig cc.

    python build.py [--zig PATH] [--version X.Y.Z] [--install "<game dir>"] [--debug]

Produces build/winmm.dll. With --install, also copies it into the game folder (next to mkw.exe).
Works on any host with Zig 0.15 (CI: ubuntu): only src/winmm.def (committed) is needed;
build/winmm_host.dll (a copy of System32's winmm, Windows only) is needed just for --install.
"""
import argparse
import pathlib
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
SRC = HERE / "src"
# The shared mod core (the submodule npln/): the online core, servers, accounts, the updates, the seat API and the
# platform layer. What is in src/ is MKWMP's own.
MODCORE = HERE.parents[1] / "npln" / "mod-core"
if not (MODCORE / "modcore.py").is_file():
    sys.exit("npln/ is empty: git submodule update --init")
sys.dont_write_bytecode = True
sys.path.insert(0, str(MODCORE))
from modcore import product_defines  # noqa: E402

# src/updater/updater.c's kKeys has the same release key
# game: the id at Beholder and the Identity Provider; id stays for the accounts, the folders and the release files
PRODUCT = dict(id="mkwmp", game="mkwrecompmp", name="MKWRecompMP", repo="InfinityMP/MKWRecompMP", env="MKWMP", runtime="mkw-recomp",
               runtime_key_prefix="MKW_", form_network="Nextendo Network",
               default_server="http://216.238.102.237:7000",   # the official server, on a plain address since 2026-12-06
               retired_server="https://mkw.anarqz.dev",        # its old address, whose name no longer resolves
               release_key="release1:Zuvb-AuF9DcXEzXRSu49EFrb2ilCQnJl1e4ApQJI9Dw")
INCLUDES = [MODCORE / "src", MODCORE / "src" / "online", MODCORE / "src" / "updater"]   # after a file's own folder
CORE_FLAGS = [f"-I{i}" for i in INCLUDES] + product_defines(**PRODUCT)


def source(name):
    """A source of the mod by its name under src/: MKWMP's own, else the mod core's."""
    own = SRC / name
    return str(own if own.is_file() else MODCORE / "src" / name)


BUILD = HERE / "build"
DEFAULT_ZIG = r"C:\Users\alcmo\tools\zig-x86_64-windows-0.15.2\zig.exe"
SOURCES = ["dllmain.c", "modmode.c", "coff.c", "probe.c", "log.c", "crash.c", "breadcrumbs.c", "config.c", "notify.c", "launcher.c", "seat.c", "uuid5.c", "friends.c", "lobby_ca.c", "nextendo.c", "voice.c", "guesthook.c", "hacks.c", "gameaddrs.c", "kartrace.c", "nxfriends.c", "roster.c", "rosterhook.c", "anticheat.c", "achook.c", "grpctrace.c", "grpchook.c", "natcheck.c",
           "npln.c", "plat_win.c", "plat_net_win.c"]
DEF = SRC / "winmm.def"
HOST_DLL = BUILD / "winmm_host.dll"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--zig", default=None, help="zig executable (default: zig on PATH, else the dev path)")
    ap.add_argument("--version", default="dev", help="version string logged by the probe (release tag)")
    ap.add_argument("--install", metavar="GAMEDIR", default=None)
    ap.add_argument("--debug", action="store_true")
    args = ap.parse_args()
    zig = args.zig or shutil.which("zig") or DEFAULT_ZIG

    BUILD.mkdir(exist_ok=True)
    if not DEF.exists() or (args.install and not HOST_DLL.exists()):
        print("generating forwarder .def + winmm_host.dll ...")
        subprocess.run([sys.executable, str(HERE / "gen_def.py")], check=True)
    out = BUILD / "winmm.dll"
    cmd = [
        zig, "cc",
        "-target", "x86_64-windows-gnu",
        "-shared",
        "-O0" if args.debug else "-O2",
        "-g" if args.debug else "-O2",
        "-Wall", "-Wextra",
        f'-DMKWMP_VERSION="{args.version}"',
        "-o", str(out),
    ] + CORE_FLAGS + [source(s) for s in SOURCES] + [str(DEF), "-lws2_32"]

    print("+", " ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        sys.exit(r.returncode)
    print("built", out, out.stat().st_size, "bytes")

    if args.install:
        gamedir = pathlib.Path(args.install)
        shutil.copy2(out, gamedir / "winmm.dll")
        shutil.copy2(HOST_DLL, gamedir / "winmm_host.dll")
        print("installed", gamedir / "winmm.dll", "+ winmm_host.dll")


if __name__ == "__main__":
    main()
