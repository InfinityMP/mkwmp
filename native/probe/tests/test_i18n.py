"""The mod's translations (work package M9): the launcher's CatalogTests rules in Python, and the same rules for what
tools/i18n/mod_catalog.py takes from them.

  python -I native/probe/tests/test_i18n.py

The launcher's catalogs (launcher/src/Mkwmp.App/i18n/*.json): one file per language of the selector, English has no
empty text, every catalog has exactly the keys of English with the same placeholders and nothing empty, the names that
are never translated (MKWMP, mkw-recomp, MKW) stay in the texts that have them. The mod's tables: every English text of
the sources is in map.json, every key it names exists, every language's text has the placeholders (or printf
specifiers, in the same order) of the English text, nothing is empty or machine made (a text is the launcher's or
absent), the generated files are not stale, and the report lists exactly what stays English.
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


class ModTables(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.files, cls.english, cls.tr, cls.problems, cls.mapping = m.generate()
        cls.en_cat = m.read_catalog("en")
        cls.sources = {s for (_f, _l, s) in m.scan_sources() if m.translatable(s)}

    def test_the_languages_are_the_launchers(self):
        self.assertEqual(sorted(LOCALES[1:]), sorted(m.LANGUAGES))

    def test_every_text_of_the_sources_is_in_the_map_and_nothing_else(self):
        self.assertEqual([], sorted(self.sources - set(self.mapping)))
        self.assertEqual([], sorted(set(self.mapping) - self.sources))

    def test_every_key_of_the_map_is_in_the_catalogs(self):
        bad = []
        for en, v in self.mapping.items():
            key = m.entry_of(v)[0]
            if key is not None and key not in self.en_cat:
                bad.append(key)
        self.assertEqual([], bad)

    def test_no_text_is_empty_and_each_has_the_placeholders_of_the_english(self):
        for lang in m.LANGUAGES:
            with self.subTest(lang):
                for en, text in self.tr[lang].items():
                    self.assertTrue(text.strip(), en)
                    self.assertEqual([x for x in m.specs_of(en)], [x for x in m.specs_of(text)], "%s -> %s" % (en, text))
                    self.assertEqual(holes(en), holes(text), "%s -> %s" % (en, text))

    def test_a_text_is_the_launchers_or_absent(self):
        # no text of the tables is made here: each is a launcher text with only its placeholders spelled the C way
        for lang in m.LANGUAGES:
            cat = m.read_catalog(lang)
            for en, text in self.tr[lang].items():
                key, args, rename = m.entry_of(self.mapping[en])
                want, why = m.convert(en, key, args, cat[key], rename)
                self.assertEqual(want, text)

    def test_the_names_that_are_never_translated_stay(self):
        for lang in m.LANGUAGES:
            with self.subTest(lang):
                bad = [en for en, text in self.tr[lang].items() if any(n in en and n not in text for n in NAMES)]
                self.assertEqual([], bad)

    def test_a_problem_is_only_a_placeholder_order_or_a_percent(self):
        for p in self.problems:
            self.assertTrue("order differs" in p or "% in the launcher text" in p, p)

    def test_the_generated_files_are_not_stale(self):
        for name, text in self.files.items():
            path = os.path.join(m.SRC_UI, name)
            with open(path, encoding="utf-8") as f:
                self.assertEqual(text, f.read(), name)
        with open(m.REPORT_FILE, encoding="utf-8") as f:
            self.assertEqual(m.report(self.english, self.tr, self.problems, self.mapping), f.read())

    def test_the_generator_is_deterministic(self):
        again = m.generate()
        self.assertEqual(self.files, again[0])

    def test_the_c_strings_are_the_texts(self):
        # the table of one language read back from the C source is the dictionary the generator holds
        path = os.path.join(m.SRC_UI, "strings_pt_BR.c")
        with open(path, encoding="utf-8") as f:
            rows = re.findall(r'^    (0|"(?:[^"\\]|\\.)*"),$', f.read(), re.M)
        self.assertEqual(len(self.english), len(rows))
        have = sum(1 for r in rows if r != "0")
        self.assertEqual(len(self.tr["pt-BR"]), have)
        for en, row in zip(self.english, rows):
            self.assertEqual(en in self.tr["pt-BR"], row != "0", en)


if __name__ == "__main__":
    unittest.main(verbosity=1)
