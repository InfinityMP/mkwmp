"""A fake of the account provider of docs/contracts/NEXTENDO_API.md (sections 1 and 6) for the mod's own sign-in
(src/online/nextendo_auth.c, nx_friends.c, nx_avatars.c): OAuth 2.0 with PKCE S256 for a public client, a refresh token
that rotates (the one used is dead at once), the game token, the network answer, the online check, friends, presence,
blocked players, players met, pictures and the live status, in memory, over plain HTTP on 127.0.0.1. Used by
build_plugin.py --test-ui (tests/test_nx_account.c). Nothing here is the real service, and no test contacts that one.

    python fake_nextendo.py PORTFILE      writes the port it listens on into PORTFILE, serves until killed

The browser is the test: GET /api/oauth/authorize answers 302 to the redirect address as the real one does after the
player allowed it; with `&fake=json` it answers 200 {"redirect": ...} instead (a client that follows no redirects),
with `&fake=deny` the redirect carries error=access_denied.

For the test's eyes and hands (never part of the contract):
    GET  /fake/state     what happened: calls per path, the refresh token that is good now, the presence last said,
                         the tokens revoked, whether a picture was ever asked for with an Authorization header
    POST /fake/control   {"expire_access": true}             every access token is dead from now on
                         {"online": {"allow": false, "reason": "unverified"}}
                         {"limit": "/api/friends", "retry_after": 120}   the next call of that path answers 429
                         {"presence": {"1002": 2}}           a friend's status
                         {"request_from": 1006}              someone asks to be a friend
                         {"avatar": {"1002": "icon-b"}}      a friend chose another picture
"""
import base64
import hashlib
import json
import secrets
import sys
import threading
import struct
import urllib.parse
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

CLIENT = "nxc_n38IaT09cMAh"
SCOPES = "identity friends presence game.matchmaking"
TITLE = "0400c3f00006e000"
LOCK = threading.Lock()
CA = "-----BEGIN CERTIFICATE-----\r\nMIIBfakeFAKEfake\r\n-----END CERTIFICATE-----\r\n\r\n"

# who exists: the player who signs in (1001) and the people around them
PEOPLE = {
    1001: {"username": "bia", "name": "Bia", "friend_code": "SW-1111-2222-3333", "nsa": "00000000000003e9"},
    1002: {"username": "luna", "name": "Luna", "friend_code": "SW-2222-3333-4444", "nsa": "A1B2C3D4E5F60708"},
    1003: {"username": "rafa", "name": "Rafa", "friend_code": "SW-3333-4444-5555", "nsa": "0000000000000bbb"},
    1004: {"username": "zed", "name": "Zed", "friend_code": "SW-4444-5555-6666"},
    1005: {"username": "dani", "name": "Dani", "friend_code": "SW-5555-6666-7777"},
    1006: {"username": "kai", "name": "Kai", "friend_code": "SW-6666-7777-8888"},
    1007: {"username": "old", "name": "Old", "friend_code": "SW-7777-8888-9999"},
}
FRIENDS = [1002, 1003]          # of 1001
REQUESTS = [1004]               # they asked 1001
SENT = []                       # 1001 asked them
BLOCKED = [1007]
RECENT = [1005, 1002, 1007]
PRESENCE = {1002: 1, 1003: 0}   # status of the friends
AVATAR = {1002: "icon-a", 1003: "icon-c", 1004: "icon-d"}
FAVORITE = set()

CODES = {}          # code -> {challenge, redirect}
ACCESS = set()      # the access tokens that are good
REFRESH = [None]    # the one refresh token that is good
NEX = set()
ONLINE = {"allow": True, "reason": ""}
LIMITS = {}         # path -> retry_after, for its next call
STATE = {"calls": {}, "presence": None, "revoked": [], "avatar_auth": 0, "refreshes": 0, "dead_refresh_tries": 0}


def make_png(total):
    """A real 8x8 PNG (RGB gradient) of exactly `total` bytes: a text chunk pads it, so every picture weighs the same."""
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    rows = b"".join(b"\x00" + bytes(v for x in range(8) for v in (x * 30, y * 30, 128)) for y in range(8))
    head = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows))
    pad = total - len(head) - 12 - 12   # the text chunk and IEND
    assert pad >= 5
    return head + chunk(b"tEXt", b"pad\x00" + b"x" * (pad - 4)) + chunk(b"IEND", b"")


PNG = make_png(1988)


def b64url(raw):
    return base64.urlsafe_b64encode(raw).rstrip(b"=").decode()


def entry(pid, friend=False):
    p = PEOPLE[pid]
    e = {"pid": pid if pid % 2 else str(pid), "name": p["name"], "username": p["username"], "friend_code": p["friend_code"],
         "color": "#3AF", "avatar": AVATAR.get(pid, "")}
    if "nsa" in p:
        e["nsa"] = p["nsa"]
    if friend:
        status = PRESENCE.get(pid, 0)
        e["presence"] = {"status": status}
        if status >= 2:
            e["presence"].update({"app_id": TITLE.upper(), "title": "Some Kart World Game", "app_detail": "Online"})
        e["favorite"] = pid in FAVORITE
    return e


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def send(self, status, body=None, headers=None, raw=None, kind="application/json"):
        data = raw if raw is not None else b"" if body is None else json.dumps(body).encode()
        self.send_response(status)
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        if data:
            self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)
        self.close_connection = True

    def raw_body(self):
        return self.rfile.read(int(self.headers.get("Content-Length") or 0))

    def json_body(self):
        try:
            return json.loads(self.raw_body() or b"{}")
        except ValueError:
            return {}

    def bearer(self):
        a = self.headers.get("Authorization") or ""
        return a[7:] if a.startswith("Bearer ") else ""

    def route(self, method):
        url = urllib.parse.urlsplit(self.path)
        path, query = url.path, dict(urllib.parse.parse_qsl(url.query, keep_blank_values=True))
        with LOCK:
            STATE["calls"][path] = STATE["calls"].get(path, 0) + 1
            if path in LIMITS:
                return self.send(429, {"error": "rate_limited"}, {"Retry-After": str(LIMITS.pop(path))})
            if path.startswith("/fake/"):
                return self.fake(method, path)
            if path == "/api/oauth/authorize" and method == "GET":
                return self.authorize(query)
            if path == "/api/oauth/token" and method == "POST":
                return self.token()
            if path == "/api/oauth/revoke" and method == "POST":
                form = dict(urllib.parse.parse_qsl(self.raw_body().decode()))
                STATE["revoked"].append(form.get("token", ""))
                if form.get("token") == REFRESH[0]:
                    REFRESH[0] = None
                    ACCESS.clear()
                return self.send(200, {})
            if path == "/api/avatar" and method == "GET":   # public: no sign-in
                if self.headers.get("Authorization"):
                    STATE["avatar_auth"] += 1
                pid = int(query.get("pid") or 0)
                if pid == 1004:
                    return self.send(404, {"error": "none"})
                if pid == 1003:   # not a picture, whatever it is called
                    return self.send(200, raw=b"<html>" + b"x" * 64, kind="image/jpeg")
                if pid == 1001:   # the player's own: a picture that decodes (the others are JPEG headers that do not)
                    return self.send(200, raw=PNG, kind="image/png", headers={"Cache-Control": "public, max-age=300"})
                seed = (AVATAR.get(pid, "") + str(pid)).encode()
                return self.send(200, raw=b"\xff\xd8\xff\xe0" + hashlib.sha256(seed).digest() * 62, kind="image/jpeg",
                                 headers={"Cache-Control": "public, max-age=300"})
            if path == "/api/online-status" and method == "GET":   # asked with the game token
                if self.bearer() not in NEX:
                    return self.send(401, {"error": "invalid_token"})
                return self.send(200, dict(ONLINE))
            if self.bearer() not in ACCESS:
                return self.send(401, {"error": "invalid_token"})
            return self.account(method, path)

    def fake(self, method, path):
        if path == "/fake/state":
            return self.send(200, dict(STATE, refresh=REFRESH[0], friends=list(FRIENDS), requests=list(REQUESTS),
                                       sent=list(SENT), blocked=list(BLOCKED), favorite=sorted(FAVORITE)))
        c = self.json_body()
        if c.get("expire_access"):
            ACCESS.clear()
        if "online" in c:
            ONLINE.update(c["online"])
        if "limit" in c:
            LIMITS[c["limit"]] = int(c.get("retry_after", 60))
        for pid, status in (c.get("presence") or {}).items():
            PRESENCE[int(pid)] = status
        if "request_from" in c and c["request_from"] not in REQUESTS:
            REQUESTS.append(c["request_from"])
        for pid, icon in (c.get("avatar") or {}).items():
            AVATAR[int(pid)] = icon
        return self.send(200, {})

    def authorize(self, q):
        redirect = q.get("redirect_uri", "")
        ok = (q.get("response_type") == "code" and q.get("client_id") == CLIENT and q.get("code_challenge_method") == "S256"
              and q.get("scope") == SCOPES and len(q.get("code_challenge", "")) == 43 and q.get("state")
              and redirect.startswith("http://127.0.0.1:") and redirect.endswith("/callback"))
        if not ok:
            return self.send(400, {"error": "invalid_request"})
        if q.get("fake") == "deny":
            back = redirect + "?" + urllib.parse.urlencode({"error": "access_denied", "state": q["state"]})
        else:
            code = "c/" + secrets.token_urlsafe(24)   # a slash: the client must percent-decode it
            CODES[code] = {"challenge": q["code_challenge"], "redirect": redirect}
            back = redirect + "?" + urllib.parse.urlencode({"code": code, "state": q["state"]})
        if q.get("fake") in ("json", "deny"):
            return self.send(200, {"redirect": back})
        return self.send(302, None, {"Location": back})

    def grant(self):
        access, REFRESH[0] = "at_" + secrets.token_urlsafe(400), "rt_" + secrets.token_urlsafe(48)   # longer than 300
        ACCESS.add(access)
        return self.send(200, {"access_token": access, "refresh_token": REFRESH[0], "expires_in": 3600, "scope": SCOPES,
                               "token_type": "Bearer"})

    def token(self):
        if "application/x-www-form-urlencoded" not in (self.headers.get("Content-Type") or ""):
            return self.send(415, {"error": "form"})
        form = dict(urllib.parse.parse_qsl(self.raw_body().decode()))
        if form.get("client_id") != CLIENT:
            return self.send(400, {"error": "invalid_client"})
        if form.get("grant_type") == "authorization_code":
            code = CODES.pop(form.get("code", ""), None)   # one use
            verifier = form.get("code_verifier", "")
            if (not code or code["redirect"] != form.get("redirect_uri") or not 43 <= len(verifier) <= 128
                    or b64url(hashlib.sha256(verifier.encode("ascii")).digest()) != code["challenge"]):
                return self.send(400, {"error": "invalid_grant"})
            return self.grant()
        if form.get("grant_type") == "refresh_token":
            if not REFRESH[0] or form.get("refresh_token") != REFRESH[0]:
                STATE["dead_refresh_tries"] += 1
                return self.send(400, {"error": "invalid_grant"})
            STATE["refreshes"] += 1
            return self.grant()   # the one used is dead from here on
        return self.send(400, {"error": "unsupported_grant_type"})

    def account(self, method, path):
        me = PEOPLE[1001]
        if path == "/api/oauth/userinfo":
            return self.send(200, {"pid": 1001, "username": me["username"], "friend_code": me["friend_code"],
                                   "display_name": me["name"], "nsa": me["nsa"]})
        if path == "/api/nex-token" and method == "POST":
            nx = "nx2" + secrets.token_hex(40)
            NEX.add(nx)
            return self.send(200, {"nex_token": nx, "pid": "1001", "friend_code": me["friend_code"],
                                   "username": me["username"], "expires_in": 86400})
        if path == "/api/developers/network-config":
            return self.send(200, {"server_host": "nex.fake.test", "nat_host": "nat.fake.test", "npln": {}, "ca_pem": CA})
        if path == "/api/friends" and method == "GET":
            return self.send(200, {"friends": [entry(p, True) for p in FRIENDS] + [{"name": "no pid"}],
                                   "requests": [entry(p) for p in REQUESTS], "sent": [entry(p) for p in SENT]})
        if path == "/api/friends/blocked":
            return self.send(200, {"blocked": [entry(p) for p in BLOCKED]})
        if path == "/api/recent-players":
            return self.send(200, {"players": [entry(p) for p in RECENT]})
        if path == "/api/status/live":
            return self.send(200, {"updated": 1, "games": [
                {"titles": ["0100000000000000"], "lobbies": [{"count": 40}]},
                {"titles": [TITLE.upper()], "lobbies": [{"count": 3, "max": 24}, {"count": 5}, {"players": [1, 2]}]}]})
        if path == "/api/presence" and method == "POST":
            STATE["presence"] = self.json_body()
            return self.send(200, {})
        if path == "/api/friends" and method == "POST":
            code = self.json_body().get("friend_code", "")
            who = next((pid for pid, p in PEOPLE.items() if p["friend_code"] == code), None)
            if who is None:
                return self.send(404, {"error": "unknown"})
            if who == 1001:
                return self.send(400, {"error": "self"})
            already = who in REQUESTS or who in FRIENDS
            if who in REQUESTS:
                REQUESTS.remove(who)
                FRIENDS.append(who)
            elif who not in FRIENDS and who not in SENT:
                SENT.append(who)
            return self.send(200, {"friend": entry(who), "already": already})
        if path.startswith("/api/friends/") and method == "POST":
            verb, body = path.rsplit("/", 1)[1], self.json_body()
            pid = body.get("pid")
            if not isinstance(pid, int) or pid not in PEOPLE:
                return self.send(400, {"error": "pid"})
            if verb == "accept" and pid in REQUESTS:
                REQUESTS.remove(pid)
                FRIENDS.append(pid)
            elif verb == "decline" and pid in REQUESTS:
                REQUESTS.remove(pid)
            elif verb == "remove" and pid in FRIENDS:
                FRIENDS.remove(pid)
            elif verb == "block" and pid not in BLOCKED:
                BLOCKED.append(pid)
                for group in (FRIENDS, REQUESTS, SENT):
                    if pid in group:
                        group.remove(pid)
            elif verb == "unblock" and pid in BLOCKED:
                BLOCKED.remove(pid)
            elif verb == "favorite" and pid in FRIENDS:
                (FAVORITE.add if body.get("favorite") else FAVORITE.discard)(pid)
            else:
                return self.send(400, {"error": "gone"})
            return self.send(200, {})
        return self.send(404, {"error": "not_found"})

    def do_GET(self):
        self.route("GET")

    def do_POST(self):
        self.route("POST")


def main():
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    with open(sys.argv[1], "w") as f:
        f.write(str(server.server_address[1]))
    server.serve_forever()


if __name__ == "__main__":
    main()
