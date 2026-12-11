"""Assemble the release's two zips (run by release.sh publish).

    python tools/release/make_zips.py <version> <dir>

<dir> holds the draft's working file mkwmp-mod-build.zip (tools/release/windows.ps1: the mod's package as
native/probe/build_plugin.py --package makes it) and the two servers release.sh draft built, `server` (Linux, static)
and `server.exe` (Windows). Writes into it:

  mkwmp-mod-<version>.zip               the MKWMP mod for mkw-recomp, byte for byte the working file, checked:
    mkwmp/mod.json, mkwmp/plugin/...    everything under mkwmp/ (extracted into mkw-recomp's mods/ folder: the
                                        player's guide is docs/MKW-RECOMP.md), mod.json naming <version>. It is also
                                        what the mod's own updater downloads.

  mkwmp-server-<version>.zip            the server, flat (no top folder):
    server                              Linux x86-64, static (mode 755)
    server.exe                          Windows x86-64
    LICENSE, NOTICE.md, licenses/, README.txt

With SHA256SUMS and SHA256SUMS.sig (sign_sums.py over these two zips) they are the whole release: nothing loose.
"""

import io
import json
import pathlib
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
HERE = pathlib.Path(__file__).resolve().parent
WORK = "mkwmp-mod-build.zip"
SERVERS = {"server": b"\x7fELF", "server.exe": b"MZ"}
SERVER_README = """mkwmp server {version}: the whole MKWRecompMP server in one program (server on Linux, server.exe on Windows).
Setup and options: https://github.com/InfinityMP/MKWRecompMP/blob/main/docs/HOSTING.md
On a Linux server, one command sets it up:
  curl -fsSL https://raw.githubusercontent.com/InfinityMP/MKWRecompMP/main/deploy/deploy-mkwmp-server.sh | sudo bash
"""


def add(z, arc, data, exe=False, top=""):
    info = zipfile.ZipInfo(f"{top}{arc}", date_time=(2026, 1, 1, 0, 0, 0))
    info.compress_type = zipfile.ZIP_DEFLATED
    info.create_system = 3  # unix, so the mode below is honoured
    info.external_attr = ((0o755 if exe else 0o644) | 0o100000) << 16
    z.writestr(info, data)


def release_licenses(z, top):
    for lic in sorted((HERE / "licenses").iterdir()):
        add(z, f"licenses/{lic.name}", lic.read_bytes(), top=top)


def server_zip(version, folder):
    bins = {}
    for name, magic in SERVERS.items():
        path = folder / name
        if not path.is_file():
            sys.exit(f"no {path}: release.sh draft builds the servers (rust/target/<target>/release/{name})")
        data = path.read_bytes()
        if data[: len(magic)] != magic:
            sys.exit(f"{path} is not a {'Linux' if name == 'server' else 'Windows'} executable")
        bins[name] = data
    out = folder / f"mkwmp-server-{version}.zip"
    with zipfile.ZipFile(out, "w") as z:
        for name, data in bins.items():
            add(z, name, data, exe=True)
        add(z, "LICENSE", (ROOT / "LICENSE").read_bytes())
        add(z, "NOTICE.md", (ROOT / "NOTICE.md").read_bytes())
        release_licenses(z, "")
        add(z, "README.txt", SERVER_README.format(version=version).encode())
    return out


def mod_zip(version, folder):
    """The mod as its asset: the working file, unchanged, checked to be the mod's layout and this version."""
    work = folder / WORK
    if not work.is_file():
        sys.exit(f"no {work}: tools/release/windows.ps1 uploads it to the draft")
    data = work.read_bytes()
    with zipfile.ZipFile(io.BytesIO(data)) as zf:
        names = zf.namelist()
        for name in names:
            parts = pathlib.PurePosixPath(name).parts
            if name.startswith("/") or "\\" in name or ":" in name or any(p in ("", ".", "..") for p in parts):
                sys.exit(f"{WORK}: unsafe path {name!r}")
        if "mkwmp/mod.json" not in names or any(not n.startswith("mkwmp/") for n in names):
            sys.exit(f"{WORK} is not the mod's package (mkwmp/mod.json, everything under mkwmp/)")
        if not any(n.startswith("mkwmp/plugin/") for n in names):
            sys.exit(f"{WORK} has no mkwmp/plugin/: no plugin library was packaged")
        said = json.loads(zf.read("mkwmp/mod.json")).get("version")
        if said != version:
            sys.exit(f"{WORK}: mod.json says version {said!r}, not {version}")
    out = folder / f"mkwmp-mod-{version}.zip"
    out.write_bytes(data)
    return out


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    version, folder = sys.argv[1], pathlib.Path(sys.argv[2]).resolve()
    print(server_zip(version, folder).name)
    print(mod_zip(version, folder).name)


if __name__ == "__main__":
    main()
