#!/usr/bin/env python3
"""tests/test_identity.c against real servers of this repository, all on 127.0.0.1 with free ports and a temporary
folder: an Identity Provider (`server identity`), an MKWMP server that trusts it and one with its own accounts (`server
seat`).

  cargo build --manifest-path rust/Cargo.toml
  python native/probe/tests/test_identity.py [--zig ZIG] [--server rust/target/debug/server.exe]
"""
import argparse
import os
import pathlib
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent.parent
sys.path.insert(0, str(HERE.parent))
from build import CORE_FLAGS, source  # noqa: E402
import build_plugin as bp  # noqa: E402

# a fixed test key (`server keygen t1`), as in rust/mkwmp/tests/lobby_smoke.rs
KEY, PUBLIC = "G7pdXMxFuREdTbldNlub-3RQ2ihATuJMBrfdG9Tx7AY", "t1:ffHoVXEaR0CTOos3YCcffxs6uVsmPT7Vp2y3zcI025w"


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def seat_config(folder, name, port, identity):
    cfg = folder / f"{name}.toml"
    cfg.write_text(f"""[server]
name = "{name}"
bind = "127.0.0.1:0"
[seats]
capacity = 4
bind = "127.0.0.1:{port}"
lobby_endpoint = "127.0.0.1:8905"
[registry]
file = "{name}.db"
[ticket]
kid = "t1"
private_key_file = "seat.key"
public_keys = ["{PUBLIC}"]
[lobby]
[announce]
endpoint = "http://127.0.0.1:{port}"
key_file = "{name}-beholder.key"
[tls]
cert = "cert.pem"
key = "key.pem"
""" + (f'[identity]\nurl = "{identity}"\n' if identity else ""), encoding="utf-8")
    return cfg


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--zig", default="zig")
    windows = os.name == "nt"
    ap.add_argument("--server", default=str(ROOT / "rust/target/debug" / ("server.exe" if windows else "server")))
    args = ap.parse_args()
    out = bp.OUT / "test-identity"
    out.mkdir(parents=True, exist_ok=True)
    exe = out / ("test_identity.exe" if windows else "test_identity")
    sources = bp.NATIVE_UI + bp.NATIVE_UI_NEEDS + (bp.NATIVE_UI_NEEDS_WIN if windows else bp.NATIVE_UI_NEEDS_POSIX)
    sources += [s for s in ("seatd.c", "seat.c", "config.c", "launcher.c", "notify.c") if s not in sources]
    subprocess.run([args.zig, "cc", "-target", "x86_64-windows-gnu" if windows else "x86_64-linux-gnu", "-O1", "-Wall",
                    "-Wextra", "-Werror", *CORE_FLAGS, "-o", str(exe), str(HERE / "test_identity.c"),
                    str(HERE / "fake_ui.c"), str(HERE / "stub_rtapi.c"), *[source(s) for s in sources],
                    *(bp.NATIVE_UI_LIBS_WIN if windows else bp.NATIVE_UI_LIBS_POSIX)], check=True)
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        tmp = pathlib.Path(tmp)
        (tmp / "seat.key").write_text(KEY + "\n")
        idp_port, trusting, own = free_port(), free_port(), free_port()
        idp = f"http://127.0.0.1:{idp_port}"
        (tmp / "identity.toml").write_text(f"""[identity]
name = "Test Accounts"
bind = "127.0.0.1:{idp_port}"
public_url = "{idp}"
[token]
kid = "t1"
private_key_file = "seat.key"
[registry]
file = "identity.db"
""", encoding="utf-8")
        calls = [(["identity", "identity.toml"], f"{idp}/identity/v1/status"),
                 (["seat", seat_config(tmp, "trusting", trusting, idp).name], f"http://127.0.0.1:{trusting}/seat/v1/status"),
                 (["seat", seat_config(tmp, "own", own, None).name], f"http://127.0.0.1:{own}/seat/v1/status")]
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        servers, logs = [], []
        failed = 1
        try:
            for call, url in calls:
                log = open(tmp / (call[1] + ".log"), "wb")
                logs.append(log)
                servers.append(subprocess.Popen([args.server, *call], cwd=tmp, stdout=log, stderr=log))
                for _ in range(200):
                    try:
                        opener.open(url, timeout=2).read()
                        break
                    except OSError:
                        if servers[-1].poll() is not None:
                            sys.exit(f"{call}: ended\n" + pathlib.Path(log.name).read_text(errors="replace"))
                        time.sleep(0.05)
                else:
                    sys.exit(f"{call}: no answer at {url}")
            home = tmp / "home"
            home.mkdir()
            env = bp.test_env(str(tmp))
            failed = subprocess.run([str(exe), f"http://127.0.0.1:{trusting}", idp, f"http://127.0.0.1:{own}", str(home)],
                                    env=env).returncode
        finally:
            for s in servers:
                s.kill()
                s.wait()
            for log in logs:
                log.close()
                if failed:
                    print("----", log.name, pathlib.Path(log.name).read_text(errors="replace")[-3000:], sep="\n")
    sys.exit(failed)


if __name__ == "__main__":
    main()
