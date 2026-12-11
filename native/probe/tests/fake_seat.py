"""A fake seat server (docs/contracts/SEAT_API.md) for the plugin's own seat client: profiles with PINs, sessions with
tickets, presence tokens and friends, in memory, over plain HTTP on 127.0.0.1. Used by build_plugin.py --test.

    python fake_seat.py PORTFILE      prints nothing; writes the port it listens on into PORTFILE, serves until killed

Only what seatapi.c calls, with the contract's answers and error codes. Not the real server (rust/seat).

For the account's tests (tests/test_account.c): the privacy policy (GET /privacy, PUT /seat/v1/privacy, the privacy
fields of the status and of a sign-in), GET /seat/v1/profiles/{name}, GET /ping, and names that make the server
answer what a test cannot provoke otherwise (TRAPS below). POST /test/v1/config {enforce?, text?, legacy?} changes the
policy (legacy: a server before 1.3.1, which says nothing of privacy); it is the fake's own, no server has it.
"""
import hashlib
import json
import random
import re
import sys
import threading
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

NAME = re.compile(r"^[A-Za-z0-9_-]{3,16}$")
LOCK = threading.Lock()
PROFILES = {"Rafa": "222222", "Luz": "333333"}   # name -> PIN; two players already signed up
SESSIONS = {}    # id -> {key, name}
PRESENCE = {}    # token -> name
FRIENDS = set()  # frozenset({a, b}) accepted
PENDING = set()  # (from, to)
REPORTS = {}     # reporter -> Report (the open one)
REASONS = {"harassment", "hate", "sexual", "threats", "disruption", "other"}
CA = "-----BEGIN CERTIFICATE-----\nMIIBfake\n-----END CERTIFICATE-----\n"
POLICY = {"text": "# Privacy\n\nThe fake server keeps a name and the hash of a PIN.\n", "enforce": False, "legacy": False}
ACCEPTED = {}    # name -> the policy version it accepted
RESERVED = {"admin"}
# name (lower case) -> what every profile, sign-in and seat call about it answers: (status, code, headers)
TRAPS = {
    "t_banned": (403, "BANNED", None),
    "t_limited": (429, "RATE_LIMITED", {"Retry-After": "120"}),
    "t_broken": (500, "REGISTRY_ERROR", None),
    "t_refused": (400, "REQUEST_INVALID", None),
    "t_inuse": (409, "NAME_TAKEN", None),
}
# a profile the server purged whose name someone else took between the sign-in (404) and the restore (409)
LAPSED = {"t_lapsed"}
# Friends (tests/test_friendsvc.c): the cursor counts every change a friends list shows, as the server's; a GET with
# ?since=<cursor> is held until it moves, HOLD seconds at most (the server: 25). STATES is what a friend's state reads
# (default "offline"); FAIL makes the next friends GETs answer an error. POST /test/v1/friends {states?, friends?,
# requests?, fail?} sets them; it is the fake's own.
CURSOR = [1]
CHANGED = threading.Condition(LOCK)
HOLD = 2.5
STATES = {}
GAMES = {}   # {friend: [id, name]} of one who plays, as an Identity Provider says it
FAIL = {"status": 0, "code": "", "retry": 0, "count": 0}
FRIEND_GETS = [0]


def bump():
    CURSOR[0] += 1
    CHANGED.notify_all()
# answers 200 with something that is no seat server's JSON (a captive portal, another service on the port)
GARBAGE = {"t_garbage"}


def version():
    return hashlib.sha256(POLICY["text"].encode()).hexdigest()


def accepted(name):
    return ACCEPTED.get(name) == version()


def canon(name):
    for n in PROFILES:
        if n.lower() == name.lower():
            return n
    return None


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def send(self, status, body=None, headers=None):
        data = b"" if body is None else json.dumps(body).encode()
        self.send_response(status)
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        if body is not None:
            self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def error(self, status, code, headers=None):
        self.send(status, {"error": {"code": code, "message": code.lower().replace("_", " ")}}, headers)

    def text(self, status, text, content_type, headers=None):
        data = text.encode()
        self.send_response(status)
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def trapped(self, name):
        """True when name is one of TRAPS or GARBAGE and the answer was sent."""
        key = str(name).lower()
        if key in GARBAGE:
            self.text(200, "<html>Welcome to the hotel Wi-Fi</html>", "text/html")
            return True
        if key in TRAPS:
            status, code, headers = TRAPS[key]
            self.error(status, code, headers)
            return True
        return False

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        try:
            return json.loads(self.rfile.read(n) or b"{}")
        except ValueError:
            return {}

    def bearer(self):
        a = self.headers.get("Authorization") or ""
        return a[7:] if a.startswith("Bearer ") else ""

    def view(self, sid, room=None):
        s = SESSIONS[sid]
        return {"bootId": "boot", "sessionId": sid, "name": s["name"], "state": "seated", "seatsTotal": 24,
                "seatsFree": 23, "queued": 0, "nextPollMs": 20000,
                "ticket": {"token": "mkw1.fake." + sid[:8], "expiresAt": 0, "lobby": "lobby.example:443"},
                "room": room}

    # What a heartbeat sees once the lobby has put the seat in a room (SEAT_API.md 2, View.room); a join sees none.
    ROOM = {"lobby": "0b4e7a10-1111-4222-8333-444455556666", "ussid": 12, "ussids": [3, 12, 16], "at": 1763647200123}

    def do_GET(self):
        with LOCK:
            p = self.path
            if p == "/seat/v1/status":
                status = {"bootId": "boot", "name": "fake", "lobbyEndpoint": "lobby.example:443",
                          "lobbyCa": CA, "voicePort": 8907, "seatsTotal": 24, "seated": len(SESSIONS),
                          "queued": 0, "lobbies": {}}
                if not POLICY["legacy"]:
                    status["privacy"] = {"version": version(), "enforced": POLICY["enforce"]}
                return self.send(200, status)
            if p == "/ping":
                return self.send(204)
            if p == "/privacy":
                if POLICY["legacy"]:
                    return self.error(404, "NOT_FOUND")
                return self.text(200, POLICY["text"], "text/markdown; charset=utf-8",
                                 {"ETag": '"%s"' % version(), "Cache-Control": "no-cache"})
            m = re.match(r"^/seat/v1/profiles/([^/]+)$", p)
            if m:
                if self.trapped(m.group(1)):
                    return
                return self.send(200, {"name": m.group(1), "registered": canon(m.group(1)) is not None,
                                       "reserved": m.group(1).lower() in RESERVED})
            if p == "/seat/v1/reports":
                me = PRESENCE.get(self.bearer())
                if not me:
                    return self.error(401, "PRESENCE_NOT_FOUND")
                return self.send(200, {"report": REPORTS.get(me)})
            m = re.match(r"^/seat/v1/sessions/([^/]+)$", p)
            if m:
                s = SESSIONS.get(m.group(1))
                if not s or s["key"] != self.bearer():
                    return self.error(404, "SESSION_NOT_FOUND")
                return self.send(200, self.view(m.group(1), self.ROOM))
            if p == "/test/v1/friends":   # the fake's own: what the tests look at
                return self.send(200, {"gets": FRIEND_GETS[0], "presences": sorted(PRESENCE.values()), "cursor": CURSOR[0]})
            if p.startswith("/seat/v1/friends"):
                token = self.bearer()
                me = PRESENCE.get(token)
                if not me:
                    return self.error(401, "PRESENCE_NOT_FOUND")
                FRIEND_GETS[0] += 1
                if FAIL["count"] > 0:
                    FAIL["count"] -= 1
                    headers = {"Retry-After": str(FAIL["retry"])} if FAIL["retry"] else None
                    return self.error(FAIL["status"], FAIL["code"], headers)
                m = re.search(r"[?&]since=(\d+)", p)
                if m:   # the long poll: LOCK is let go while it waits
                    since = int(m.group(1))
                    CHANGED.wait_for(lambda: CURSOR[0] != since or token not in PRESENCE, timeout=HOLD)
                    if token not in PRESENCE:
                        return self.error(401, "PRESENCE_NOT_FOUND")
                rank = {"playing": 0, "online": 1, "offline": 2}
                friends = sorted((next(iter(f - {me})) for f in FRIENDS if me in f),
                                 key=lambda n: (rank[STATES.get(n, "offline")], n.lower()))
                return self.send(200, {"cursor": CURSOR[0],
                                       "friends": [{"name": f, "state": STATES.get(f, "offline")}
                                                   | (dict(zip(("game", "gameName"), GAMES[f])) if STATES.get(f) == "playing" and f in GAMES else {})
                                                   for f in friends],
                                       "incoming": [{"name": a, "since": 0} for a, b in PENDING if b == me],
                                       "outgoing": [{"name": b, "since": 0} for a, b in PENDING if a == me]})
            return self.error(404, "NOT_FOUND")

    def do_POST(self):
        with LOCK:
            p, b = self.path, self.body()
            if p in ("/test/v1/config", "/test/v1/friends"):   # the fake's own: who accepted the policy of now
                ACCEPTED.update({n: version() for n in b.get("accept", [])})
            if p == "/test/v1/config":   # the fake's own: the tests set the policy
                for k in ("text", "enforce", "legacy"):
                    if k in b:
                        POLICY[k] = b[k]
                return self.send(204)
            if p == "/test/v1/friends":   # the fake's own: the tests set who is whose friend and who is online
                GAMES.update(b.get("games", {}))
                STATES.update(b.get("states", {}))
                for a, c in b.get("friends", []):
                    FRIENDS.add(frozenset({a, c}))
                for a, c in b.get("requests", []):
                    PENDING.add((a, c))
                if "fail" in b:
                    FAIL.update(b["fail"])
                bump()
                return self.send(204)
            if p == "/seat/v1/profiles":
                name = b.get("name", "")
                if not NAME.match(name):
                    return self.error(400, "NAME_INVALID")
                if self.trapped(name):
                    return
                if name.lower() in LAPSED:
                    return self.error(409, "NAME_REGISTERED")
                if name.lower() in RESERVED:
                    return self.error(403, "NAME_RESERVED")
                if canon(name):
                    return self.error(409, "NAME_REGISTERED")
                pin = b.get("pin")   # 1.2.0: a purged profile restored with the PIN its player has
                if pin is not None and not re.match(r"^[0-9]{6}$", str(pin)):
                    return self.error(400, "NAME_INVALID")
                pin = pin or "%06d" % random.randrange(10**6)
                PROFILES[name] = pin
                ACCEPTED.pop(name, None)   # a registered-again name starts without consent
                return self.send(201, {"name": name, "pin": pin})
            if p in ("/seat/v1/sessions", "/seat/v1/presence"):
                if self.trapped(b.get("name", "")):
                    return
                name = canon(b.get("name", ""))
                if not name:
                    return self.error(404, "PROFILE_NOT_FOUND")
                if PROFILES[name] != b.get("pin"):
                    return self.error(401, "PIN_WRONG")
                if p == "/seat/v1/presence":
                    token = uuid.uuid4().hex
                    PRESENCE[token] = name
                    bump()
                    answer = {"token": token, "name": name, "ttlMs": 90000}
                    if not POLICY["legacy"]:
                        answer.update(privacyAccepted=accepted(name), privacyVersion=version(),
                                      privacyEnforced=POLICY["enforce"])
                    return self.send(200, answer)
                if POLICY["enforce"] and not POLICY["legacy"] and not accepted(name):
                    return self.error(403, "PRIVACY_REQUIRED")
                sid = uuid.uuid4().hex
                SESSIONS[sid] = {"key": uuid.uuid4().hex, "name": name}
                return self.send(201, dict(self.view(sid), sessionKey=SESSIONS[sid]["key"]))
            me = PRESENCE.get(self.bearer())
            if p == "/seat/v1/reports":
                if not me:
                    return self.error(401, "PRESENCE_NOT_FOUND")
                if me in REPORTS:
                    return self.error(409, "REPORT_ACTIVE")
                other = canon(b.get("name", ""))
                if not other:
                    return self.error(404, "REPORT_UNKNOWN")
                if other == me:
                    return self.error(400, "REPORT_SELF")
                if b.get("reason") not in REASONS or b.get("kind", "voice") not in ("voice", "camera"):
                    return self.error(400, "REPORT_INVALID")
                REPORTS[me] = {"id": len(REPORTS) + 1, "reporter": me, "reported": other, "reportedCreated": 0,
                               "reason": b["reason"], "details": str(b.get("details", ""))[:500], "created": 1,
                               "status": "open", "closed": None, "outcome": None, "kind": b.get("kind", "voice")}
                return self.send(201, {"report": REPORTS[me]})
            if p == "/seat/v1/friends":
                if not me:
                    return self.error(401, "PRESENCE_NOT_FOUND")
                other = canon(b.get("name", ""))
                if not other:
                    return self.error(404, "FRIEND_UNKNOWN")
                if other == me:
                    return self.error(400, "FRIEND_SELF")
                if frozenset({me, other}) in FRIENDS:
                    return self.error(409, "FRIEND_EXISTS")
                if (me, other) in PENDING:
                    return self.error(409, "FRIEND_PENDING")
                bump()
                if (other, me) in PENDING:
                    PENDING.discard((other, me))
                    FRIENDS.add(frozenset({me, other}))
                    return self.send(200, {"name": other, "state": "accepted"})
                PENDING.add((me, other))
                return self.send(200, {"name": other, "state": "pending"})
            m = re.match(r"^/seat/v1/friends/([^/]+)/accept$", p)
            if m:
                if not me:
                    return self.error(401, "PRESENCE_NOT_FOUND")
                other = canon(m.group(1))
                if (other, me) not in PENDING:
                    return self.error(404, "REQUEST_NOT_FOUND")
                PENDING.discard((other, me))
                FRIENDS.add(frozenset({me, other}))
                bump()
                return self.send(204)
            return self.error(404, "NOT_FOUND")

    def do_PUT(self):
        with LOCK:
            p, b = self.path, self.body()
            if p == "/seat/v1/privacy" and not POLICY["legacy"]:
                me = PRESENCE.get(self.bearer())
                if not me:
                    return self.error(401, "PRESENCE_NOT_FOUND")
                if set(b) - {"accepted", "version"} or not isinstance(b.get("accepted"), bool):
                    return self.send(422)
                if not b["accepted"]:
                    ACCEPTED.pop(me, None)
                    return self.send(204)
                if "version" not in b:
                    return self.error(400, "REQUEST_INVALID")
                if b["version"] != version():
                    return self.send(409, {"error": {"code": "PRIVACY_VERSION", "message": "the policy changed; show the current one",
                                                     "privacyVersion": version()}})
                ACCEPTED[me] = b["version"]
                return self.send(204)
            return self.error(404, "NOT_FOUND")

    def do_DELETE(self):
        with LOCK:
            p, b = self.path, self.body()
            m = re.match(r"^/seat/v1/profiles/([^/]+)$", p)
            if m:
                if self.trapped(m.group(1)):
                    return
                name = canon(m.group(1))
                if not name:
                    return self.error(404, "PROFILE_NOT_FOUND")
                if PROFILES[name] != b.get("pin"):
                    return self.error(403, "PIN_WRONG")
                del PROFILES[name]
                ACCEPTED.pop(name, None)
                REPORTS.pop(name, None)
                for t in [t for t, n in PRESENCE.items() if n == name]:
                    del PRESENCE[t]
                return self.send(204)
            if p == "/seat/v1/reports":
                me = PRESENCE.get(self.bearer())
                if not me:
                    return self.error(401, "PRESENCE_NOT_FOUND")
                if REPORTS.pop(me, None) is None:
                    return self.error(404, "REPORT_NOT_FOUND")
                return self.send(204)
            m = re.match(r"^/seat/v1/sessions/([^/]+)$", p)
            if m:
                SESSIONS.pop(m.group(1), None)
                return self.send(204)
            if p == "/seat/v1/presence":
                PRESENCE.pop(self.bearer(), None)
                bump()
                return self.send(204)
            m = re.match(r"^/seat/v1/friends/([^/]+)$", p)
            if m:
                me, other = PRESENCE.get(self.bearer()), canon(m.group(1))
                PENDING.discard((me, other))
                PENDING.discard((other, me))
                FRIENDS.discard(frozenset({me, other}))
                bump()
                return self.send(204)
            return self.error(404, "NOT_FOUND")


def main():
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    with open(sys.argv[1], "w") as f:
        f.write(str(server.server_address[1]))
    server.serve_forever()


if __name__ == "__main__":
    main()
