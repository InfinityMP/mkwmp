#!/bin/sh
# mkwmp-updater.sh: the MKWMP mod's own updater on Linux (docs/native-ui/PHASE3-MOD-ONLINE.md, section 4.11,
# decision D2). The same steps, files, manifest and exit codes as the Windows program (src/updater/updater.c, where
# they are described): it ships in the mod's folder and runs OUTSIDE the game.
#
#   sh mkwmp-updater.sh --version X.Y.Z [--tag TAG] [--source DIR|https://...] [--mod-dir DIR] [--game-dir DIR]
#                       [--wait-pid PID] [--wait-seconds N] [--keep-runtime] [--restart] [--live] [--quiet]
#   sh mkwmp-updater.sh --rollback [--mod-dir DIR] [--game-dir DIR] [--wait-seconds N] [--restart] [--quiet]
#
# --live (what the mod starts, in the game and in the start screen): no waiting for the game. Linux lets a file a
# running program holds be renamed away (the program keeps the old one until it ends), and every step of the swap is a
# rename, so the update goes in while the game runs and its next start loads it. The outcome goes to
# <game>/.mkwmp-update/result.txt ("code=N", "version=X.Y.Z", "message=..."; updater-result.txt in the mod's folder
# when the game's cannot be used), which the mod reads and shows. An updater that waited for the game to close had to
# outlive it, and where the game was started by Steam it was ended with the game, without a word.
#
# It gets SHA256SUMS, SHA256SUMS.sig and mkwmp-mod-<version>.zip, VERIFIES them before anything is touched (the
# Ed25519 signature by the release key written below, the version the list is for, the zip's SHA-256, the zip's
# names and checksums), takes the pinned mkw-recomp build when runtime.pin of the verified zip names another one
# than the installed (SHA-256 of the zip and of its executable from the pin; the install's game code id must be one
# the new executable holds; never setup/, never what was made from the player's game), waits until the game is
# gone, then swaps file by file with a backup in <game>/.mkwmp-update/backup and puts everything back on a failure.
# Exit: 0 updated or nothing to do, 1 bad arguments, 2 not verified, 3 the game is still running, 4 the swap failed
# and all was put back, 5 it could not all be put back, 6 anything else.
#
# Needs: sha256sum, awk, find, cmp, base64, unzip or python3, openssl 3 or python3 (the signature), and curl or wget
# unless --source is a folder.
set -u

# The public release key(s), each as the body of a PEM "PUBLIC KEY" block: the 12 bytes that say Ed25519, then the
# key's 32 (launcher/src/Mkwmp.Update/ReleaseSums.cs has the same key as release1:Zuvb-AuF9...). The private half
# never leaves the release machine. No option, variable or file replaces this line.
RELEASE_KEYS="MCowBQYDK2VwAyEAZuvb+AuF9DcXEzXRSu49EFrb2ilCQnJl1e4ApQJI9Dw="
TEST_HOOKS=0

RELEASES="https://github.com/InfinityMP/MKWRecompMP/releases/download"
RUNTIME_EXE=mkw
PLATFORM=linux-x64

version="" tag="" source="" mod="" game="" wait_pid="" wait_seconds=900
keep_runtime=0 restart=0 quiet=0 rollback=0 live=0
work="" LOG="" locked=0

log() {
    [ -n "$LOG" ] && printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$*" >>"$LOG"
    printf 'mkwmp-updater: %s\n' "$*" >&2
}

tell() {   # a word to the player: the game is closed, nothing else shows
    [ "$quiet" = 1 ] && return 0
    command -v notify-send >/dev/null 2>&1 && notify-send "MKWRecompMP update" "$1" >/dev/null 2>&1
    return 0
}

usage() {
    sed -n '6,9p' "$0" | sed 's/^# \{0,3\}//' >&2
    exit 1
}

# --live: the outcome for the mod (online/update.c read_results), whole or not at all: a temporary, then a rename. Into
# the game's work folder once it is there, else the mod's folder.
write_result() {   # code message
    [ "$live" = 1 ] || return 0
    if [ -n "$work" ] && [ -d "$work" ]; then out="$work/result.txt"; else out="${mod:-.}/updater-result.txt"; fi
    printf 'code=%s\nversion=%s\nmessage=%s\n' "$1" "$version" "$2" >"$out.part" 2>/dev/null && mv -f "$out.part" "$out" 2>/dev/null
    return 0
}

finish() {   # code [what to tell the player]
    write_result "$1" "${2:-}"
    [ "$locked" = 1 ] && rm -f "$work/lock"
    [ -n "${2:-}" ] && tell "$2"
    if [ "$restart" = 1 ] && [ -n "$game" ] && [ -x "$game/$RUNTIME_EXE" ]; then
        # mkw-recomp's AppImage (APPIMAGE, inherited from the game that started this script) runs a copy of mkw in
        # the game's folder, with its libraries and setup/ in a mount that went when the game closed: that copy does
        # not start by itself (seen on SteamOS: libvpx.so.6 not found). The AppImage is what starts the game there.
        if [ -n "${APPIMAGE:-}" ] && [ -f "$APPIMAGE" ] && [ -x "$APPIMAGE" ]; then
            ( cd "$game" && unset APPDIR ARGV0 OWD && nohup "$APPIMAGE" >/dev/null 2>&1 & )
            log "started $APPIMAGE"
        else
            ( cd "$game" && nohup "./$RUNTIME_EXE" >/dev/null 2>&1 & )
            log "started $game/$RUNTIME_EXE"
        fi
    fi
    log "exit $1"
    exit "$1"
}

hex_ok() {   # text length
    [ "${#1}" -eq "$2" ] || return 1
    case "$1" in *[!0-9a-f]*) return 1 ;; esac
    return 0
}

name_chars_ok() {   # text, of letters, digits and . _ -
    case "$1" in "" | *[!A-Za-z0-9._-]*) return 1 ;; esac
    return 0
}

# Reads names, one a line: 0 when each is a plain relative path (no "." or ".." part, no backslash, colon or
# control character, not absolute, not empty).
names_ok() {
    awk '
        $0 == "" || /^\// || /\\/ || /:/ || /[\001-\037\177]/ { bad = 1 }
        { n = split($0, part, "/"); for (i = 1; i <= n; i++) { if (part[i] == "." || part[i] == "..") bad = 1; if (part[i] == "" && i < n) bad = 1 } }
        END { exit bad }'
}

sha256_of() { sha256sum "$1" 2>/dev/null | cut -c1-64; }

# 0 when version $1 is older than $2 by the semver order (both must be versions; anything else: not older).
older() {
    awk -v a="$1" -v b="$2" '
        function isnum(s) { return s ~ /^[0-9]+$/ }
        function parse(v, out,    core, pre, i, n, p) {
            sub(/\+.*$/, "", v)
            i = index(v, "-"); core = v; pre = ""
            if (i > 0) { core = substr(v, 1, i - 1); pre = substr(v, i + 1); if (pre == "") return 0 }
            n = split(core, p, ".")
            if (n != 3) return 0
            for (i = 1; i <= 3; i++) { if (!isnum(p[i])) return 0; out[i] = p[i] + 0 }
            out["pre"] = pre
            return 1
        }
        function cmp(x, y) { return x < y ? -1 : (x > y ? 1 : 0) }
        BEGIN {
            if (!parse(a, A) || !parse(b, B)) exit 1
            for (i = 1; i <= 3; i++) { c = cmp(A[i], B[i]); if (c != 0) exit(c < 0 ? 0 : 1) }
            if (A["pre"] == "" || B["pre"] == "") exit(A["pre"] != "" && B["pre"] == "" ? 0 : 1)
            na = split(A["pre"], pa, "."); nb = split(B["pre"], pb, ".")
            for (i = 1; i <= na && i <= nb; i++) {
                if (isnum(pa[i]) && isnum(pb[i])) c = cmp(pa[i] + 0, pb[i] + 0)
                else if (isnum(pa[i])) c = -1
                else if (isnum(pb[i])) c = 1
                else c = ((pa[i] "") < (pb[i] "")) ? -1 : (((pa[i] "") > (pb[i] "")) ? 1 : 0)
                if (c != 0) exit(c < 0 ? 0 : 1)
            }
            exit(na < nb ? 0 : 1)
        }'
}

mod_json_version() { sed -n 's/.*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "$1" 2>/dev/null | head -n 1; }

pin_get() {   # file key
    awk -v k="$2=" 'index($0, k) == 1 { v = substr($0, length(k) + 1); sub(/[ \t\r]+$/, "", v); print v; exit }' "$1"
}

preserved() {   # a path inside the game's folder: 0 when an update never touches it
    top=$(printf '%s' "${1%%/*}" | tr 'A-Z' 'a-z')
    case "$top" in
        setup | setup-state.json | setup.lock | setup-work | mkw.ini | profile | mods | mod-settings | logs | \
            mkwgame.dll | mkwgame.dll.pdb | mkwgame.id | libmkwgame.so | mkwgame.so | exefs | romfs | sm86 | spirv | spirv-* | \
            pipeline-*.bin | seq_nodes-*.tsv | mkwmp.toml | .mkwmp-update) return 0 ;;
    esac
    return 1
}

# ---- the signature: SHA256SUMS.sig is Ed25519 (base64url) over the exact bytes of SHA256SUMS
ed25519_verify_python() {   # key (PEM body) message signature-file
    python3 - "$1" "$2" "$3" <<'PY'
import sys, hashlib, base64
p = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493
def inv(x): return pow(x, p - 2, p)
d = -121665 * inv(121666) % p
I = pow(2, (p - 1) // 4, p)
def add(P, Q):
    A = (P[1] - P[0]) * (Q[1] - Q[0]) % p; B = (P[1] + P[0]) * (Q[1] + Q[0]) % p
    C = 2 * P[3] * Q[3] * d % p; D = 2 * P[2] * Q[2] % p
    E, F, G, H = B - A, D - C, D + C, B + A
    return (E * F % p, G * H % p, F * G % p, E * H % p)
def mul(s, P):
    Q = (0, 1, 1, 0)
    while s > 0:
        if s & 1: Q = add(Q, P)
        P = add(P, P); s >>= 1
    return Q
def same(P, Q): return (P[0] * Q[2] - Q[0] * P[2]) % p == 0 and (P[1] * Q[2] - Q[1] * P[2]) % p == 0
def x_of(y, sign):
    if y >= p: return None
    x2 = (y * y - 1) * inv(d * y * y + 1) % p
    if x2 == 0: return None if sign else 0
    x = pow(x2, (p + 3) // 8, p)
    if (x * x - x2) % p: x = x * I % p
    if (x * x - x2) % p: return None
    return p - x if (x & 1) != sign else x
def point(b):
    y = int.from_bytes(b, "little"); sign = y >> 255; y &= (1 << 255) - 1
    x = x_of(y, sign)
    return None if x is None else (x, y, 1, x * y % p)
try:
    key = base64.b64decode(sys.argv[1])[-32:]
    msg = open(sys.argv[2], "rb").read()
    sig = open(sys.argv[3], "rb").read()
except Exception:
    sys.exit(1)
if len(key) != 32 or len(sig) != 64: sys.exit(1)
gy = 4 * inv(5) % p
gx = x_of(gy, 0)
A, R, s = point(key), point(sig[:32]), int.from_bytes(sig[32:], "little")
if A is None or R is None or s >= L: sys.exit(1)
h = int.from_bytes(hashlib.sha512(sig[:32] + key + msg).digest(), "little") % L
sys.exit(0 if same(mul(s, (gx, gy, 1, gx * gy % p)), add(R, mul(h, A))) else 1)
PY
}

signature_ok() {   # SHA256SUMS SHA256SUMS.sig
    sig=$(tr -d ' \t\r\n' <"$2" | tr '_-' '/+')
    case "$sig" in "" | *[!A-Za-z0-9/+=]*) return 1 ;; esac
    sig=${sig%%=*}
    case $((${#sig} % 4)) in
        2) sig="$sig==" ;;
        3) sig="$sig=" ;;
        1) return 1 ;;
    esac
    printf '%s' "$sig" | base64 -d >"$work/stage/sig.bin" 2>/dev/null || return 1
    [ "$(wc -c <"$work/stage/sig.bin" | tr -d ' ')" = 64 ] || return 1
    can=0
    for key in $RELEASE_KEYS; do
        if command -v openssl >/dev/null 2>&1; then
            printf -- '-----BEGIN PUBLIC KEY-----\n%s\n-----END PUBLIC KEY-----\n' "$key" >"$work/stage/key.pem"
            openssl pkeyutl -verify -pubin -inkey "$work/stage/key.pem" -rawin -in "$1" -sigfile "$work/stage/sig.bin" >/dev/null 2>&1 && return 0
        fi
        # an openssl too old to check Ed25519 says "no" as a wrong signature does: ask python as well
        if command -v python3 >/dev/null 2>&1; then
            can=1
            ed25519_verify_python "$key" "$1" "$work/stage/sig.bin" && return 0
        fi
    done
    [ "$can" = 1 ] || command -v openssl >/dev/null 2>&1 || log "the signature cannot be checked here: openssl 3 or python3 is needed"
    return 1
}

sums_ok() {   # SHA256SUMS: for exactly $version, every other line "<64 hex>  <name>"
    [ "$(wc -c <"$1" | tr -d ' ')" -le 1048576 ] || return 1
    [ "$(head -n 1 "$1" | tr -d '\r')" = "# mkwmp $version" ] || return 1
    awk 'NR > 1 { line = $0; sub(/\r$/, "", line); if (line ~ /^[ \t]*$/) next
                  if (length(line) < 67 || substr(line, 1, 64) ~ /[^0-9a-fA-F]/ || substr(line, 65, 2) != "  ") bad = 1 }
         END { exit bad }' "$1"
}

sum_of() {   # SHA256SUMS name: the hash the list gives it
    awk -v n="$2" 'NR > 1 { line = $0; sub(/\r$/, "", line); if (substr(line, 67) == n) { print tolower(substr(line, 1, 64)); exit } }' "$1"
}

# ---- zips
zip_names() {
    if command -v unzip >/dev/null 2>&1; then unzip -Z1 "$1" 2>/dev/null
    else python3 -c 'import sys, zipfile; print("\n".join(zipfile.ZipFile(sys.argv[1]).namelist()))' "$1" 2>/dev/null; fi
}

zip_test() {   # every file's checksum
    if command -v unzip >/dev/null 2>&1; then unzip -tqq "$1" >/dev/null 2>&1
    else python3 -c 'import sys, zipfile; sys.exit(1 if zipfile.ZipFile(sys.argv[1]).testzip() else 0)' "$1" 2>/dev/null; fi
}

zip_extract() {   # zip folder [a folder inside the zip to leave out, with its "/"]
    mkdir -p "$2" || return 1
    if command -v unzip >/dev/null 2>&1; then
        if [ -n "${3:-}" ]; then unzip -q -o "$1" -d "$2" -x "$3*" >/dev/null 2>&1
        else unzip -q -o "$1" -d "$2" >/dev/null 2>&1; fi
    else
        python3 -c '
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1]); skip = sys.argv[3]
z.extractall(sys.argv[2], [n for n in z.namelist() if not (skip and n.startswith(skip))])' "$1" "$2" "${3:-}" 2>/dev/null
    fi
}

# ---- the game
game_running() {
    want=$(readlink -f "$game/$RUNTIME_EXE" 2>/dev/null) || return 1
    for p in /proc/[0-9]*; do
        [ "${p#/proc/}" = "$$" ] && continue
        [ "$(readlink "$p/exe" 2>/dev/null)" = "$want" ] && return 0
    done
    return 1
}

wait_for_game() {   # 0 when it is gone
    if [ "$live" = 1 ]; then
        log "--live: the files are swapped now, the game running or not; its next start loads $version"
        return 0
    fi
    said=0
    until=$(($(date +%s) + wait_seconds))
    while :; do
        alive=0
        [ -n "$wait_pid" ] && kill -0 "$wait_pid" 2>/dev/null && alive=1
        if [ "$alive" = 0 ] && ! game_running; then return 0; fi
        if [ "$said" = 0 ]; then
            log "waiting for the game to close"
            tell "Close the game to finish the update."
            said=1
        fi
        [ "$(date +%s)" -ge "$until" ] && return 1
        sleep 1
    done
}

fetch() {   # base name: into stage/
    case "$1" in
        https://*)
            log "downloading $1/$2"
            if command -v curl >/dev/null 2>&1; then
                curl -fsSL --proto '=https' --proto-redir '=https' -o "$work/stage/$2.part" "$1/$2" || return 1
            elif command -v wget >/dev/null 2>&1; then
                wget -q --https-only -O "$work/stage/$2.part" "$1/$2" || return 1
            else
                log "curl or wget is needed to download"
                return 1
            fi
            mv -f "$work/stage/$2.part" "$work/stage/$2"
            ;;
        *)
            [ -f "$1/$2" ] || { log "$2 is not in $1"; return 1; }
            cp "$1/$2" "$work/stage/$2"
            ;;
    esac
}

# ---- the plan ("<op> <root> <path>" a line: R replaced, A added, D taken away; m the mod's folder, g the game's)
root_dir() { if [ "$1" = m ]; then printf '%s' "$mod"; else printf '%s' "$game"; fi; }

plan_file() {   # root path file: planned unless the install has the same bytes
    dest="$(root_dir "$1")/$2"
    [ -d "$dest" ] && { log "$2 is a folder in the install"; return 1; }
    op=A
    if [ -f "$dest" ]; then
        cmp -s "$dest" "$3" && return 0
        op=R
    fi
    mkdir -p "$(dirname "$work/new/$1/$2")" && mv -f "$3" "$work/new/$1/$2" || { log "cannot write $work/new/$1/$2"; return 1; }
    printf '%s %s %s\n' "$op" "$1" "$2" >>"$work/plan"
}

roll_back() {   # a file of steps: undone last first; prints nothing, returns 1 when a file could not be put back
    failed=0
    awk '{ a[NR] = $0 } END { for (i = NR; i > 0; i--) print a[i] }' "$1" >"$work/undo"
    while IFS= read -r line; do
        op=${line%% *}; rest=${line#* }; root=${rest%% *}; rel=${rest#* }
        dest="$(root_dir "$root")/$rel"
        back="$work/backup/$root/$rel"
        if [ "$op" = A ]; then
            if [ -f "$dest" ]; then rm -f "$dest" || { failed=1; log "rollback: cannot remove $dest"; }; fi
            continue
        fi
        [ -f "$back" ] || continue   # the old file never left
        { rm -f "$dest" && mv "$back" "$dest"; } || { failed=1; log "rollback: cannot put back $dest"; }
    done <"$work/undo"
    rm -f "$work/undo"
    return "$failed"
}

manifest_steps() {   # the steps of the manifest whose paths are plain, into $work/steps
    : >"$work/steps"
    grep -E '^[RAD] [mg] .' "$work/backup/manifest.txt" 2>/dev/null | while IFS= read -r line; do
        rel=${line#? ? }
        printf '%s\n' "$rel" | names_ok && printf '%s\n' "$line" >>"$work/steps"
    done
}

swap() {   # 0, or 4 after putting everything back, or 5
    mkdir -p "$work/backup" || return 4
    manifest="$work/backup/manifest.txt"
    printf 'mkwmp-update 1\nfrom %s\nto %s\n' "$1" "$version" >"$manifest" || return 4
    : >"$work/steps"
    i=0
    ok=1
    while IFS= read -r line; do
        op=${line%% *}; rest=${line#* }; root=${rest%% *}; rel=${rest#* }
        dest="$(root_dir "$root")/$rel"
        printf '%s\n' "$line" >>"$manifest"   # written down before it is done
        printf '%s\n' "$line" >>"$work/steps"
        if [ "$TEST_HOOKS" = 1 ] && [ "${MKWMP_UPDATER_FAIL_AT:-}" = "$i" ]; then
            log "test: step $i fails"
            ok=0
        fi
        if [ "$ok" = 1 ] && [ "$op" != A ]; then
            { mkdir -p "$(dirname "$work/backup/$root/$rel")" && [ ! -e "$work/backup/$root/$rel" ] && mv "$dest" "$work/backup/$root/$rel"; } || ok=0
        fi
        if [ "$ok" = 1 ] && [ "$op" != D ]; then
            { mkdir -p "$(dirname "$dest")" && [ ! -e "$dest" ] && mv "$work/new/$root/$rel" "$dest"; } || ok=0
        fi
        if [ "$ok" = 0 ]; then
            log "swap: step $i failed at $dest"
            break
        fi
        i=$((i + 1))
    done <"$work/plan"
    if [ "$ok" = 1 ] && printf 'done\n' >>"$manifest"; then
        rm -f "$work/steps"
        return 0
    fi
    if roll_back "$work/steps"; then
        rm -f "$work/steps"
        mv -f "$manifest" "$manifest.failed"
        log "everything was put back: the install is as it was"
        return 4
    fi
    log "ROLLBACK INCOMPLETE: some files could not be put back; they are in $work/backup"
    return 5
}

main() {
    while [ $# -gt 0 ]; do
        case "$1" in
            --keep-runtime) keep_runtime=1 ;;
            --restart) restart=1 ;;
            --quiet) quiet=1 ;;
            --rollback) rollback=1 ;;
            --live) live=1 ;;
            --version | --tag | --source | --mod-dir | --game-dir | --wait-pid | --wait-seconds)
                [ $# -ge 2 ] || usage
                case "$1" in
                    --version) version=$2 ;;
                    --tag) tag=$2 ;;
                    --source) source=$2 ;;
                    --mod-dir) mod=$2 ;;
                    --game-dir) game=$2 ;;
                    --wait-pid) wait_pid=$2 ;;
                    --wait-seconds) wait_seconds=$2 ;;
                esac
                shift
                ;;
            *) usage ;;
        esac
        shift
    done
    case "$wait_pid" in *[!0-9]*) usage ;; esac
    case "$wait_seconds" in "" | *[!0-9]*) usage ;; esac
    if [ "$rollback" = 0 ]; then
        printf '%s\n' "$version" | grep -Eq '^(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})(-[0-9A-Za-z.-]+)?$' || usage
        if [ -z "$tag" ]; then
            if printf '%s\n' "$version" | grep -Eq -- '-rc\.[0-9]+$'; then tag="alpha-v$version"; else tag="v$version"; fi
        fi
        name_chars_ok "$tag" || usage
        case "$source" in http://*) usage ;; esac   # never a release over plain HTTP
    fi
    [ -n "$mod" ] || mod=$(cd "$(dirname "$0")" && pwd -P) || usage
    [ -n "$game" ] || game=$(cd "$mod/../.." 2>/dev/null && pwd -P) || usage
    if [ ! -f "$game/$RUNTIME_EXE" ]; then
        printf 'mkwmp-updater: %s is not the game'"'"'s folder (no %s)\n' "$game" "$RUNTIME_EXE" >&2
        write_result 1 "The mod is not in the game's mods folder. Nothing was changed."
        exit 1
    fi
    work="$game/.mkwmp-update"
    if ! mkdir -p "$work" 2>/dev/null || [ ! -w "$work" ]; then
        printf 'mkwmp-updater: cannot write into %s\n' "$game" >&2
        work=""
        write_result 6 "The update could not be written into the game's folder."
        exit 6
    fi
    LOG="$work/updater.log"
    if [ "$rollback" = 1 ]; then log "mkwmp-updater: rollback, mod $mod, game $game"; else log "mkwmp-updater: to $version, mod $mod, game $game"; fi
    if ! (set -C; echo $$ >"$work/lock") 2>/dev/null; then
        other=$(head -n 1 "$work/lock" 2>/dev/null | tr -cd '0-9')
        if [ -n "$other" ] && [ "$other" != "$$" ] && kill -0 "$other" 2>/dev/null; then
            log "another mkwmp-updater is at work here"
            write_result 6 "Another update is already being installed."
            exit 6
        fi
        rm -f "$work/lock"
        (set -C; echo $$ >"$work/lock") 2>/dev/null || { log "another mkwmp-updater is at work here"; write_result 6 "Another update is already being installed."; exit 6; }
    fi
    locked=1

    # an update that was cut short in the middle of its swap (a crash, the power): everything back first
    finished=none
    if [ -f "$work/backup/manifest.txt" ]; then
        if grep -qx 'done' "$work/backup/manifest.txt"; then finished=yes; else finished=no; fi
        manifest_steps
    fi
    if [ "$finished" = no ]; then
        log "an update was interrupted while it swapped files: putting the files back"
        wait_for_game || finish 3 "The game is still running. MKWRecompMP was not updated."
        roll_back "$work/steps" || finish 5 "An interrupted update could not be undone. See $LOG."
        mv -f "$work/backup/manifest.txt" "$work/backup/manifest.txt.failed"
    fi
    if [ "$rollback" = 1 ]; then
        if [ "$finished" != yes ]; then
            log "there is no finished update to undo"
            finish 6 "There is no update to undo."
        fi
        wait_for_game || finish 3 "The game is still running. Nothing was changed."
        roll_back "$work/steps" || finish 5 "The previous version could not be put back completely. See $LOG."
        mv -f "$work/backup/manifest.txt" "$work/backup/manifest.txt.undone"
        log "the previous version is back"
        rm -f "$work/steps"
        finish 0
    fi
    rm -f "$work/steps" "$work/plan"

    # ---- 1 and 2: the release's files, verified
    rm -rf "$work/stage" "$work/new" "$work/unz"
    mkdir -p "$work/stage" "$work/new" || finish 6 "The update could not be written into the game's folder."
    : >"$work/plan"
    zip_name="mkwmp-mod-$version.zip"
    base=${source:-$RELEASES/$tag}
    for f in SHA256SUMS SHA256SUMS.sig "$zip_name"; do
        fetch "$base" "$f" || finish 6 "The update could not be downloaded. MKWRecompMP was not changed."
    done
    sums="$work/stage/SHA256SUMS"
    if ! signature_ok "$sums" "$work/stage/SHA256SUMS.sig"; then
        log "NOT VERIFIED: SHA256SUMS signature does not verify"
        finish 2 "The update's signature is not MKWRecompMP's. Nothing was changed."
    fi
    if ! sums_ok "$sums"; then
        log "NOT VERIFIED: SHA256SUMS is not the list of $version"
        finish 2 "The update's signature is not MKWRecompMP's. Nothing was changed."
    fi
    want=$(sum_of "$sums" "$zip_name")
    have=$(sha256_of "$work/stage/$zip_name")
    if ! hex_ok "$want" 64 || [ "$want" != "$have" ]; then
        log "NOT VERIFIED: $zip_name does not have the hash the signed list gives"
        finish 2 "The update's files are not the ones MKWRecompMP signed. Nothing was changed."
    fi
    log "verified: SHA256SUMS is signed for $version, $zip_name is $have"

    # what is installed: never an older version over a newer one
    [ -f "$mod/mod.json" ] || { log "$mod: no mod.json, not a mod's folder"; finish 1 "This is not the MKWRecompMP mod's folder."; }
    installed=$(mod_json_version "$mod/mod.json")
    if older "$version" "$installed"; then
        log "refused: $version is older than the installed $installed"
        finish 2 "The update is older than the installed version. Nothing was changed."
    fi

    # ---- the mod's files
    zip_names "$work/stage/$zip_name" >"$work/stage/names" || : >"$work/stage/names"
    if ! [ -s "$work/stage/names" ] || ! names_ok <"$work/stage/names" || grep -qv '^mkwmp/' "$work/stage/names" ||
        ! zip_test "$work/stage/$zip_name" || ! zip_extract "$work/stage/$zip_name" "$work/unz/mod"; then
        log "NOT VERIFIED: $zip_name is damaged or holds a file outside mkwmp/"
        finish 2 "The update's package is damaged. Nothing was changed."
    fi
    inside=$(mod_json_version "$work/unz/mod/mkwmp/mod.json")
    if [ "$inside" != "$version" ]; then
        log "NOT VERIFIED: the package's mod.json says \"$inside\", not $version"
        finish 2 "The update's package is not the version it claims. Nothing was changed."
    fi
    pin="$work/stage/runtime.pin"
    rm -f "$pin"
    [ -f "$work/unz/mod/mkwmp/runtime.pin" ] && cp "$work/unz/mod/mkwmp/runtime.pin" "$pin"
    (cd "$work/unz/mod/mkwmp" && find . -type f) >"$work/stage/files"
    while IFS= read -r f; do
        rel=${f#./}
        plan_file m "$rel" "$work/unz/mod/mkwmp/$rel" || finish 6 "The update could not be written into the game's folder."
    done <"$work/stage/files"
    # a library of the old version that the new one no longer has must not stay: the runtime loads every one in plugin/
    if [ -d "$mod/plugin" ]; then
        (cd "$mod/plugin" && find . -type f) >"$work/stage/files"
        while IFS= read -r f; do
            rel=${f#./}
            grep -qxF "mkwmp/plugin/$rel" "$work/stage/names" || printf 'D m plugin/%s\n' "$rel" >>"$work/plan"
        done <"$work/stage/files"
    fi

    # ---- 3: the runtime this version needs
    if [ -f "$pin" ] && [ "$keep_runtime" = 0 ]; then
        variant=$PLATFORM
        v3=1
        for flag in avx2 fma bmi2; do grep -qw "$flag" /proc/cpuinfo 2>/dev/null || v3=0; done
        [ "$v3" = 1 ] || variant="$PLATFORM-noavx2"
        rt_version=$(pin_get "$pin" version)
        repo=$(pin_get "$pin" repo)
        rt_tag=$(pin_get "$pin" tag)
        game_id=$(pin_get "$pin" game_id)
        asset=$(pin_get "$pin" "$variant.asset")
        zip_sha=$(pin_get "$pin" "$variant.sha256")
        exe_sha=$(pin_get "$pin" "$variant.exe_sha256")
        other_exe=""
        [ "$v3" = 1 ] && other_exe=$(pin_get "$pin" "$PLATFORM-noavx2.exe_sha256")
        usable=1
        name_chars_ok "$rt_version" && name_chars_ok "$rt_tag" && name_chars_ok "$asset" && hex_ok "$zip_sha" 64 && hex_ok "$exe_sha" 64 || usable=0
        case "$repo" in */*/* | /* | */ | "" | *[!A-Za-z0-9._/-]*) usable=0 ;; */*) ;; *) usable=0 ;; esac
        [ -z "$game_id" ] || hex_ok "$game_id" 16 || usable=0
        case "$asset" in *.zip) ;; *) usable=0 ;; esac
        if [ "$usable" = 0 ]; then
            log "runtime.pin names no usable mkw-recomp build for $variant"
            finish 6 "This update needs a newer mkw-recomp that has no build for this PC. Nothing was changed."
        fi
        exe_have=$(sha256_of "$game/$RUNTIME_EXE")
        if [ "$exe_have" = "$exe_sha" ] || { [ -n "$other_exe" ] && [ "$exe_have" = "$other_exe" ]; }; then
            log "the runtime is mkw-recomp $rt_version already"
        else
            log "the runtime ($exe_have) is not mkw-recomp $rt_version: getting $asset"
            tell "Downloading mkw-recomp $rt_version..."
            case "$source" in "" | https://*) base="https://github.com/$repo/releases/download/$rt_tag" ;; esac
            fetch "$base" "$asset" || finish 6 "mkw-recomp $rt_version could not be downloaded. Nothing was changed."
            have=$(sha256_of "$work/stage/$asset")
            if [ "$have" != "$zip_sha" ]; then
                log "NOT VERIFIED: $asset is $have, the pin says $zip_sha"
                finish 2 "The mkw-recomp download is not the one this update names. Nothing was changed."
            fi
            zip_names "$work/stage/$asset" >"$work/stage/names" || : >"$work/stage/names"
            # the folder the zip's files are under: the one that holds the executable ("mkw-recomp/"), or none
            prefix=""
            if ! grep -qxF "$RUNTIME_EXE" "$work/stage/names"; then
                prefix=$(awk -F/ -v e="$RUNTIME_EXE" 'NF == 2 && $2 == e { print $1 "/"; exit }' "$work/stage/names")
            fi
            if ! names_ok <"$work/stage/names" || ! grep -qxF "$prefix$RUNTIME_EXE" "$work/stage/names" ||
                ! zip_extract "$work/stage/$asset" "$work/unz/game" "${prefix}setup/"; then
                log "NOT VERIFIED: $asset is damaged or holds no $RUNTIME_EXE"
                finish 2 "The mkw-recomp download is damaged. Nothing was changed."
            fi
            new_exe="$work/unz/game/$prefix$RUNTIME_EXE"
            have=$(sha256_of "$new_exe")
            if [ "$have" != "$exe_sha" ]; then
                log "NOT VERIFIED: $RUNTIME_EXE in $asset is $have, the pin says $exe_sha"
                finish 2 "The mkw-recomp download is not the one this update names. Nothing was changed."
            fi
            # the game code built on this PC must still be the new executable's: an update never makes it compile again
            if [ -f "$game/mkwgame.id" ]; then
                id=$(tr -d ' \t\r\n' <"$game/mkwgame.id" | cut -c1-16)
                if ! hex_ok "$id" 16 || ! LC_ALL=C grep -aqF "$id" "$new_exe" || { [ -n "$game_id" ] && [ "$game_id" != "$id" ]; }; then
                    log "refused: the game code here is \"$id\"; mkw-recomp $rt_version takes ${game_id:-another}"
                    finish 6 "This update needs a mkw-recomp that would have to build the game again. It was not installed. Nothing was changed."
                fi
                log "game code $id: accepted by mkw-recomp $rt_version"
            elif [ -n "$game_id" ] && ! LC_ALL=C grep -aqF "$game_id" "$new_exe"; then
                log "NOT VERIFIED: $RUNTIME_EXE does not hold the game id the pin names"
                finish 2 "The mkw-recomp download is not the one this update names. Nothing was changed."
            fi
            (cd "$work/unz/game/$prefix." && find . -type f) >"$work/stage/files"
            while IFS= read -r f; do
                rel=${f#./}
                preserved "$rel" && continue   # setup/, what was made from the player's game, settings, saves, mods
                plan_file g "$rel" "$work/unz/game/$prefix$rel" || finish 6 "The update could not be written into the game's folder."
            done <"$work/stage/files"
            log "mkw-recomp $rt_version: $(grep -c '^. g ' "$work/plan") files differ"
        fi
    elif [ -f "$pin" ]; then
        log "--keep-runtime: the runtime is left as it is"
    fi

    if ! [ -s "$work/plan" ]; then
        log "nothing to do: the install has every file of $version"
        rm -rf "$work/stage" "$work/new" "$work/unz" "$work/plan"
        finish 0
    fi

    # ---- 4: never while the game runs
    if ! wait_for_game; then
        log "the game is still running after $wait_seconds s: nothing was changed"
        rm -rf "$work/stage" "$work/new" "$work/unz" "$work/plan"
        finish 3 "The game is still running. MKWRecompMP was not updated: close the game and choose Update again."
    fi

    # ---- 5: the swap. The backup of the update before this one goes now, not earlier: until here it could be put back
    rm -rf "$work/backup"
    log "installing $version over ${installed:-?}: $(wc -l <"$work/plan" | tr -d ' ') files"
    swap "${installed:-?}"
    code=$?
    rm -rf "$work/stage" "$work/new" "$work/unz" "$work/plan"
    case "$code" in
        0)
            log "updated to $version; the files it replaced are in $work/backup (mkwmp-updater.sh --rollback puts them back)"
            finish 0
            ;;
        5) finish 5 "The update failed and could not be undone completely. The files it replaced are in $work/backup." ;;
        *) finish 4 "The update could not be installed (a file could not be replaced). Everything was put back." ;;
    esac
}

main "$@"
exit $?
