#!/usr/bin/env python3
"""The mod as a built-in plugin of a host that links it into its own executable (the PS5 port of the game, README:
a static recomp whose runtime carries
mkw-recomp's plugin API, and which loads no libraries on the console).

    python build_builtin.py [--version X.Y.Z] [--check] [--zig PATH]

The host builds the mod into its executable from this folder (`tools/build/build.py --target ps5 --plugin
<this folder>`, its runtime/plugin/README.md). What it compiles is said by builtin-plugin.json, which this
script writes from build_plugin.py's lists, so a new source of the plugin is picked up here too:

  - the plugin's sources (core, PLUGIN_ONLY, the backend), compiled with MKWMP_BUILTIN=1: the runtime's settings
    are MKWMP_* there (hacks.c, overlay.c) and the mod updates with the title, not by itself (online/update.c);
  - no in-game overlay of the mod's own (its C++ and its #embed fonts: ingame_none.c answers "no overlay"), no Wine
    controller fix, no camera or voice library (plat_dl_open answers NULL on the console);
  - the platform: plat_net_posix.c for sockets, and for the PS5 plat_ps5.c (no /proc, no dlopen), plat_secret_ps5.c
    (random bytes, files, the console's browser), plat_http_ps5.c and plat_tls_mbedtls.c (HTTPS and the ghost
    transfers' TLS over mbedTLS, with Mozilla's roots embedded: the console gives a homebrew title neither).

It also fetches what the PS5 build compiles but this repository does not carry, each pinned by its SHA-256, into
build/builtin/ (ignored by git): mbedTLS (Apache-2.0) and curl's extract of Mozilla's CA roots (MPL-2.0), turned
into build/builtin/gen/cacert.c.

--check compiles every source of the PS5 list with zig cc for x86_64-freebsd (the PS5 runs a FreeBSD-derived kernel
and its payload SDK a FreeBSD libc): a quick test that nothing Linux- or Windows-only slipped in. The real build is
the host's, with its PS5 toolchain.
"""
import argparse
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tarfile
import urllib.request

HERE = pathlib.Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE))
from build import INCLUDES, PRODUCT, source  # noqa: E402
from build_plugin import BACKEND, PLUGIN_ONLY, core  # noqa: E402
from modcore import product_defines  # noqa: E402

SRC = HERE / "src"
OUT = HERE / "build" / "builtin"
MANIFEST = HERE / "builtin-plugin.json"

MBEDTLS = ("3.6.8", "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2",
           "bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b")
CACERT = ("2026-11-05", "https://curl.se/ca/cacert-2026-11-05.pem",
          "427c064216761a1e72a8b30f0d954d08cb6e4435a82091fb865afd20c8497285")

# PLUGIN_ONLY files the console build leaves out, and why (winepad.c stays, a no-op outside Wine)
NOT_BUILT_IN = {
    # Options > Support's bug report (a zip on the Desktop, opened in its folder): a PC's; page_support.c and
    # backend_plugin.c leave it out under MKWMP_BUILTIN, and the console has no plat_files_*.c
    "online/bugreport.c": "the bug report is a PC's",
}
COMMON = ["plat_net_posix.c", "ingame_none.c"]
PS5 = ["plat_ps5.c", "plat_secret_ps5.c", "plat_http_ps5.c", "http_parse.c", "plat_tls_mbedtls.c"]
LINUX = ["plat_posix.c", "plat_http_posix.c", "plat_tls_posix.c", "plat_secret_posix.c"]


def fetch(url, sha256, dest):
    """dest, downloaded once and checked; a file that does not match is fetched again, then refused."""
    if dest.is_file() and hashlib.sha256(dest.read_bytes()).hexdigest() == sha256:
        return dest
    dest.parent.mkdir(parents=True, exist_ok=True)
    print("fetching", url, flush=True)
    with urllib.request.urlopen(url, timeout=60) as r:
        data = r.read()
    got = hashlib.sha256(data).hexdigest()
    if got != sha256:
        sys.exit(f"{url}: sha256 {got}, expected {sha256}")
    dest.write_bytes(data)
    return dest


def mbedtls_dir():
    version, url, sha = MBEDTLS
    root = OUT / f"mbedtls-{version}"
    if not (root / "library" / "ssl_tls.c").is_file():
        archive = fetch(url, sha, OUT / "dl" / pathlib.Path(url).name)
        with tarfile.open(archive, "r:bz2") as t:
            t.extractall(OUT, filter="data")
    return root


def cacert_c():
    """The roots as one C string, PEM as curl publishes it (mbedtls_x509_crt_parse takes the whole bundle)."""
    date, url, sha = CACERT
    pem = fetch(url, sha, OUT / "dl" / f"cacert-{date}.pem").read_bytes().decode("utf-8")
    # only the certificates themselves (base64, ASCII): the bundle's comment lines name each root in UTF-8
    certs, inside = [], False
    for ln in pem.splitlines():
        inside = inside or ln == "-----BEGIN CERTIFICATE-----"
        if inside:
            certs.append(ln)
        inside = inside and ln != "-----END CERTIFICATE-----"
    if len(certs) < 100 or not all(ln.isascii() for ln in certs):
        sys.exit(f"{url}: not a PEM bundle")
    lines = [f"// Generated by build_builtin.py: curl's extract of Mozilla's CA roots of {date} (MPL-2.0),",
             f"// {url}, sha256 {sha}.", "#include <stddef.h>", "const char mkwmp_cacert_pem[] ="]
    lines += ['    "' + ln + '\\n"' for ln in certs]
    lines += ["    ;", "const size_t mkwmp_cacert_pem_size = sizeof mkwmp_cacert_pem;   // with the NUL, as mbedTLS wants", ""]
    out = OUT / "gen" / "cacert.c"
    out.parent.mkdir(parents=True, exist_ok=True)
    text = "\n".join(lines)
    if not out.is_file() or out.read_text() != text:
        out.write_text(text)
    return out


def sources():
    plugin = [s for s in PLUGIN_ONLY if s not in NOT_BUILT_IN]
    return core() + plugin + [BACKEND] + COMMON


def rel(p):
    """p from this folder: the shared mod core's files are under ../../npln/mod-core/src."""
    return pathlib.Path(os.path.relpath(p, HERE)).as_posix()


def manifest(version, mbedtls):
    common = [rel(source(s)) for s in sources()]
    for s in common + [rel(source(s)) for s in PS5 + LINUX]:
        if not (HERE / s).is_file():
            sys.exit(f"build_builtin.py: {s} is missing")
    return {
        "name": "mkwmp",
        "init": "mkw_plugin_init",
        "ui_init": "mkw_ui_init",   # the mod's pages, drawn by the host's runtime (mkw_ui.h, the "ui" extension)
        "sources": common,
        "include": ["src", "src/online", "src/ui"] + [rel(i) for i in INCLUDES],
        "defines": ["MKWMP_BUILTIN=1", "NPLN_BUILTIN=1", f'MKWMP_VERSION="{version}"']
                   + [d.removeprefix("-D") for d in product_defines(**PRODUCT)],
        "cflags": ["-Wno-unused-parameter"],
        "targets": {
            "ps5": {
                "sources": [rel(source(s)) for s in PS5] + [rel(OUT / "gen" / "cacert.c"), rel(mbedtls) + "/library/*.c"],
                "include": [rel(mbedtls) + "/include"],
                # entropy from the console's generator (plat_tls_mbedtls.c mbedtls_hardware_poll): no /dev/urandom asked
                "defines": ["MBEDTLS_CONFIG_FILE=\"mkwmp_mbedtls_config.h\""],
            },
            "linux": {"sources": [rel(source(s)) for s in LINUX]},
        },
    }


def check(zig, m):
    """Every PS5 source compiled for x86_64-freebsd (syntax and types; nothing is linked)."""
    import glob
    t = m["targets"]["ps5"]
    files = []
    for g in m["sources"] + t["sources"]:
        files += sorted(glob.glob(str(HERE / g)))
    flags = (["-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-fvisibility=hidden"]
             + [f"-I{HERE / d}" for d in m["include"] + t["include"]]
             + [f"-D{d}" for d in m["defines"] + t["defines"]]
             + ["-Dmkw_plugin_init=mkwmp_plugin_mkwmp_init", "-Dmkw_ui_init=mkwmp_plugin_mkwmp_ui_init"])
    obj = OUT / "check"
    obj.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, ZIG_GLOBAL_CACHE_DIR=str(OUT / "zig-cache"), ZIG_LOCAL_CACHE_DIR=str(OUT / "zig-cache"))
    bad = 0
    for f in files:
        third_party = "mbedtls-" in f
        cmd = [zig, "cc", "-target", "x86_64-freebsd", "-c"] + (
            [x for x in flags if x not in ("-Wextra", "-Werror")] if third_party else flags
        ) + ["-o", str(obj / (pathlib.Path(f).stem + ".o")), f]
        r = subprocess.run(cmd, env=env, capture_output=True, text=True)
        if r.returncode:
            bad += 1
            print(f"FAIL {rel(f)}\n{r.stderr.strip()}\n", flush=True)
    print(f"checked {len(files)} sources for x86_64-freebsd: {bad} failed")
    if bad:
        return False
    # then linked, with a main standing in for the host's plugin table: a function the list misses, or one FreeBSD's
    # libc lacks, is an undefined symbol here (the console's libc may lack more: its link is the real test)
    main_c = obj / "stub_main.c"
    main_c.write_text("int mkwmp_plugin_mkwmp_init(const void *api, unsigned version, const char **message);\n"
                      "int mkwmp_plugin_mkwmp_ui_init(const void *ui, unsigned version, const char **message);\n"
                      "int main(void) { return mkwmp_plugin_mkwmp_init(0, 0, 0) + mkwmp_plugin_mkwmp_ui_init(0, 0, 0); }\n"
                      # the console's own system libraries, which FreeBSD has not (the title links them from the SDK)
                      "int sceSystemServiceLaunchWebBrowser(const char *uri, void *param) { (void)uri, (void)param; return -1; }\n"
                      "int sceNetInit(void) { return 0; }\n"
                      "int sceNetPoolCreate(const char *n, int s, int f) { (void)n, (void)s, (void)f; return -1; }\n"
                      "int sceNetResolverCreate(const char *n, int m, int f) { (void)n, (void)m, (void)f; return -1; }\n"
                      "struct in_addr;\n"
                      "int sceNetResolverStartNtoa(int r, const char *h, struct in_addr *a, int t, int n, int f)"
                      " { (void)r, (void)h, (void)a, (void)t, (void)n, (void)f; return -1; }\n"
                      "int sceNetResolverDestroy(int r) { (void)r; return 0; }\n")
    r = subprocess.run([zig, "cc", "-target", "x86_64-freebsd", "-no-pie", "-o", str(obj / "linked"), str(main_c)]
                       + [str(obj / (pathlib.Path(f).stem + ".o")) for f in files] + ["-lpthread"],
                       env=env, capture_output=True, text=True)
    if r.returncode:
        print(r.stderr.strip())
    print("linked for x86_64-freebsd:", "ok" if not r.returncode else "FAILED")
    return not r.returncode


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", default="dev")
    ap.add_argument("--check", action="store_true", help="compile the PS5 list for x86_64-freebsd with zig cc")
    ap.add_argument("--zig", default=None)
    args = ap.parse_args()
    mbedtls = mbedtls_dir()
    cacert_c()
    m = manifest(args.version, mbedtls)
    text = json.dumps(m, indent=2) + "\n"
    if not MANIFEST.is_file() or MANIFEST.read_text() != text:
        MANIFEST.write_text(text)
        print("wrote", MANIFEST)
    if args.check:
        zig = args.zig or shutil.which("zig")
        if not zig:
            sys.exit("zig not found (Zig 0.15)")
        sys.exit(0 if check(zig, m) else 1)


if __name__ == "__main__":
    main()
