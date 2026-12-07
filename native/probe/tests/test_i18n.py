"""The mod's translations (work package M9): the launcher's CatalogTests rules in Python, and the rules of the mod's own
catalogs (native/probe/i18n/<lang>.json, which mkw-recomp reads from mods/mkwmp/i18n: mkw_ui.h, "Languages").

  python -I native/probe/tests/test_i18n.py

The launcher's catalogs (tools/i18n/launcher/*.json, kept from the retired launcher): one file per language of the selector, English has no
empty text, every catalog has exactly the keys of English with the same placeholders and nothing empty, the names that
are never translated (MKWMP, mkw-recomp, MKW) stay in the texts that have them.

The mod's catalogs: every K("key", "text") and TR("key", "text") of the sources is a key of en.json with that text and
nothing else is; every language has exactly the keys of en.json, nothing empty, the placeholders of the English text
and its printf specifiers in the same order (the mod prints some as formats: ui/strings.c refuses a text that differs);
the names that are never translated stay, the two names the project never spells are nowhere; a text is the launcher's
(map.json) or ours (i18n/src/<lang>.json), never both and never neither; the files are named as the runtime's menu
languages and are within its limits; the generated files are not stale.
"""
import json
import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "i18n"))
import mod_catalog as m  # noqa: E402

LOCALES = ["en", "de", "es", "fr", "it", "nl", "pl", "pt-BR", "pt-PT", "tr", "ru", "ja", "ko", "zh-Hans", "zh-Hant"]  # Core/Locales.cs
NAMES = ["MKWMP", "mkw-recomp", "MKW"]
# what a mod text keeps as it is, whatever the language
MOD_NAMES = NAMES + ["Nextendo", "nextendo.network", "mkwmp-voice", "mkwmp-camera", "Discord", "PIN", "SW-1234-5678-9012"]
# texts that name the game's version, which say its full name in Latin letters ("Mario Kart World %s"; issue #36):
# the only exception = {"nxversion.text"}
# never spelled, in any script: the console maker's name and the game's full name
# the only exception: the toast that names the game's version Nextendo refused, "Mario Kart World %s" (issue #36)
GAME_NAMED = {"nxversion.text"}
NEVER = ["nintendo", "mario kart", "任天堂", "マリオカート", "ニンテンドー",
         "닌텐도", "마리오", "нинтендо", "марио",
         "玛利欧", "瑪利歐", "馬力歐", "马力欧"]
HOLE = re.compile(r"\{[A-Za-z_]+\}")


def holes(text):
    return sorted(set(HOLE.findall(text)))


class LauncherCatalogs(unittest.TestCase):
    """CatalogTests.cs, on the files the mod copies from."""

    @classmethod
    def setUpClass(cls):
        cls.cat = {l: m.read_catalog(l) for l in LOCALES}

    def test_every_language_has_a_catalog_and_every_catalog_a_language(self):
        files = sorted(f[:-5] for f in os.listdir(m.CATALOGS) if f.endswith(".json"))
        self.assertEqual(sorted(LOCALES), files)

    def test_english_has_no_empty_text(self):
        self.assertEqual([], [k for k, v in self.cat["en"].items() if not v.strip()])

    def test_a_catalog_has_exactly_the_keys_of_english_with_the_same_placeholders(self):
        en = self.cat["en"]
        for lang in LOCALES[1:]:
            with self.subTest(lang):
                c = self.cat[lang]
                self.assertEqual([], sorted("missing: " + k for k in set(en) - set(c)))
                self.assertEqual([], sorted("not in en: " + k for k in set(c) - set(en)))
                self.assertEqual([], sorted("empty: " + k for k, v in c.items() if not v.strip()))
                self.assertEqual([], sorted("placeholders of %s: %s (en: %s)" % (k, holes(v), holes(en[k]))
                                            for k, v in c.items() if holes(v) != holes(en[k])))

    def test_a_catalog_keeps_the_names_that_are_never_translated(self):
        en = self.cat["en"]
        for lang in LOCALES[1:]:
            with self.subTest(lang):
                bad = [k for k, v in self.cat[lang].items() if any(n in en[k] and n not in v for n in NAMES)]
                self.assertEqual([], bad)


class ModCatalogs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.files, cls.c = m.generate()
        cls.disk = {}
        for name in sorted(os.listdir(m.I18N)):
            if name.endswith(".json") and name != "map.json":
                with open(os.path.join(m.I18N, name), "rb") as f:
                    cls.disk[name[:-5]] = f.read()
        cls.cat = {code: json.loads(raw.decode("utf-8")) for code, raw in cls.disk.items()}

    # ---- the sources and the files
    def test_the_sources_scan_clean_and_the_generator_has_nothing_to_fix(self):
        self.assertEqual([], m.scan_sources()[1])
        self.assertEqual([], self.c.problems)

    def test_the_languages_are_the_launchers_under_the_runtimes_codes(self):
        self.assertEqual(sorted(LOCALES[1:]), sorted(m.LANGUAGES))
        codes = sorted(["en"] + [m.code_of(l) for l in m.LANGUAGES])
        self.assertEqual(codes, sorted(self.cat))                      # one file each, and no file of another name
        self.assertEqual([], [c for c in codes if c not in m.RUNTIME_LANGUAGES])
        self.assertIn("pt", codes)                                     # the launcher's pt-PT is the runtime's "pt"
        self.assertNotIn("pt-PT", codes)
        self.assertNotIn("es-419", codes)                              # reads es.json by the runtime's chain

    def test_every_key_of_the_sources_is_in_english_with_its_text_and_nothing_else(self):
        self.assertGreater(len(self.c.keys), 600)
        self.assertEqual(self.c.keys, self.cat["en"])
        for key in self.c.keys:
            self.assertRegex(key, m.KEY)

    def test_a_file_is_within_the_runtimes_limits(self):
        for code, raw in self.disk.items():
            with self.subTest(code):
                self.assertFalse(raw.startswith(b"\xef\xbb\xbf"))
                self.assertNotIn(b"\r", raw)
                self.assertEqual([], m.limits(raw.decode("utf-8"), code + ".json"))
                self.assertLessEqual(len(raw), m.FILE_MAX)
        self.assertLessEqual(sum(len(r) for r in self.disk.values()), 4 << 20)   # all of them held at once

    # ---- every language against English
    def test_a_language_has_exactly_the_keys_of_english(self):
        en = self.cat["en"]
        for code, cat in self.cat.items():
            with self.subTest(code):
                self.assertEqual([], sorted("missing: " + k for k in set(en) - set(cat)))
                self.assertEqual([], sorted("not in en: " + k for k in set(cat) - set(en)))

    def test_no_text_is_empty_and_each_has_the_placeholders_and_specifiers_of_the_english(self):
        en = self.cat["en"]
        for code, cat in self.cat.items():
            with self.subTest(code):
                bad = []
                for key, text in cat.items():
                    why = m.check_text(en[key], text)
                    if why is None and m.specs_of(text) != m.specs_of(en[key]):
                        why = "specifiers"
                    if why is None and holes(text) != holes(en[key]):
                        why = "placeholders"
                    if why is None and (text != text.strip() or ("\n" in text) != ("\n" in en[key])):
                        why = "space or line break"
                    if why:
                        bad.append("%s: %s: %r" % (key, why, text))
                self.assertEqual([], bad)

    def test_the_names_that_are_never_translated_stay(self):
        en = self.cat["en"]
        for code, cat in self.cat.items():
            with self.subTest(code):
                # a launcher text answers to the launcher's rule (it may say "your account" where English names the
                # network); a text written for the mod keeps every name
                lang = {m.code_of(l): l for l in m.LANGUAGES}.get(code)
                ours = lambda k: lang is None or self.c.origin[lang][k] == "ours"
                bad = ["%s: %s: %r" % (k, n, v) for k, v in cat.items() for n in (MOD_NAMES if ours(k) else NAMES)
                       if n in en[k] and n not in v]
                self.assertEqual([], bad)

    def test_the_two_names_the_project_never_spells_are_nowhere(self):
        for code, cat in self.cat.items():
            with self.subTest(code):
                said = {k: v.lower().replace("mario kart world %s", "") if k in GAME_NAMED else v.lower()
                        for k, v in cat.items()}
                bad = [k for k, v in said.items() if any(n in v for n in NEVER)]
                self.assertEqual([], bad)

    def test_a_language_is_really_translated(self):
        # a text equal to the English one is a name, a pattern or a word the language shares: never most of a file
        en = self.cat["en"]
        for code, cat in self.cat.items():
            if code == "en":
                continue
            with self.subTest(code):
                same = [k for k, v in cat.items() if v == en[k] and len(en[k].split()) >= 4]
                self.assertEqual([], same)
                self.assertLess(sum(1 for k, v in cat.items() if v == en[k]), len(en) // 8)

    # ---- where a text comes from
    def test_a_text_is_the_launchers_or_ours_never_both_never_neither(self):
        for lang in m.LANGUAGES:
            with self.subTest(lang):
                origin = self.c.origin[lang]
                self.assertEqual(set(self.c.keys), set(origin))
                ours = {k for k, o in origin.items() if o == "ours"}
                self.assertEqual(ours, set(m.read_ours(lang)))          # src/<lang>.json is exactly what is ours
                self.assertGreater(len(ours), 300)
                self.assertGreater(len(origin) - len(ours), 300)
                cat = m.read_catalog(lang)
                for key, o in origin.items():
                    if o == "launcher":
                        lkey, args, rename = m.entry_of(self.c.mapping[key])
                        self.assertEqual(m.convert(self.c.keys[key], args, cat[lkey], rename)[0], self.c.text[lang][key])
                    else:
                        self.assertEqual(m.read_ours(lang)[key], self.c.text[lang][key])

    def test_every_key_of_the_map_is_a_key_of_the_sources_and_of_the_launcher(self):
        en_cat = m.read_catalog("en")
        self.assertEqual([], [k for k in self.c.mapping if k not in self.c.keys])
        self.assertEqual([], [k for k, v in self.c.mapping.items() if m.entry_of(v)[0] not in en_cat])

    def test_a_launcher_text_is_only_left_out_for_its_placeholder_order_or_a_percent(self):
        for lang, key, lkey, why in self.c.unusable:
            self.assertTrue("order differs" in why or "% in the launcher text" in why, "%s %s: %s" % (lang, key, why))
            self.assertEqual("ours", self.c.origin[lang].get(key))

    def test_one_english_text_has_one_translation_in_ours(self):
        # two keys with the same English wording, both ours: the same text (they were written once)
        for lang in m.LANGUAGES:
            with self.subTest(lang):
                seen, bad = {}, []
                for key, o in self.c.origin[lang].items():
                    if o != "ours":
                        continue
                    en, text = self.c.keys[key], self.c.text[lang][key]
                    if seen.setdefault(en, text) != text:
                        bad.append(key)
                self.assertEqual([], bad)

    # ---- the generator
    def test_the_generated_files_are_not_stale(self):
        for path, text in self.files.items():
            with open(path, encoding="utf-8") as f:
                self.assertEqual(text, f.read(), os.path.basename(path))

    def test_the_generator_is_deterministic(self):
        self.assertEqual(self.files, m.generate()[0])

    def test_the_report_counts_what_the_catalogs_hold(self):
        with open(m.REPORT_FILE, encoding="utf-8") as f:
            rep = f.read()
        for lang in m.LANGUAGES:
            row = "%-9s %-13s %8d %5d" % (lang, m.code_of(lang) + ".json", self.c.count(lang, "launcher"), self.c.count(lang, "ours"))
            self.assertIn(row, rep)
            self.assertEqual(len(self.c.keys), self.c.count(lang, "launcher") + self.c.count(lang, "ours"))

    def test_the_rule_for_a_text_refuses_what_the_mod_would(self):
        self.assertIsNone(m.check_text("%d of %d online", "%d de %d online"))
        self.assertIsNotNone(m.check_text("%d of %d online", "%s de %d"))
        self.assertIsNotNone(m.check_text("%s is online", "%s (%d)"))
        self.assertIsNotNone(m.check_text("About", "100% About"))
        self.assertIsNotNone(m.check_text("Used %d names", "%d, 100% sure"))
        self.assertIsNone(m.check_text("You have %s.", "%s (100%%)."))
        self.assertIsNotNone(m.check_text("The policy of {host}", "The policy"))
        self.assertIsNotNone(m.check_text("About", " "))
        self.assertIsNotNone(m.check_text("About", "x" * 4096))


if __name__ == "__main__":
    unittest.main(verbosity=1)
