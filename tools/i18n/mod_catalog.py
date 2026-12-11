#!/usr/bin/env python3
"""The mod's catalogs: native/probe/i18n/<lang>.json, which mkw-recomp reads from mods/mkwmp/i18n/ (mkw_ui.h,
"Languages") and build_plugin.py --package copies there.

A text of the mod has a stable key and its English wording, side by side in the C source: K("servers.title",
"Servers") in a page's table, TR("about.reading", "Reading...") inline (native/probe/src/ui/strings.h). The English
wording is what the mod shows when the runtime has no text for the key. This script reads the keys out of the sources
and writes one catalog per language:

  en.json          the English wording of every key, from the sources
  <lang>.json      for each language of the launcher, every key, from two places:
                     - the launcher's own catalog (tools/i18n/launcher/<lang>.json: the retired launcher's), where
                       native/probe/i18n/map.json names the launcher key with the same meaning;
                     - native/probe/i18n/src/<lang>.json, the texts written for the mod ("ours"): every key the
                       launcher has no text for, and the ones whose launcher text cannot be used as it is in that
                       language (see convert).
                   A key is never in both: src/<lang>.json holds exactly what the launcher does not give.
  report.txt       per language, how many texts are the launcher's and how many ours, and which launcher texts could
                   not be used

The file names are the runtime's menu language codes: the launcher's pt-PT is the runtime's "pt" (pt.json; pt-BR.json
is Brazil's), "es" also serves es-419 and "zh-Hans" / "zh-Hant" are spelled alike. A menu language with no file (ca,
gl, eu, uk, th, vi, id, ar, hi) reads en.json by the runtime's chain.

  python tools/i18n/mod_catalog.py            write the catalogs and the report
  python tools/i18n/mod_catalog.py --check    exit 1 when they are stale or a text is missing (CI)
  python tools/i18n/mod_catalog.py --todo     per language, the keys src/<lang>.json still lacks (JSON on stdout)
  python tools/i18n/mod_catalog.py --suggest  for the keys with no launcher key, launcher texts with a close wording

map.json: {"mod.key": "launcher.key"} or {"mod.key": {"key": "launcher.key", "args": ["name", "count"]}} or
{..., "rename": {"server": "host"}}. "args" is for a printf-style English text ("%s ... %d"): the launcher's
placeholders ({name}) in the order of the C arguments; a translation that puts them in another order is not used for
that language (never reordered: printf has no portable positional arguments) and the text is written in
src/<lang>.json instead, in the order of the English one. English texts that use {name} placeholders themselves (the
page fills them) need no "args"; the launcher text must have the same set ("rename" where it calls one otherwise).
"""
import argparse
import difflib
import json
import os
import re
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
PROBE = os.path.join(ROOT, "native", "probe")
CATALOGS = os.path.join(ROOT, "tools", "i18n", "launcher")   # the retired launcher's catalogs, kept as data
I18N = os.path.join(PROBE, "i18n")
OURS = os.path.join(I18N, "src")
MAP_FILE = os.path.join(I18N, "map.json")
REPORT_FILE = os.path.join(I18N, "report.txt")

# the launcher's catalogs, by file name (Locales.cs), and the runtime's code each is shipped under
LANGUAGES = ["de", "es", "fr", "it", "ja", "ko", "nl", "pl", "pt-BR", "pt-PT", "ru", "tr", "zh-Hans", "zh-Hant"]
RUNTIME_CODE = {"pt-PT": "pt"}
# every menu language of the runtime (mkw_ui.h): a catalog of another name is never read
RUNTIME_LANGUAGES = ["en", "ja", "fr", "de", "it", "es", "nl", "pt", "pt-BR", "ru", "zh-Hans", "zh-Hant", "ko", "es-419",
                     "ca", "gl", "eu", "pl", "tr", "uk", "th", "vi", "id", "ar", "hi"]
SCAN_DIRS = [os.path.join(PROBE, "src", "ui"), os.path.join(PROBE, "src", "online")]
# the shared mod core's sources with texts (the submodule npln/), and the names build.py's PRODUCT gives them
MODCORE = os.path.join(ROOT, "npln", "mod-core", "src", "online")
MODCORE_FILES = ["bugreport.c", "update.c"]
PRODUCT = {"NPLN_PRODUCT_ID": "mkwmp", "NPLN_PRODUCT_NAME": "MKWRecompMP", "REPO": "InfinityMP/MKWRecompMP"}

# the runtime's limits for a catalog (mkw_ui.h)
KEY = re.compile(r"^[A-Za-z0-9._\-:/]{1,63}$")
TEXT_MAX = 4095
FILE_MAX = 1 << 20
ENTRIES_MAX = 8192

HOLE = re.compile(r"\{[A-Za-z_]+\}")
SPEC = re.compile(r"%(?:%|[-+ #0]*\d*(?:\.\d+)?(?:hh|h|ll|l|z|j|t)?[diuxXcsfg])")


def code_of(lang):
    return RUNTIME_CODE.get(lang, lang)


# ---- reading the C sources ---------------------------------------------------------------------------------------

def strip_comments(text):
    """text without // and /* */ comments (string literals untouched), line structure kept."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c == '"':
            j = i + 1
            while j < n and text[j] != '"':
                j += 2 if text[j] == "\\" else 1
            out.append(text[i : j + 1])
            i = j + 1
        elif c == "'":
            j = i + 1
            while j < n and text[j] != "'":
                j += 2 if text[j] == "\\" else 1
            out.append(text[i : j + 1])
            i = j + 1
        elif text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def c_unescape(body):
    """The text a C string literal's body stands for (UTF-8)."""
    out = bytearray()
    i, n = 0, len(body)
    simple = {"n": 10, "t": 9, "r": 13, "\\": 92, '"': 34, "'": 39, "0": 0, "a": 7, "b": 8, "f": 12, "v": 11, "?": 63}
    while i < n:
        c = body[i]
        if c != "\\":
            out += c.encode("utf-8")
            i += 1
            continue
        i += 1
        e = body[i]
        if e == "x":
            j = i + 1
            while j < n and body[j] in "0123456789abcdefABCDEF":
                j += 1
            out.append(int(body[i + 1 : j], 16) & 255)
            i = j
        elif e in "01234567":
            j = i
            while j < n and j < i + 3 and body[j] in "01234567":
                j += 1
            out.append(int(body[i:j], 8) & 255)
            i = j
        elif e == "u" or e == "U":
            w = 4 if e == "u" else 8
            out += chr(int(body[i + 1 : i + 1 + w], 16)).encode("utf-8")
            i += 1 + w
        else:
            out.append(simple[e])
            i += 1
    return out.decode("utf-8")


LITERAL = r'"(?:[^"\\\n]|\\.)*"'
NAMES = "|".join(["DOT", "STAR", *PRODUCT])
RUN = r"(?:%s|%s)(?:\s*(?:%s|%s))*" % (LITERAL, NAMES, LITERAL, NAMES)
# K("key", "text" ...) and TR("key", "text" ...): the text is a run of adjacent literals and DOT / STAR
USE = re.compile(r'\b(K|TR)\(\s*"([^"\\\n]*)"\s*,\s*(%s)\s*\)' % RUN)
ANY_USE = re.compile(r"(?<!#define )\b(?:K|TR)\(")


def run_text(run, macros):
    out = ""
    for m in re.finditer(r"%s|%s" % (LITERAL, NAMES), run):
        t = m.group(0)
        out += c_unescape(t[1:-1]) if t[0] == '"' else macros[t]
    return out


def source_files():
    files = []
    for d in SCAN_DIRS:
        for name in sorted(os.listdir(d)):
            if name.endswith(".c"):
                files.append(os.path.join(d, name))
    return files + [os.path.join(MODCORE, name) for name in MODCORE_FILES]


def read_macros():
    macros = dict(PRODUCT)
    for d in SCAN_DIRS:
        for name in sorted(os.listdir(d)):
            if name.endswith((".c", ".h")):
                with open(os.path.join(d, name), encoding="utf-8") as f:
                    text = f.read()
                for m in re.finditer(r'^[ \t]*#define[ \t]+(DOT|STAR)[ \t]+((?:"(?:[^"\\\n]|\\.)*"[ \t]*)+)', text, re.M):
                    macros[m.group(1)] = "".join(c_unescape(x) for x in re.findall(r'"((?:[^"\\\n]|\\.)*)"', m.group(2)))
    return macros


def scan_sources():
    """([(file, line, key, English text)] in source order, [problems]): every K("key", "...") and TR("key", "...")."""
    macros = read_macros()
    found, problems = [], []
    for path in source_files():
        with open(path, encoding="utf-8") as f:
            code = strip_comments(f.read())
        rel = os.path.relpath(path, PROBE).replace("\\", "/")
        taken = set()
        for m in USE.finditer(code):
            taken.add(m.start())
            found.append((rel, code.count("\n", 0, m.start()) + 1, m.group(2), run_text(m.group(3), macros)))
        for m in ANY_USE.finditer(code):
            if m.start() not in taken:
                problems.append("%s:%d: a K( or TR( that is not (\"key\", \"text\")" % (rel, code.count("\n", 0, m.start()) + 1))
    return found, problems


def source_keys():
    """({key: English text} in source order, [problems])."""
    found, problems = scan_sources()
    keys = {}
    for rel, line, key, en in found:
        if not KEY.match(key):
            problems.append("%s:%d: %r is not a key (1 to 63 of letters, digits and . _ - : /)" % (rel, line, key))
        elif not en.strip():
            problems.append("%s:%d: %s has no text" % (rel, line, key))
        elif key in keys and keys[key] != en:
            problems.append("%s:%d: %s has two English texts: %r and %r" % (rel, line, key, keys[key], en))
        else:
            keys[key] = en
    return keys, problems


# ---- the catalogs and the map ------------------------------------------------------------------------------------

def read_json(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def read_catalog(lang):
    return read_json(os.path.join(CATALOGS, lang + ".json"))


def read_map():
    return read_json(MAP_FILE)


def read_ours(lang):
    path = os.path.join(OURS, lang + ".json")
    return read_json(path) if os.path.exists(path) else {}


def entry_of(value):
    """(key, args, rename) of a map value."""
    if isinstance(value, str):
        return value, None, None
    return value["key"], value.get("args"), value.get("rename")


def specs_of(text):
    return [m.group(0) for m in SPEC.finditer(text) if m.group(0) != "%%"]


def holes_of(text):
    return HOLE.findall(text)


def convert(en, args, catalog_text, rename=None):
    """The mod's text for one language from the launcher's, or (None, why). en: the English wording of the mod's key;
    rename: the launcher's placeholder names the mod's text calls otherwise ({"server": "host"})."""
    specs = specs_of(en)
    if rename and not specs:
        for old, new in rename.items():
            catalog_text = catalog_text.replace("{" + old + "}", "{" + new + "}")
    if specs:
        if args is None or len(args) != len(specs):
            return None, "map: args needed (%d specs in the English text)" % len(specs)
        order = [h[1:-1] for h in holes_of(catalog_text)]
        if order != list(args):
            if sorted(order) == sorted(args):
                return None, "placeholder order differs: " + " ".join(order)
            return None, "placeholders differ: " + " ".join(order)
        # the English text is a printf format: a literal % in the translation is doubled
        text = catalog_text.replace("%", "%%")
        for h, spec in zip(args, specs):
            text = text.replace("{" + h + "}", spec, 1)
        if HOLE.search(text):
            return None, "placeholders left"
        return text, None
    if sorted(holes_of(en)) != sorted(holes_of(catalog_text)):
        return None, "placeholders differ: %s (English %s)" % (" ".join(holes_of(catalog_text)), " ".join(holes_of(en)))
    if "%" in en:
        return None, "unhandled %"
    if "%" in catalog_text:   # the source text is plain: the mod takes no % in a text whose English one has none
        return None, "a % in the launcher text, none in the source"
    return catalog_text, None


def check_text(en, text):
    """None, or why text cannot stand where en is shown: the mod's own rule (strings.c fits) and the runtime's."""
    if not isinstance(text, str) or not text.strip():
        return "empty"
    if specs_of(text) != specs_of(en):
        return "printf specifiers %s, English %s" % (specs_of(text), specs_of(en))
    if "%" in SPEC.sub("", text) or ("%" in text and "%" not in en):
        return "a stray %"
    if sorted(holes_of(text)) != sorted(holes_of(en)):
        return "placeholders %s, English %s" % (holes_of(text), holes_of(en))
    if len(text.encode("utf-8")) > TEXT_MAX:
        return "longer than %d bytes" % TEXT_MAX
    if text[0] == "\x01":
        return "starts with the mark of a key"
    return None


class Catalogs:
    """Everything the generator knows: .keys {key: English}, .text {lang: {key: text}}, .origin {lang: {key:
    "launcher" | "ours"}}, .unusable [(lang, key, launcher key, why)], .problems [what must be fixed]."""

    def __init__(self):
        self.keys, self.problems = source_keys()
        self.mapping = read_map()
        self.text = {l: {} for l in LANGUAGES}
        self.origin = {l: {} for l in LANGUAGES}
        self.unusable = []
        self.ours = {l: read_ours(l) for l in LANGUAGES}
        en_cat = read_catalog("en")
        cats = {l: read_catalog(l) for l in LANGUAGES}
        for key in self.mapping:
            if key not in self.keys:
                self.problems.append("map.json: %s is not a key of the sources" % key)
        for key, en in self.keys.items():
            why = check_text(en, en)
            if why:
                self.problems.append("%s: the English text: %s" % (key, why))
            lkey = args = rename = None
            if key in self.mapping:
                lkey, args, rename = entry_of(self.mapping[key])
                if lkey not in en_cat:
                    self.problems.append("map.json: %s -> %s is not in the launcher's catalogs" % (key, lkey))
                    lkey = None
            for lang in LANGUAGES:
                text = None
                if lkey is not None:
                    text, why = convert(en, args, cats[lang][lkey], rename)
                    if text is None:
                        self.unusable.append((lang, key, lkey, why))
                if text is not None:
                    self.text[lang][key], self.origin[lang][key] = text, "launcher"
                    if key in self.ours[lang]:
                        self.problems.append("src/%s.json: %s is the launcher's (%s): take it out" % (lang, key, lkey))
                elif key in self.ours[lang]:
                    self.text[lang][key], self.origin[lang][key] = self.ours[lang][key], "ours"
                else:
                    self.problems.append("src/%s.json: %s is missing (%r)" % (lang, key, en))
                if key in self.text[lang]:
                    why = check_text(en, self.text[lang][key])
                    if why:
                        self.problems.append("%s [%s] %s: %s" % (lang, self.origin[lang][key], key, why))
        for lang in LANGUAGES:
            for key in self.ours[lang]:
                if key not in self.keys:
                    self.problems.append("src/%s.json: %s is not a key of the sources" % (lang, key))

    def missing(self, lang):
        """{key: English} of what src/<lang>.json lacks."""
        return {k: en for k, en in self.keys.items() if k not in self.text[lang]}

    def count(self, lang, origin):
        return sum(1 for o in self.origin[lang].values() if o == origin)


# ---- output ------------------------------------------------------------------------------------------------------

def dump(table):
    """A catalog as the runtime reads it: one flat object, sorted, one entry a line."""
    return json.dumps(dict(sorted(table.items())), ensure_ascii=False, indent=1) + "\n"


def report(c):
    lines = ["# The mod's catalogs, by where each text comes from. Generated by tools/i18n/mod_catalog.py: do not edit.",
             "# %d keys. A text is the launcher's (map.json names the launcher key) or ours (i18n/src/<lang>.json)." % len(c.keys),
             "", "language  file          launcher  ours"]
    for lang in LANGUAGES:
        lines.append("%-9s %-13s %8d %5d" % (lang, code_of(lang) + ".json", c.count(lang, "launcher"), c.count(lang, "ours")))
    lines += ["", "## Launcher texts that could not be used as they are (written in i18n/src/<lang>.json instead)"]
    for lang, key, lkey, why in c.unusable:
        lines.append("%s %s [%s]: %s" % (lang, key, lkey, why))
    return "\n".join(lines) + "\n"


def generate():
    """({path: text} of every generated file, the Catalogs)."""
    c = Catalogs()
    files = {os.path.join(I18N, "en.json"): dump(c.keys)}
    for lang in LANGUAGES:
        files[os.path.join(I18N, code_of(lang) + ".json")] = dump(c.text[lang])
    files[REPORT_FILE] = report(c)
    return files, c


def limits(path_or_text, name):
    """[problems] of a catalog against the runtime's limits; text: the file's content."""
    out = []
    raw = path_or_text.encode("utf-8")
    if len(raw) > FILE_MAX:
        out.append("%s: %d bytes, over 1 MiB" % (name, len(raw)))
    table = json.loads(path_or_text)
    if not isinstance(table, dict):
        return out + ["%s: not an object" % name]
    if len(table) > ENTRIES_MAX:
        out.append("%s: %d entries, over %d" % (name, len(table), ENTRIES_MAX))
    for k, v in table.items():
        if not KEY.match(k):
            out.append("%s: %r is not a key" % (name, k))
        if not isinstance(v, str):
            out.append("%s: %s is not a text" % (name, k))
        elif len(v.encode("utf-8")) > TEXT_MAX:
            out.append("%s: %s is longer than %d bytes" % (name, k, TEXT_MAX))
    return out


def write(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def generated_names():
    """The catalogs and the report a run writes, by file name."""
    return {"en.json", "report.txt"} | {code_of(l) + ".json" for l in LANGUAGES}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true", help="fail when the generated files are stale or a text is missing")
    ap.add_argument("--todo", action="store_true", help="the keys each src/<lang>.json lacks, as JSON")
    ap.add_argument("--suggest", action="store_true", help="launcher texts close to the keys with no launcher key")
    a = ap.parse_args()
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    files, c = generate()
    if a.todo:
        print(json.dumps({l: c.missing(l) for l in LANGUAGES}, ensure_ascii=False, indent=1))
        return 0
    if a.suggest:
        en_cat = read_catalog("en")
        norm = lambda t: HOLE.sub("%", SPEC.sub("%", t)).lower()
        for key, en in c.keys.items():
            if key in c.mapping:
                continue
            cands = difflib.get_close_matches(norm(en), [norm(v) for v in en_cat.values()], n=3, cutoff=0.6)
            for k, v in en_cat.items():
                if norm(v) in cands:
                    print("%s %s\n      ? %s = %s" % (key, json.dumps(en, ensure_ascii=False), k, json.dumps(v, ensure_ascii=False)))
        return 0
    for path, text in files.items():
        if path.endswith(".json"):
            c.problems += limits(text, os.path.basename(path))
    if c.problems:
        for p in c.problems[:60]:
            print(p, file=sys.stderr)
        if len(c.problems) > 60:
            print("... and %d more" % (len(c.problems) - 60), file=sys.stderr)
        return 1
    stray = [n for n in os.listdir(I18N) if n.endswith(".json") and n != "map.json" and n not in generated_names()]
    if a.check:
        stale = []
        for path, text in files.items():
            try:
                with open(path, encoding="utf-8") as f:   # universal newlines: a checkout may have CRLF
                    have = f.read()
            except OSError:
                have = None
            if have != text:
                stale.append(os.path.relpath(path, ROOT))
        stale += [os.path.join("native", "probe", "i18n", n) + " (no longer generated)" for n in stray]
        if stale:
            print("stale (run python tools/i18n/mod_catalog.py): " + ", ".join(stale), file=sys.stderr)
            return 1
        print("up to date: %d keys, %d languages and en" % (len(c.keys), len(LANGUAGES)))
        return 0
    for n in stray:
        os.remove(os.path.join(I18N, n))
    for path, text in files.items():
        write(path, text)
    print("%d keys; launcher + ours: %s" % (len(c.keys), ", ".join(
        "%s %d+%d" % (code_of(l), c.count(l, "launcher"), c.count(l, "ours")) for l in LANGUAGES)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
