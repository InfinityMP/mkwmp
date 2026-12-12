#!/usr/bin/env python3
"""The mod's updater against a fake install folder and a fake release (work package M11 of
docs/native-ui/PHASE3-MOD-ONLINE.md): src/updater/updater.c built for the host, and on Linux src/updater/
mkwmp-updater.sh, each run as the program it is. No network: every release is a folder (--source), signed with the
tests' key (tests/fake_release.py), which only a test build of the updater accepts.

    python -I tests/test_updater.py --updater <test build> [--shipped <the build that ships>] [--sh <mkwmp-updater.sh>]

Run by build_plugin.py --test-ui (and --test). What is checked, for each updater:
  - the swap: the mod's files replaced, added and (a stale library in plugin/) taken away, the player's own files
    kept, the backup kept with its manifest; with a pinned runtime: only the files that differ, never setup/, mkw.ini,
    the game code or its id; a runtime that is the pinned one already is not fetched; --keep-runtime;
  - verify fail -> no change: a signed list that was edited, a zip that was edited, a list signed for another
    version, a list signed by a key the shipped build does not have, a package whose mod.json names another version,
    a file name that leaves the folder, a runtime zip or executable that is not the pinned one;
  - never a downgrade; never a runtime that would need the game compiled again (the game code id);
  - never while the game runs: the process given with --wait-pid, and a process running the game's executable;
  - rollback: a swap that fails at any step puts every file back; an interrupted swap is undone by the next start;
    --rollback puts the previous version back;
  - a portable install: no --mod-dir, the updater finds the folders from its own place and replaces itself.
The C build is also given the real SHA256SUMS of MKWMP 1.6.0 and its signature (public release files): the release
key and the Ed25519 check against a signature this repository did not make.
"""
import argparse
import hashlib
import os
import pathlib
import platform
import shutil
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import fake_release  # noqa: E402

WINDOWS = platform.system() == "Windows"
EXE = "mkw.exe" if WINDOWS else "mkw"
PLAT = "windows-x64" if WINDOWS else "linux-x64"
GAME_ID = "c9bbcb75a9ac9a49"
OK, USAGE, VERIFY, RUNNING, ROLLED_BACK, INCOMPLETE, OTHER = range(7)

REAL_SUMS = (b"# mkwmp 1.6.0\n"
             b"34240ee9847a6fbe255f597715f0fbe549b18832e2ce52b1252fb9108c3b7bfd  winmm.dll\n"
             b"b4f8f1e186a6372cd9984e1f92f0bffcf0d31febf8e1bb1c420ea46a3913ab41  mkwmp-voice.dll\n"
             b"4ba4c4e638210ac1f28f9bd65fb6c510725ee46de57f648007a7304ff17624f3  mkwmp-mod.zip\n")
REAL_SIG = b"PFhmImk_Itz0flUDjwgxufSDSqNpJlMmsROgkvk2lsZ-8Px3trUlk-vWqkqlSgi8NNj89H99OkR58-mM1qASAQ\n"


def runtime_exe(label, game_id=GAME_ID):
    return b"MZ" + bytes(64) + f"mkw-recomp {label}".encode() + b"\0" + game_id.encode() + b"\0" + bytes(range(256)) * 40


def mod_json(version):
    return ('{\n  "title": "MKWRecompMP",\n  "version": "%s",\n  "has_plugin": true\n}\n' % version).encode()


OLD_EXE = runtime_exe("old")
NEW_EXE = runtime_exe("new")


def make_install(root, version="1.0.0"):
    """<root>/game: a set-up game with the mod installed, as a player has it."""
    game = root / "game"
    files = {
        EXE: OLD_EXE,
        "SDL3.dll": b"sdl old " * 50,
        "licenses/a.txt": b"a license, the same in both",
        "setup/tool.txt": b"OLD SETUP: the toolchain the game was built with",
        "mkw.ini": b"fullscreen = 1 ; the player's",
        "mkwgame.id": (GAME_ID + "\n").encode(),
        "mkwgame.dll": b"the game, compiled on this PC",
        "profile/save.bin": b"a save",
        "mods/other/mod.json": b"{}",
        "mods/mkwmp/mod.json": mod_json(version),
        "mods/mkwmp/plugin/mkwmp.dll": b"old plugin " * 100,
        "mods/mkwmp/plugin/old-extra.dll": b"a library the next version no longer has",
        "mods/mkwmp/mkwmp-voice.dll": b"voice, the same in both " * 30,
        "mods/mkwmp/mkwmp.log": b"the player's log",
    }
    for name, data in files.items():
        path = game / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    return game


def make_release(folder, version="1.1.0", runtime=False, mod_extra=None, json_version=None, exe=NEW_EXE, pin_exe=None,
                 pin_game_id=GAME_ID, pin_zip_sha=None):
    """A release folder: the mod's package, the signed list and, with runtime, the pinned mkw-recomp zip."""
    folder.mkdir(parents=True, exist_ok=True)
    mod = {
        "mkwmp/mod.json": mod_json(json_version or version),
        "mkwmp/plugin/mkwmp.dll": b"NEW plugin " * 120,
        "mkwmp/plugin/mkwmp.so": (b"new plugin for linux " * 80, 0o755),
        "mkwmp/mkwmp-voice.dll": b"voice, the same in both " * 30,
        "mkwmp/notes/new-file.txt": b"a file the old version did not have",
    }
    if runtime:
        asset = f"mkw-recomp-9.9.9-mkwmp-{PLAT}.zip"
        fake_release.write_zip(folder / asset, {
            f"mkw-recomp/{EXE}": (exe, 0o755),
            "mkw-recomp/SDL3.dll": b"sdl NEW " * 60,
            "mkw-recomp/licenses/a.txt": b"a license, the same in both",
            "mkw-recomp/newlib.dll": b"a library the old runtime did not have",
            "mkw-recomp/setup/tool.txt": b"NEW SETUP: must never be installed by an update",
            "mkw-recomp/setup/src/gen.py": b"print('new')",
            "mkw-recomp/mkw.ini": b"; the release's default settings",
            "mkw-recomp/mods/readme.txt": b"the release's mods folder",
        })
        zip_sha = pin_zip_sha or hashlib.sha256((folder / asset).read_bytes()).hexdigest()
        exe_sha = hashlib.sha256(pin_exe or exe).hexdigest()
        pin = f"# the mkw-recomp build this version needs\nversion=9.9.9-mkwmp\nrepo=anarqz/mkw-recomp\ntag=v9.9.9-mkwmp\n"
        if pin_game_id:
            pin += f"game_id={pin_game_id}\n"
        for variant in (PLAT, PLAT + "-noavx2"):
            pin += f"{variant}.asset={asset}\n{variant}.sha256={zip_sha}\n{variant}.exe_sha256={exe_sha}\n"
        mod["mkwmp/runtime.pin"] = pin.encode()
    mod.update(mod_extra or {})
    name = f"mkwmp-mod-{version}.zip"
    fake_release.write_zip(folder / name, mod)
    fake_release.write_sums(folder, version, [name])
    return folder


def tree(game):
    """Every file of the install but the updater's own work folder: path -> hash."""
    out = {}
    for path in sorted(game.rglob("*")):
        rel = path.relative_to(game).as_posix()
        if path.is_file() and not rel.startswith(".mkwmp-update/"):
            out[rel] = hashlib.sha256(path.read_bytes()).hexdigest()
    return out


class Tool:
    def __init__(self, kind, path, sh="sh"):
        self.kind, self.path, self.sh = kind, pathlib.Path(path), sh
        # the shell script is Linux's updater wherever it runs; a POSIX shell on Windows (a developer's check, SH below)
        # does not see Windows processes
        self.exe = "mkw" if kind == "sh" else "mkw.exe" if WINDOWS else "mkw"
        self.plat = "linux-x64" if kind == "sh" else "windows-x64" if WINDOWS else "linux-x64"
        self.sees_processes = not (WINDOWS and kind == "sh")

    def arg(self, a):
        return a.as_posix() if self.kind == "sh" and isinstance(a, pathlib.PurePath) else str(a)

    def run(self, game, *args, env=None, mod_dir=True, path=None):
        cmd = ([] if self.kind == "c" else [self.sh]) + [self.arg(pathlib.Path(path or self.path))]
        if mod_dir:
            cmd += ["--mod-dir", self.arg(game / "mods" / "mkwmp"), "--game-dir", self.arg(game)]
        cmd += ["--quiet"] + [self.arg(a) for a in args]
        r = subprocess.run(cmd, env=dict(os.environ, **(env or {})), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
        self.output = r.stdout.decode(errors="replace")
        return r.returncode


def expect(what, ok, tool=None, game=None):
    if ok:
        return
    print(f"FAILED: {what}", flush=True)
    if tool is not None:
        print(tool.output, flush=True)
    if game is not None and (game / ".mkwmp-update" / "updater.log").exists():
        print((game / ".mkwmp-update" / "updater.log").read_text(errors="replace"), flush=True)
    sys.exit(1)


def log_of(game):
    path = game / ".mkwmp-update" / "updater.log"
    return path.read_text(errors="replace") if path.exists() else ""


def use(tool):
    """The install and the release are laid out for this updater's system from here on."""
    global EXE, PLAT
    EXE, PLAT = tool.exe, tool.plat


def scenarios(tool, tmp):
    use(tool)
    n = [0]

    def fresh(**install):
        n[0] += 1
        root = tmp / f"{tool.kind}{n[0]}"
        return root, make_install(root, **install)

    def unchanged(name, code, want, root, game, before, *args, **kw):
        got = tool.run(game, *args, **kw)
        expect(f"{name}: exit {got}, wanted {want}", got == want, tool, game)
        expect(f"{name}: the install changed", tree(game) == before, tool, game)
        expect(f"{name}: no backup may be left as a finished update's", not (game / ".mkwmp-update/backup/manifest.txt").exists(), tool, game)

    mod = pathlib.PurePosixPath("mods/mkwmp")

    # ---- the swap, the mod alone
    root, game = fresh()
    before = tree(game)
    rel = make_release(root / "release")
    code = tool.run(game, "--version", "1.1.0", "--source", rel)
    expect(f"mod only: exit {code}", code == OK, tool, game)
    after = tree(game)
    expect("mod only: mod.json is the new version's", (game / mod / "mod.json").read_bytes() == mod_json("1.1.0"), tool, game)
    expect("mod only: the plugin was replaced", (game / mod / "plugin/mkwmp.dll").read_bytes() == b"NEW plugin " * 120, tool, game)
    expect("mod only: new files were added", f"{mod}/plugin/mkwmp.so" in after and f"{mod}/notes/new-file.txt" in after, tool, game)
    expect("mod only: the stale library in plugin/ is gone", f"{mod}/plugin/old-extra.dll" not in after, tool, game)
    expect("mod only: the player's own file stays", after[f"{mod}/mkwmp.log"] == before[f"{mod}/mkwmp.log"], tool, game)
    changed = {k for k in set(before) | set(after) if before.get(k) != after.get(k)}
    expect(f"mod only: only the mod's files changed ({sorted(changed)})", all(k.startswith(str(mod) + "/") for k in changed), tool, game)
    backup = game / ".mkwmp-update/backup"
    expect("mod only: the backup holds the old files", (backup / "m/plugin/mkwmp.dll").read_bytes() == b"old plugin " * 100 and
           (backup / "m/plugin/old-extra.dll").exists() and (backup / "m/mod.json").read_bytes() == mod_json("1.0.0"), tool, game)
    manifest = (backup / "manifest.txt").read_text()
    expect("mod only: the manifest is finished", manifest.endswith("done\n") and "R m plugin/mkwmp.dll\n" in manifest and
           "A m notes/new-file.txt\n" in manifest and "D m plugin/old-extra.dll\n" in manifest, tool, game)
    expect("mod only: an unchanged file is not swapped", "mkwmp-voice.dll" not in manifest, tool, game)
    expect("mod only: stage and new are cleaned", not (game / ".mkwmp-update/stage").exists() and not (game / ".mkwmp-update/new").exists(), tool, game)
    expect("mod only: the lock is gone", not (game / ".mkwmp-update/lock").exists(), tool, game)
    expect("mod only: the log says verified", "verified: SHA256SUMS is signed for 1.1.0" in log_of(game), tool, game)
    # the same version again: nothing to do, the backup stays
    code = tool.run(game, "--version", "1.1.0", "--source", rel)
    expect(f"again: exit {code}", code == OK and tree(game) == after and "nothing to do" in log_of(game), tool, game)
    # ---- --rollback puts the previous version back
    code = tool.run(game, "--rollback")
    expect(f"--rollback: exit {code}", code == OK, tool, game)
    expect("--rollback: the install is the old one again", tree(game) == before, tool, game)
    code = tool.run(game, "--rollback")
    expect(f"--rollback twice: exit {code}, wanted {OTHER}", code == OTHER and tree(game) == before, tool, game)
    print(f"  {tool.kind}: swap of the mod (replace, add, stale plugin library, backup, manifest), nothing to do, --rollback", flush=True)

    # ---- the swap with a pinned runtime
    root, game = fresh()
    before = tree(game)
    rel = make_release(root / "release", runtime=True)
    code = tool.run(game, "--version", "1.1.0", "--source", rel)
    expect(f"runtime: exit {code}", code == OK, tool, game)
    after = tree(game)
    expect("runtime: the executable is the pinned one", (game / EXE).read_bytes() == NEW_EXE, tool, game)
    expect("runtime: changed and new files went in", (game / "SDL3.dll").read_bytes() == b"sdl NEW " * 60 and "newlib.dll" in after, tool, game)
    for kept in ("setup/tool.txt", "mkw.ini", "mkwgame.id", "mkwgame.dll", "profile/save.bin", "mods/other/mod.json"):
        expect(f"runtime: {kept} must stay as it was", after[kept] == before[kept], tool, game)
    expect("runtime: nothing of setup/ or mods/ of the zip is installed", "setup/src/gen.py" not in after and "mods/readme.txt" not in after, tool, game)
    manifest = (game / ".mkwmp-update/backup/manifest.txt").read_text()
    expect("runtime: only files that differ are swapped", f"R g {EXE}\n" in manifest and "R g SDL3.dll\n" in manifest and
           "A g newlib.dll\n" in manifest and "licenses/a.txt" not in manifest and " g setup" not in manifest and " g mkw.ini" not in manifest, tool, game)
    expect("runtime: the game code id was checked", f"game code {GAME_ID}: accepted" in log_of(game), tool, game)
    if not WINDOWS:
        expect("runtime: the executable keeps its mode", os.access(game / EXE, os.X_OK), tool, game)
    code = tool.run(game, "--rollback")
    expect(f"runtime --rollback: exit {code}", code == OK and tree(game) == before, tool, game)
    # the pinned runtime is installed already: the zip is not even asked for
    root, game = fresh()
    (game / EXE).write_bytes(NEW_EXE)
    rel = make_release(root / "release", runtime=True)
    (rel / f"mkw-recomp-9.9.9-mkwmp-{PLAT}.zip").unlink()
    code = tool.run(game, "--version", "1.1.0", "--source", rel)
    expect(f"runtime current: exit {code}", code == OK and "is mkw-recomp 9.9.9-mkwmp already" in log_of(game), tool, game)
    # --keep-runtime: the mod alone
    root, game = fresh()
    rel = make_release(root / "release", runtime=True)
    code = tool.run(game, "--version", "1.1.0", "--source", rel, "--keep-runtime")
    expect(f"--keep-runtime: exit {code}", code == OK and (game / EXE).read_bytes() == OLD_EXE and
           (game / mod / "mod.json").read_bytes() == mod_json("1.1.0"), tool, game)
    print(f"  {tool.kind}: swap with the pinned runtime (only what differs, never setup/, settings, saves, the game code), "
          "already current, --keep-runtime", flush=True)

    # ---- verify fail -> no change
    root, game = fresh()
    before = tree(game)
    rel = make_release(root / "release")
    sums = (rel / "SHA256SUMS").read_bytes()
    (rel / "SHA256SUMS").write_bytes(sums.replace(b"mkwmp-mod-1.1.0.zip", b"mkwmp-mod-1.1.0.zip "))
    unchanged("an edited list", 0, VERIFY, root, game, before, "--version", "1.1.0", "--source", rel)
    (rel / "SHA256SUMS").write_bytes(sums)
    (rel / "SHA256SUMS.sig").write_bytes(b"AAAA" + (rel / "SHA256SUMS.sig").read_bytes()[4:])
    unchanged("an edited signature", 0, VERIFY, root, game, before, "--version", "1.1.0", "--source", rel)
    (rel / "SHA256SUMS.sig").write_bytes(b"not a signature\n")
    unchanged("no signature", 0, VERIFY, root, game, before, "--version", "1.1.0", "--source", rel)
    (rel / "SHA256SUMS.sig").unlink()
    unchanged("a missing signature", 0, OTHER, root, game, before, "--version", "1.1.0", "--source", rel)
    rel = make_release(root / "release2")
    data = bytearray((rel / "mkwmp-mod-1.1.0.zip").read_bytes())
    data[len(data) // 2] ^= 1
    (rel / "mkwmp-mod-1.1.0.zip").write_bytes(bytes(data))
    unchanged("an edited zip", 0, VERIFY, root, game, before, "--version", "1.1.0", "--source", rel)
    # a validly signed list of 1.1.0 under the name of 1.2.0
    rel = make_release(root / "release3")
    shutil.copy(rel / "mkwmp-mod-1.1.0.zip", rel / "mkwmp-mod-1.2.0.zip")
    unchanged("a list signed for another version", 0, VERIFY, root, game, before, "--version", "1.2.0", "--source", rel)
    # signed by a key that is not a release key
    rel = make_release(root / "release4")
    name = "mkwmp-mod-1.1.0.zip"
    fake_release.write_sums(rel, "1.1.0", [name], seed=bytes(range(50, 82)))
    unchanged("a list signed by another key", 0, VERIFY, root, game, before, "--version", "1.1.0", "--source", rel)
    # a signed package that is not what it says
    rel = make_release(root / "release5", json_version="1.0.9")
    unchanged("a package whose mod.json names another version", 0, VERIFY, root, game, before, "--version", "1.1.0", "--source", rel)
    rel = make_release(root / "release6", mod_extra={"mkwmp/../../../evil.txt": b"outside"})
    unchanged("a file name that leaves the folder", 0, VERIFY, root, game, before, "--version", "1.1.0", "--source", rel)
    expect("nothing was written outside", not (root / "evil.txt").exists() and not (game / "evil.txt").exists() and not (game / "mods/evil.txt").exists(), tool, game)
    rel = make_release(root / "release7", mod_extra={"other/file.txt": b"not in mkwmp/"})
    unchanged("a file outside mkwmp/", 0, VERIFY, root, game, before, "--version", "1.1.0", "--source", rel)
    rel = make_release(root / "release8", runtime=True, pin_zip_sha="0" * 64)
    unchanged("a runtime zip that is not the pinned one", 0, VERIFY, root, game, before, "--version", "1.1.0", "--source", rel)
    rel = make_release(root / "release9", runtime=True, pin_exe=runtime_exe("another"))
    unchanged("a runtime executable that is not the pinned one", 0, VERIFY, root, game, before, "--version", "1.1.0", "--source", rel)
    unchanged("plain http", 0, USAGE, root, game, before, "--version", "1.1.0", "--source", "http://127.0.0.1:9/release")
    print(f"  {tool.kind}: verify fail -> no change (list, signature, zip, version, key, mod.json, unsafe names, runtime zip, runtime executable)", flush=True)

    # ---- never a downgrade, never a runtime that needs the game compiled again
    root, game = fresh(version="2.0.0")
    before = tree(game)
    rel = make_release(root / "release")
    unchanged("a downgrade", 0, VERIFY, root, game, before, "--version", "1.1.0", "--source", rel)
    root, game = fresh(version="1.1.0-rc.2")
    rel = make_release(root / "release")
    code = tool.run(game, "--version", "1.1.0", "--source", rel)
    expect(f"a release over its candidate: exit {code}", code == OK and (game / mod / "mod.json").read_bytes() == mod_json("1.1.0"), tool, game)
    root, game = fresh()
    (game / "mkwgame.id").write_bytes(b"0123abcd0123abcd\n")
    before = tree(game)
    rel = make_release(root / "release", runtime=True)
    unchanged("a game code the new runtime does not take", 0, OTHER, root, game, before, "--version", "1.1.0", "--source", rel)
    expect("the game code refusal is logged", "refused: the game code here" in log_of(game), tool, game)
    root, game = fresh()
    before = tree(game)
    rel = make_release(root / "release", runtime=True, exe=runtime_exe("new", "ffff0000ffff0000"), pin_game_id="ffff0000ffff0000")
    unchanged("a runtime with another game code id", 0, OTHER, root, game, before, "--version", "1.1.0", "--source", rel)
    print(f"  {tool.kind}: no downgrade, a release over its candidate, no runtime that would compile the game again", flush=True)

    # ---- rollback: the swap fails at each step in turn
    for step in (0, 1, 3, 5):
        root, game = fresh()
        before = tree(game)
        rel = make_release(root / "release", runtime=True)
        code = tool.run(game, "--version", "1.1.0", "--source", rel, env={"MKWMP_UPDATER_FAIL_AT": str(step)})
        expect(f"a swap that fails at step {step}: exit {code}, wanted {ROLLED_BACK}", code == ROLLED_BACK, tool, game)
        expect(f"a swap that fails at step {step}: every file is back", tree(game) == before, tool, game)
        expect("a failed swap leaves no manifest to undo", not (game / ".mkwmp-update/backup/manifest.txt").exists(), tool, game)
    # an interrupted swap (the manifest has steps and no "done"): the next start undoes it first
    root, game = fresh()
    before = tree(game)
    rel = make_release(root / "release", runtime=True)
    expect("interrupted: the first update", tool.run(game, "--version", "1.1.0", "--source", rel) == OK, tool, game)
    manifest = game / ".mkwmp-update/backup/manifest.txt"
    lines = manifest.read_text().splitlines()
    manifest.write_text("\n".join(lines[:-1] + ["R m no/such/step.txt"]) + "\n")   # no "done", and a step that never began
    rel2 = make_release(root / "empty", version="1.0.0", mod_extra={"mkwmp/plugin/mkwmp.dll": b"old plugin " * 100})
    code = tool.run(game, "--version", "1.0.0", "--source", rel2, "--wait-seconds", "5")
    expect(f"interrupted: exit {code}", "an update was interrupted" in log_of(game), tool, game)
    expect("interrupted: the old runtime is back", (game / EXE).read_bytes() == OLD_EXE and (game / "SDL3.dll").read_bytes() == b"sdl old " * 50 and
           not (game / "newlib.dll").exists(), tool, game)
    print(f"  {tool.kind}: rollback (a swap that fails at step 0, 1, 3, 5; an interrupted swap undone at the next start)", flush=True)

    # ---- never while the game runs
    if not tool.sees_processes:
        print(f"  {tool.kind}: (a POSIX shell on Windows does not see the game's process: that part runs on Linux)", flush=True)
    root, game = fresh()
    before = tree(game)
    rel = make_release(root / "release")
    sleeper = subprocess.Popen([sys.executable, "-I", "-c", "import time; time.sleep(120)"])
    try:
        if tool.sees_processes:
            unchanged("the game's process is alive", 0, RUNNING, root, game, before, "--version", "1.1.0", "--source", rel,
                      "--wait-pid", sleeper.pid, "--wait-seconds", "1")
    finally:
        sleeper.kill()
        sleeper.wait()
    code = tool.run(game, "--version", "1.1.0", "--source", rel, "--wait-pid", sleeper.pid, "--wait-seconds", "20")
    expect(f"the game's process ended: exit {code}", code == OK, tool, game)
    # a process running <game>/mkw(.exe), whatever its pid
    root, game = fresh()
    rel = make_release(root / "release")
    stand_in = pathlib.Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32" / "ping.exe" if WINDOWS else pathlib.Path(shutil.which("sleep") or "/bin/sleep")
    if stand_in.exists() and tool.sees_processes:
        shutil.copy(stand_in, game / EXE)
        before = tree(game)
        running = subprocess.Popen([str(game / EXE)] + (["-n", "120", "127.0.0.1"] if WINDOWS else ["120"]),
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
        try:
            time.sleep(0.5)
            if running.poll() is None:
                unchanged("the game's executable runs", 0, RUNNING, root, game, before, "--version", "1.1.0", "--source", rel, "--wait-seconds", "1")
                expect("the wait is logged", "waiting for the game to close" in log_of(game), tool, game)
        finally:
            running.kill()
            running.wait()
        code = tool.run(game, "--version", "1.1.0", "--source", rel, "--wait-seconds", "20")
        expect(f"the game was closed: exit {code}", code == OK, tool, game)
    print(f"  {tool.kind}: never while the game runs (--wait-pid, a process running the game's executable), then it goes in", flush=True)

    # ---- --live (the mod's Update in mkw-recomp's start screen, the C updater): the mod's files at once while the game's
    # executable runs, the outcome in result.txt; an update that also replaces the runtime still waits
    if tool.kind == "c" and stand_in.exists() and tool.sees_processes:
        for runtime in (False, True):
            root, game = fresh()
            rel = make_release(root / "release", runtime=runtime)
            shutil.copy(stand_in, game / EXE)
            running = subprocess.Popen([str(game / EXE)] + (["-n", "120", "127.0.0.1"] if WINDOWS else ["120"]),
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
            try:
                time.sleep(0.5)
                code = tool.run(game, "--version", "1.1.0", "--source", rel, "--live", "--quiet", "--wait-seconds", "1")
                result = (game / ".mkwmp-update/result.txt").read_text() if (game / ".mkwmp-update/result.txt").exists() else ""
                if not runtime:
                    expect(f"--live: exit {code}", code == OK, tool, game)
                    expect("--live: the new mod is in place", '"version": "1.1.0"' in (game / "mods/mkwmp/mod.json").read_text(), tool, game)
                    expect(f"--live: result.txt says so ({result!r})", result.startswith("code=0\nversion=1.1.0\n"), tool, game)
                    expect("--live: logged", "--live: the mod's files are swapped now" in log_of(game), tool, game)
                elif running.poll() is None:
                    expect(f"--live with a runtime: exit {code}", code == RUNNING, tool, game)
                    expect(f"--live with a runtime: result.txt ({result!r})", result.startswith("code=3\n"), tool, game)
            finally:
                running.kill()
                running.wait()
        print(f"  {tool.kind}: --live: the mod's files at once while the game runs, a runtime still waits; result.txt", flush=True)

    # ---- --live with the shell script (Linux: what the mod starts, in the game and in the start screen): no waiting at
    # all, a runtime too (every step is a rename; a running program keeps the files it holds), the outcome in result.txt
    if tool.kind == "sh":
        for runtime in (False, True):
            root, game = fresh()
            rel = make_release(root / "release", runtime=runtime)
            hold = subprocess.Popen([sys.executable, "-I", "-c", "import time; time.sleep(120)"])
            try:
                code = tool.run(game, "--version", "1.1.0", "--source", rel, "--live", "--wait-pid", hold.pid, "--wait-seconds", "1")
                result = (game / ".mkwmp-update/result.txt").read_text() if (game / ".mkwmp-update/result.txt").exists() else ""
                expect(f"sh --live{' with a runtime' if runtime else ''}: exit {code}", code == OK, tool, game)
                expect("sh --live: the new mod is in place", (game / "mods/mkwmp/mod.json").read_bytes() == mod_json("1.1.0"), tool, game)
                expect(f"sh --live: result.txt says so ({result!r})", result == "code=0\nversion=1.1.0\nmessage=\n", tool, game)
                expect("sh --live: logged, never waited", "--live: the files are swapped now" in log_of(game) and
                       "waiting for the game" not in log_of(game), tool, game)
            finally:
                hold.kill()
                hold.wait()
        # a refusal is told in result.txt too, with what the player reads
        root, game = fresh()
        before = tree(game)
        rel = make_release(root / "release", version="0.9.0")
        code = tool.run(game, "--version", "0.9.0", "--source", rel, "--live")
        result = (game / ".mkwmp-update/result.txt").read_text() if (game / ".mkwmp-update/result.txt").exists() else ""
        expect(f"sh --live, an older version: exit {code}, {result!r}", code == VERIFY and
               result == "code=2\nversion=0.9.0\nmessage=The update is older than the installed version. Nothing was changed.\n", tool, game)
        expect("sh --live, an older version: the install changed", tree(game) == before, tool, game)
        print(f"  {tool.kind}: --live: everything at once while the game runs, the runtime too; result.txt", flush=True)

    # ---- --relaunch (after --live, the start screen closes): the game once the process is gone, and nothing while it stays
    if tool.kind == "c" and stand_in.exists() and tool.sees_processes:
        root, game = fresh()
        shutil.copy(stand_in, game / EXE)
        before = tree(game / "mods")
        hold = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"])
        try:
            code = tool.run(game, "--relaunch", "--wait-pid", str(hold.pid), "--wait-seconds", "1", "--quiet")
            expect(f"--relaunch, the process stays: exit {code}", code == RUNNING and "started " not in log_of(game), tool, game)
        finally:
            hold.kill()
            hold.wait()
        code = tool.run(game, "--relaunch", "--wait-pid", str(hold.pid), "--wait-seconds", "5", "--quiet")
        expect(f"--relaunch: exit {code}", code == OK and "--relaunch: started" in log_of(game), tool, game)
        expect("--relaunch changes nothing", tree(game / "mods") == before, tool, game)
        expect("--relaunch without a process", tool.run(game, "--relaunch") == 1, tool, game)
        print(f"  {tool.kind}: --relaunch: the game again once the start screen is gone, never while it is there", flush=True)

    # ---- a portable install: the updater in the mod's folder finds everything from its own place, and replaces itself
    root, game = fresh()
    own = game / "mods/mkwmp" / ("mkwmp-updater.exe" if tool.kind == "c" and WINDOWS else "mkwmp-updater" if tool.kind == "c" else "mkwmp-updater.sh")
    shutil.copy(tool.path, own)
    rel = make_release(root / "release", mod_extra={f"mkwmp/{own.name}": b"the next version's updater"})
    code = tool.run(game, "--version", "1.1.0", "--source", rel, mod_dir=False, path=own)
    expect(f"portable: exit {code}", code == OK and own.read_bytes() == b"the next version's updater" and
           (game / mod / "mod.json").read_bytes() == mod_json("1.1.0"), tool, game)
    expect("portable: the updater that ran is in the backup", (game / ".mkwmp-update/backup/m" / own.name).read_bytes() == tool.path.read_bytes(), tool, game)
    print(f"  {tool.kind}: a portable install (folders from the updater's own place; it replaces itself)", flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--updater", required=True, help="updater.c built for the host with the tests' key")
    ap.add_argument("--shipped", help="updater.c built as it ships (the release key only)")
    ap.add_argument("--sh", help="src/updater/mkwmp-updater.sh (run on a Linux host)")
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        scenarios(Tool("c", args.updater), tmp)
        if args.shipped:
            shipped = Tool("c", args.shipped)
            # the release key, against a signature this repository did not make
            (tmp / "real").mkdir()
            (tmp / "real/SHA256SUMS").write_bytes(REAL_SUMS)
            (tmp / "real/SHA256SUMS.sig").write_bytes(REAL_SIG)
            r = subprocess.run([args.shipped, "--verify-sums", str(tmp / "real/SHA256SUMS"), str(tmp / "real/SHA256SUMS.sig"), "1.6.0"])
            expect("the shipped build verifies MKWMP 1.6.0's signed list", r.returncode == OK)
            r = subprocess.run([args.shipped, "--verify-sums", str(tmp / "real/SHA256SUMS"), str(tmp / "real/SHA256SUMS.sig"), "1.6.1"], stdout=subprocess.DEVNULL)
            expect("... not under another version", r.returncode == VERIFY)
            (tmp / "real/SHA256SUMS").write_bytes(REAL_SUMS.replace(b"3424", b"3425"))
            r = subprocess.run([args.shipped, "--verify-sums", str(tmp / "real/SHA256SUMS"), str(tmp / "real/SHA256SUMS.sig"), "1.6.0"], stdout=subprocess.DEVNULL)
            expect("... not with one digit changed", r.returncode == VERIFY)
            # the build that ships has no key but the release's: a release signed with the tests' key is refused
            game = make_install(tmp / "shipped")
            before = tree(game)
            rel = make_release(tmp / "shipped/release")
            code = shipped.run(game, "--version", "1.1.0", "--source", rel, env={"MKWMP_UPDATER_FAIL_AT": "0"})
            expect(f"the shipped build refuses the tests' key: exit {code}", code == VERIFY and tree(game) == before, shipped, game)
            print("  c: the shipped build verifies MKWMP 1.6.0's own signed list and refuses a release signed by any other key", flush=True)
        if args.sh:
            script = pathlib.Path(args.sh).read_text(encoding="utf-8")
            # the shell script's own Ed25519 check (python3), on any host: the real list, and an edited one
            start, end = script.index("<<'PY'\n") + 7, script.index("\nPY\n")
            (tmp / "verify.py").write_text(script[start:end], encoding="utf-8")
            import base64
            (tmp / "sig.bin").write_bytes(base64.urlsafe_b64decode(REAL_SIG.strip() + b"=="))
            key = script.split('RELEASE_KEYS="')[1].split('"')[0]
            (tmp / "sums").write_bytes(REAL_SUMS)
            r = subprocess.run([sys.executable, "-I", str(tmp / "verify.py"), key, str(tmp / "sums"), str(tmp / "sig.bin")])
            expect("the script's python check verifies MKWMP 1.6.0's signed list", r.returncode == 0)
            (tmp / "sums").write_bytes(REAL_SUMS + b"\n")
            r = subprocess.run([sys.executable, "-I", str(tmp / "verify.py"), key, str(tmp / "sums"), str(tmp / "sig.bin")])
            expect("... and not an edited one", r.returncode == 1)
            r = subprocess.run([sys.executable, "-I", str(tmp / "verify.py"), fake_release.key_pem_body(), str(tmp / "sums"), str(tmp / "sig.bin")])
            expect("... and not with another key", r.returncode == 1)
            print("  sh: the script's own Ed25519 check (python3) verifies MKWMP 1.6.0's signed list, not an edited one", flush=True)
            sh = os.environ.get("MKWMP_TEST_SH") or (None if WINDOWS else shutil.which("sh"))   # MKWMP_TEST_SH: a POSIX sh on Windows
            if not sh:
                print("  sh: the script itself runs on a Linux host only: skipped here", flush=True)
            else:
                # as it ships: the tests' key is refused
                shipped = Tool("sh", args.sh, sh)
                use(shipped)
                game = make_install(tmp / "sh-shipped")
                before = tree(game)
                rel = make_release(tmp / "sh-shipped/release")
                code = shipped.run(game, "--version", "1.1.0", "--source", rel)
                expect(f"the script as it ships refuses the tests' key: exit {code}", code == VERIFY and tree(game) == before, shipped, game)
                # a copy with the tests' key and the failing step, as the test build of the C program has them
                line = f'RELEASE_KEYS="{key}"'
                test = script.replace(line, f'RELEASE_KEYS="{key} {fake_release.key_pem_body()}"').replace("\nTEST_HOOKS=0\n", "\nTEST_HOOKS=1\n")
                expect("the script has the two lines the test changes", line in script and "\nTEST_HOOKS=0\n" in script)
                copy = tmp / "mkwmp-updater-test.sh"
                copy.write_text(test, encoding="utf-8", newline="\n")
                scenarios(Tool("sh", copy, sh), tmp)
    print("test_updater: OK", flush=True)


if __name__ == "__main__":
    main()
