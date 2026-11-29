#!/usr/bin/env python3
"""Copy mkw-recomp's plugin headers into src/ as the mod builds against them.

    python vendor_headers.py <mkw-recomp checkout>

Writes src/mkw_plugin.h (the plugin API) and src/mkw_ui.h (its "ui" extension) from runtime/plugin/ of the checkout
(MKWMP's fork, anarqz/mkw-recomp), each under one line that names the commit it was taken at; the rest of the file is
the fork's, byte for byte. Refuses a header with uncommitted changes: the line would name a commit that is not it.
"""
import pathlib
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
HEADERS = ["mkw_plugin.h", "mkw_ui.h"]
MARK = "// Vendored from mkw-recomp "


def git(repo, *args):
    exe = shutil.which("git") or "git"   # by its full path: on Windows git may be a .cmd
    return subprocess.run([exe, "-C", str(repo), *args], capture_output=True, text=True, encoding="utf-8",
                          check=True).stdout.strip()


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    repo = pathlib.Path(sys.argv[1]).resolve()
    head = git(repo, "rev-parse", "--short=12", "HEAD")
    branch = git(repo, "rev-parse", "--abbrev-ref", "HEAD")
    for name in HEADERS:
        rel = f"runtime/plugin/{name}"
        if git(repo, "status", "--porcelain", "--", rel):
            sys.exit(f"vendor_headers.py: {rel} has uncommitted changes in {repo}")
        last = git(repo, "log", "-1", "--format=%h %ad", "--date=short", "--", rel)
        text = git(repo, "show", f"HEAD:{rel}") + "\n"
        line = (f"{MARK}(anarqz/mkw-recomp, branch {branch}) at {head}: {rel}, last changed in {last}. "
                f"Not edited here: native/probe/vendor_headers.py writes it.\n")
        (HERE / "src" / name).write_bytes((line + text).encode("utf-8"))
        print(f"src/{name}: {rel} at {head} (last changed in {last})")


if __name__ == "__main__":
    main()
