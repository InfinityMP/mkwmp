#!/usr/bin/env python3
"""The mod's translations: C tables generated from the launcher's catalogs.

The mod's pages keep their English text in the source (a table per page between `// i18n:begin` and `// i18n:end`, and
TR("...") where a string is used inline). The English text is the id: mkwmp_str("Friends") gives the text of the
current menu language, or the English text itself when there is none. native/probe/i18n/map.json says which key of the
launcher's catalogs (launcher/src/Mkwmp.App/i18n/*.json) has the same meaning as each English string; the generator
copies those texts into native/probe/src/ui/strings_*.c. Nothing is ever translated by a machine here: a string with no
launcher key stays English and is listed in native/probe/i18n/untranslated.txt.

  python tools/i18n/mod_catalog.py            write the generated files
  python tools/i18n/mod_catalog.py --check    exit 1 when they are stale (CI)
  python tools/i18n/mod_catalog.py --scan     list the strings the sources use that map.json does not know
  python tools/i18n/mod_catalog.py --suggest  for those, the launcher keys with the same or a close text

map.json: {"English text": "launcher.key"} or {"English text": {"key": "launcher.key", "args": ["name", "count"]}} or
{"English text": null} (no equivalent). "args" is for a printf-style English text ("%s ... %d"): the launcher's
placeholders ({name}) in the order of the C arguments; a translation that puts them in another order is skipped for that
language (never reordered: printf has no portable positional arguments). English texts that use {name} placeholders
themselves (the page fills them) need no "args"; the launcher text must have the same set.
"""
import argparse
import difflib
import json
import os
import re
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
PROBE = os.path.join(ROOT, "native", "probe")
SRC_UI = os.path.join(PROBE, "src", "ui")
CATALOGS = os.path.join(ROOT, "launcher", "src", "Mkwmp.App", "i18n")
MAP_FILE = os.path.join(PROBE, "i18n", "map.json")
REPORT_FILE = os.path.join(PROBE, "i18n", "untranslated.txt")

# the launcher's catalogs, by file name (Locales.cs); "en" is the id of the source text
LANGUAGES = ["de", "es", "fr", "it", "ja", "ko", "nl", "pl", "pt-BR", "pt-PT", "ru", "tr", "zh-Hans", "zh-Hant"]
SCAN_DIRS = [os.path.join(PROBE, "src", "ui"), os.path.join(PROBE, "src", "online")]

HOLE = re.compile(r"\{[A-Za-z_]+\}")
SPEC = re.compile(r"%(?:%|[-+ #0]*\d*(?:\.\d+)?(?:hh|h|ll|l|z|j|t)?[diuxXcsfg])")


def ident(text):
    return "".join(c if c.isalnum() else "_" for c in text)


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


TOKEN = re.compile(r'"(?:[^"\\\n]|\\.)*"|[A-Za-z_]\w*|\s+|.', re.S)


def literals(code, macros):
    """The strings of a C fragment: runs of adjacent literals (and macros that stand for one), each run one string."""
    out, run = [], None
    for m in TOKEN.finditer(code):
        t = m.group(0)
        if t[0] == '"':
            run = (run or "") + c_unescape(t[1:-1])
        elif t in macros and run is not None or (t in macros and t[0].isupper()):
            run = (run or "") + macros[t]
        elif t.isspace():
            continue
        else:
            if run is not None:
                out.append(run)
            run = None
    if run is not None:
        out.append(run)
    return out


def source_files():
    files = []
    for d in SCAN_DIRS:
        for name in sorted(os.listdir(d)):
            if name.endswith(".c") and not name.startswith("strings_"):
                files.append(os.path.join(d, name))
    return files


def read_macros():
    macros = {}
    for d in SCAN_DIRS:
        for name in sorted(os.listdir(d)):
            if name.endswith((".c", ".h")) and not name.startswith("strings_"):
                with open(os.path.join(d, name), encoding="utf-8") as f:
                    text = f.read()
                for m in re.finditer(r'^[ \t]*#define[ \t]+(DOT|STAR)[ \t]+((?:"(?:[^"\\\n]|\\.)*"[ \t]*)+)', text, re.M):
                    macros[m.group(1)] = "".join(c_unescape(x) for x in re.findall(r'"((?:[^"\\\n]|\\.)*)"', m.group(2)))
    return macros


def scan_sources():
    """[(file, line, English text)] in source order: the i18n regions' strings and every TR("...")."""
    macros = read_macros()
    found = []
    for path in source_files():
        with open(path, encoding="utf-8") as f:
            text = f.read()
        code = strip_comments(text)
        lines = code.split("\n")
        raw = text.split("\n")
        in_region = False
        buf, start = [], 0
        for i, l in enumerate(raw):
            tag = l.strip()
            if tag == "// i18n:begin":
                in_region, buf, start = True, [], i + 1
                continue
            if tag == "// i18n:end":
                in_region = False
                for s in literals("\n".join(buf), macros):
                    found.append((os.path.relpath(path, PROBE).replace("\\", "/"), start + 1, s))
                continue
            if in_region:
                buf.append(re.sub(r"^\s*#\s*define\s+\w+", "", lines[i]))   # a text in a #define: the text, not the name
        for m in re.finditer(r"\bTR\(\s*((?:\"(?:[^\"\\\n]|\\.)*\"\s*|DOT\s*|STAR\s*)+)\)", code):
            line = code.count("\n", 0, m.start()) + 1
            for s in literals(m.group(1), macros):
                found.append((os.path.relpath(path, PROBE).replace("\\", "/"), line, s))
    return found


IDENT_LIKE = re.compile(r"^[a-z0-9_.\-/:%]*$")


def translatable(s):
    """False for the empty text and for ids (notify_online, ntf.test), true for anything a player reads."""
    if not s.strip():
        return False
    if " " not in s and IDENT_LIKE.match(s) and (("_" in s) or ("." in s) or ("-" in s) or s.islower() or s.isdigit()):
        return False
    if not any(c.isalpha() for c in s):
        return False
    return True


# ---- the catalogs and the map ------------------------------------------------------------------------------------

def read_catalog(lang):
    with open(os.path.join(CATALOGS, lang + ".json"), encoding="utf-8") as f:
        return json.load(f)


def read_map():
    with open(MAP_FILE, encoding="utf-8") as f:
        return json.load(f)


def entry_of(value):
    """(key, args, rename) of a map value; key None for "no equivalent"."""
    if value is None:
        return None, None, None
    if isinstance(value, str):
        return value, None, None
    return value["key"], value.get("args"), value.get("rename")


def specs_of(text):
    return [m.group(0) for m in SPEC.finditer(text) if m.group(0) != "%%"]


def holes_of(text):
    return HOLE.findall(text)


def convert(en, key, args, catalog_text, rename=None):
    """The C text for one language, or (None, why). en: the source text; catalog_text: the launcher's. rename: the
    launcher's placeholder names the source text calls otherwise ({"server": "host"})."""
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
    else:
        if holes_of(en) != holes_of(catalog_text) and sorted(holes_of(en)) != sorted(holes_of(catalog_text)):
            return None, "placeholders differ: %s (English %s)" % (" ".join(holes_of(catalog_text)), " ".join(holes_of(en)))
        if "%" in en.replace("%%", ""):
            return None, "unhandled %"
        if "%" in catalog_text:   # the source text is plain: C may print the translation as a format
            return None, "a % in the launcher text, none in the source"
        return catalog_text, None


def load_all():
    """(sorted English strings, {lang: {en: text}}, report lines, mapped keys by English text)."""
    mapping = read_map()
    scanned = [s for (_f, _l, s) in scan_sources() if translatable(s)]
    english = sorted(set(scanned) | set(mapping), key=lambda s: s.encode("utf-8"))
    cats = {l: read_catalog(l) for l in LANGUAGES}
    en_cat = read_catalog("en")
    tr = {l: {} for l in LANGUAGES}
    problems = []
    for en in english:
        key, args, rename = entry_of(mapping.get(en))
        if key is None:
            continue
        if key not in en_cat:
            problems.append("%s: key %s is not in the catalogs" % (en, key))
            continue
        for lang in LANGUAGES:
            text, why = convert(en, key, args, cats[lang][key], rename)
            if text is None:
                problems.append("%s [%s] %s: %s" % (lang, key, en[:50], why))
                continue
            tr[lang][en] = text
    return english, tr, problems, mapping


# ---- output ------------------------------------------------------------------------------------------------------

def c_literal(text):
    out = ['"']
    for b in text.encode("utf-8"):
        c = chr(b)
        if c == '"' or c == "\\":
            out.append("\\" + c)
        elif c == "\n":
            out.append("\\n")
        elif 32 <= b < 127 and c != "?":
            out.append(c)
        else:
            out.append("\\%03o" % b)
    out.append('"')
    return "".join(out)


HEADER = "// Generated by tools/i18n/mod_catalog.py from native/probe/i18n/map.json and the launcher's catalogs: do not edit.\n"


def c_name(lang):
    return lang.replace("-", "_")


def generate():
    english, tr, problems, mapping = load_all()
    files = {}
    n = len(english)
    body = [HEADER, '#include "strings.h"\n\n', "// The source texts, sorted by bytes: an index here is the same in every language's table.\n"]
    body.append("const char *const mkwmp_str_en[%d] = {\n" % max(n, 1))
    for s in english:
        body.append("    %s,\n" % c_literal(s))
    if not n:
        body.append("    0,\n")
    body.append("};\nconst int mkwmp_str_en_count = %d;\n" % n)
    files["strings_en.c"] = "".join(body)
    for lang in LANGUAGES:
        out = [HEADER, '#include "strings.h"\n\n', "// %s: the launcher's texts, NULL where the launcher has no text with this meaning.\n" % lang]
        out.append("const char *const mkwmp_str_%s[%d] = {\n" % (c_name(lang), max(n, 1)))
        for s in english:
            t = tr[lang].get(s)
            out.append("    %s,\n" % ("0" if t is None else c_literal(t)))
        if not n:
            out.append("    0,\n")
        out.append("};\n")
        files["strings_%s.c" % c_name(lang)] = "".join(out)
    # the header of the tables: the language list
    h = [HEADER, "#ifndef MKWMP_STRINGS_TABLES_H\n#define MKWMP_STRINGS_TABLES_H\n\n"]
    h.append("// The launcher's catalogs, by name; mkwmp_str_tables[i] is the table of mkwmp_str_names[i].\n")
    h.append("#define MKWMP_STR_LANGS %d\n" % len(LANGUAGES))
    for lang in LANGUAGES:
        h.append("extern const char *const mkwmp_str_%s[];\n" % c_name(lang))
    h.append("\n#endif\n")
    files["strings_tables.h"] = "".join(h)
    t = [HEADER, '#include "strings.h"\n#include "strings_tables.h"\n\n']
    t.append("const char *const mkwmp_str_names[MKWMP_STR_LANGS] = {%s};\n" % ", ".join('"%s"' % l for l in LANGUAGES))
    t.append("const char *const *const mkwmp_str_tables[MKWMP_STR_LANGS] = {%s};\n" % ", ".join("mkwmp_str_%s" % c_name(l) for l in LANGUAGES))
    files["strings_index.c"] = "".join(t)
    return files, english, tr, problems, mapping


def report(english, tr, problems, mapping):
    lines = ["# What the mod shows in English whatever the language. Generated by tools/i18n/mod_catalog.py: do not edit.",
             "# %d texts; mapped to a launcher key: %d; translated per language:" % (len(english), sum(1 for s in english if entry_of(mapping.get(s))[0])),
             "# (a text may also be missing for a language: see the last section)",
             "# " + ", ".join("%s %d" % (l, len(tr[l])) for l in LANGUAGES), ""]
    lines.append("## No launcher text with this meaning (map.json: null or missing)")
    for s in english:
        if entry_of(mapping.get(s))[0] is None:
            lines.append(json.dumps(s, ensure_ascii=False))
    lines.append("")
    lines.append("## A language the launcher text cannot be used for (placeholders in another order, ...)")
    for p in problems:
        lines.append(p)
    return "\n".join(lines) + "\n"


def write(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true", help="fail when the generated files are stale")
    ap.add_argument("--scan", action="store_true", help="list source texts that map.json does not know")
    ap.add_argument("--suggest", action="store_true", help="with --scan: the launcher keys closest to each")
    a = ap.parse_args()
    if a.scan:
        known = set(read_map())
        seen = set()
        en_cat = read_catalog("en")
        for f, line, s in scan_sources():
            if translatable(s) and s not in known and s not in seen:
                seen.add(s)
                print("%s:%d: %s" % (f, line, json.dumps(s, ensure_ascii=False)))
                if a.suggest:
                    norm = lambda t: HOLE.sub("%", SPEC.sub("%", t)).lower()
                    cands = difflib.get_close_matches(norm(s), [norm(v) for v in en_cat.values()], n=3, cutoff=0.6)
                    for k, v in en_cat.items():
                        if norm(v) in cands:
                            print("      ? %s = %s" % (k, json.dumps(v, ensure_ascii=False)))
        return 0
    files, english, tr, problems, mapping = generate()
    files = dict(files)
    outputs = {os.path.join(SRC_UI, k): v for k, v in files.items()}
    outputs[REPORT_FILE] = report(english, tr, problems, mapping)
    if a.check:
        stale = []
        for path, text in outputs.items():
            try:
                with open(path, encoding="utf-8") as f:   # universal newlines: a checkout may have CRLF
                    have = f.read()
            except OSError:
                have = None
            if have != text:
                stale.append(os.path.relpath(path, ROOT))
        # a table of a language that is gone
        for name in os.listdir(SRC_UI):
            if name.startswith("strings_") and name.endswith(".c") and os.path.join(SRC_UI, name) not in outputs:
                stale.append(os.path.join("native", "probe", "src", "ui", name) + " (no longer generated)")
        if stale:
            print("stale (run python tools/i18n/mod_catalog.py): " + ", ".join(stale), file=sys.stderr)
            return 1
        print("up to date: %d texts, %d languages" % (len(english), len(LANGUAGES)))
        return 0
    os.makedirs(os.path.dirname(REPORT_FILE), exist_ok=True)
    for name in os.listdir(SRC_UI):
        if name.startswith("strings_") and name.endswith((".c", ".h")) and os.path.join(SRC_UI, name) not in outputs:
            os.remove(os.path.join(SRC_UI, name))
    for path, text in outputs.items():
        write(path, text)
    print("%d texts; translated: %s" % (len(english), ", ".join("%s %d" % (l, len(tr[l])) for l in LANGUAGES)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
