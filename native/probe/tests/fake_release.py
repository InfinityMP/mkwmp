#!/usr/bin/env python3
"""A fake MKWMP release for the tests of the mod's update check and of its updater (work package M11 of
docs/native-ui/PHASE3-MOD-ONLINE.md). Nothing here talks to GitHub or to a real server, and nothing here is signed
by the release key: the tests have a key of their own (SEED below), which only a test build of the updater accepts.

As a module (tests/test_updater.py): the test key, an Ed25519 signature written from RFC 8032 (so the tests need no
package), SHA256SUMS as tools/release/sign_sums.py writes it, and zips.

As a program:
    fake_release.py key                 the test key as the updater's list has keys ("test1:<base64url>")
    fake_release.py pem                 the same key as the shell updater has keys (the body of a PEM block)
    fake_release.py serve <port file>   a release list and a seat status on 127.0.0.1, for tests/test_update.c:
        GET /<scenario>/repos/InfinityMP/MKWRecompMP/releases   the list of that scenario (SCENARIOS)
        GET /min/<version>/seat/v1/status             a seat status with minModVersion (version "none": without)
        GET /hits                                     how many lists were asked for
"""
import base64
import hashlib
import json
import pathlib
import sys
import zipfile

SEED = bytes(range(1, 33))   # the tests' signing key; never a release's

# ---- Ed25519 (RFC 8032, section 6: the reference, slow and plain)
P = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493


def _inv(x):
    return pow(x, P - 2, P)


D = -121665 * _inv(121666) % P
I = pow(2, (P - 1) // 4, P)


def _add(a, b):
    A = (a[1] - a[0]) * (b[1] - b[0]) % P
    B = (a[1] + a[0]) * (b[1] + b[0]) % P
    C = 2 * a[3] * b[3] * D % P
    Dd = 2 * a[2] * b[2] % P
    E, F, G, H = B - A, Dd - C, Dd + C, B + A
    return (E * F % P, G * H % P, F * G % P, E * H % P)


def _mul(s, p):
    q = (0, 1, 1, 0)
    while s > 0:
        if s & 1:
            q = _add(q, p)
        p = _add(p, p)
        s >>= 1
    return q


def _x(y, sign):
    x2 = (y * y - 1) * _inv(D * y * y + 1) % P
    x = pow(x2, (P + 3) // 8, P)
    if (x * x - x2) % P:
        x = x * I % P
    return P - x if (x & 1) != sign else x


_GY = 4 * _inv(5) % P
_GX = _x(_GY, 0)
G = (_GX, _GY, 1, _GX * _GY % P)


def _compress(p):
    zi = _inv(p[2])
    x, y = p[0] * zi % P, p[1] * zi % P
    return (y | ((x & 1) << 255)).to_bytes(32, "little")


def _expand(seed):
    h = hashlib.sha512(seed).digest()
    a = int.from_bytes(h[:32], "little")
    a &= (1 << 254) - 8
    a |= 1 << 254
    return a, h[32:]


def public_key(seed=SEED):
    return _compress(_mul(_expand(seed)[0], G))


def sign(msg, seed=SEED):
    a, prefix = _expand(seed)
    pub = _compress(_mul(a, G))
    r = int.from_bytes(hashlib.sha512(prefix + msg).digest(), "little") % L
    rs = _compress(_mul(r, G))
    h = int.from_bytes(hashlib.sha512(rs + pub + msg).digest(), "little") % L
    return rs + ((r + h * a) % L).to_bytes(32, "little")


def b64url(data):
    return base64.urlsafe_b64encode(data).decode().rstrip("=")


def key_entry():
    return "test1:" + b64url(public_key())


def key_pem_body():
    return base64.b64encode(bytes.fromhex("302a300506032b6570032100") + public_key()).decode()


# ---- a release's files
def write_sums(folder, version, names, seed=SEED):
    """SHA256SUMS and SHA256SUMS.sig over the named files of folder, as tools/release/sign_sums.py."""
    folder = pathlib.Path(folder)
    lines = [f"# mkwmp {version}"]
    for name in names:
        lines.append(f"{hashlib.sha256((folder / name).read_bytes()).hexdigest()}  {name}")
    sums = ("\n".join(lines) + "\n").encode()
    (folder / "SHA256SUMS").write_bytes(sums)
    (folder / "SHA256SUMS.sig").write_bytes((b64url(sign(sums, seed)) + "\n").encode())


def write_zip(path, files):
    """files: name -> bytes, or (bytes, unix mode). Deflated, as a release's zips are (tools/release/make_zips.py)."""
    with zipfile.ZipFile(path, "w") as z:
        for name, data in files.items():
            mode = 0o644
            if isinstance(data, tuple):
                data, mode = data
            info = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED if len(data) > 8 else zipfile.ZIP_STORED
            info.create_system = 3
            info.external_attr = (mode | 0o100000) << 16
            z.writestr(info, data)


# ---- the release list
def _release(tag, body="", assets=(), draft=False, prerelease=False):
    return {"tag_name": tag, "draft": draft, "prerelease": prerelease, "body": body,
            "assets": [{"name": a, "browser_download_url": f"https://example.invalid/{tag}/{a}"} for a in assets]}


def _package(version):
    return [f"mkwmp-mod-{version}.zip", f"mkwmp-{version}-windows-x64.zip", "SHA256SUMS", "SHA256SUMS.sig"]


NOTES = "## What is new\r\n- Faster friends list\r\n- A fix for \"quotes\" and \\ slashes\r\n\r\n---\r\n\r\n## 1.0.5\r\nold notes"
SCENARIOS = {
    # a newer stable release with the mod's package, among everything that must not win
    "newer": [
        _release("v1.0.0", "the first", _package("1.0.0")),
        _release("v1.0.5", "older than the newest", _package("1.0.5")),
        _release("v1.1.0", NOTES, _package("1.1.0")),
        _release("alpha-v1.2.0-rc.1", "a test version", _package("1.2.0-rc.1"), prerelease=True),
        _release("v9.0.0", "a draft", _package("9.0.0"), draft=True),
        _release("v8.0.0", "flagged as a pre-release", _package("8.0.0"), prerelease=True),
        _release("v7.0.0-beta.1", "in no channel", _package("7.0.0-beta.1"), prerelease=True),
        _release("alpha-v6.0.0", "that prefix is for release candidates only", _package("6.0.0")),
        _release("v5.0.0 --source https://example.invalid", "not a version", _package("5.0.0")),
        _release("nightly", "not a version"),
    ],
    "current": [_release("v1.0.0", "the first", _package("1.0.0")), _release("v0.9.0", "older", _package("0.9.0"))],
    # the launcher's releases of today: no package of the mod's own
    "nopackage": [_release("v1.3.0", "launcher only", ["mkwmp-1.3.0-windows-x64.zip", "SHA256SUMS", "SHA256SUMS.sig"])],
    "garbage": {"message": "API rate limit exceeded"},
}


def serve(port_file):
    import http.server

    hits = [0]

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def answer(self, status, body):
            data = json.dumps(body).encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            path = self.path.split("?")[0]
            parts = path.strip("/").split("/")
            if path == "/hits":
                return self.answer(200, {"hits": hits[0]})
            if path.endswith("/repos/InfinityMP/MKWRecompMP/releases") and len(parts) == 5:
                hits[0] += 1
                if parts[0] == "broken":
                    return self.answer(500, {"message": "down"})
                if parts[0] in SCENARIOS:
                    return self.answer(200, SCENARIOS[parts[0]])
            if len(parts) == 5 and parts[0] == "min" and parts[2:] == ["seat", "v1", "status"]:
                status = {"bootId": "b", "name": "Fake", "lobbyEndpoint": "127.0.0.1:1", "voicePort": 0, "seatsTotal": 24,
                          "seated": 0, "queued": 0, "lobbies": {}, "lobbyCa": "x" * 9000}
                if parts[1] != "none":
                    status["minModVersion"] = parts[1]
                return self.answer(200, status)
            self.answer(404, {"message": "Not Found"})

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    pathlib.Path(port_file).write_text(str(server.server_address[1]))
    server.serve_forever()


if __name__ == "__main__":
    if len(sys.argv) == 2 and sys.argv[1] == "key":
        print(key_entry())
    elif len(sys.argv) == 2 and sys.argv[1] == "pem":
        print(key_pem_body())
    elif len(sys.argv) == 3 and sys.argv[1] == "serve":
        serve(sys.argv[2])
    else:
        sys.exit(__doc__)
