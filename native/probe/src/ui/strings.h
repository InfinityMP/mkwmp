// The mod's texts in the menu language. The English text in the source is the id: mkwmp_str("Friends") is the text of
// the current language, or the English text itself when this language has none (the catalogs are the launcher's, copied
// by tools/i18n/mod_catalog.py through native/probe/i18n/map.json into strings_*.c; what has no launcher text stays
// English, listed in native/probe/i18n/untranslated.txt). Nothing here draws or touches the game.
#ifndef MKWMP_STRINGS_H
#define MKWMP_STRINGS_H

#include <stddef.h>

// The source texts (sorted by bytes) and, per language, the same-index table of texts (NULL: none). Generated.
extern const char *const mkwmp_str_en[];
extern const int mkwmp_str_en_count;
extern const char *const mkwmp_str_names[];            // the launcher's catalog names: "de", "pt-BR", "zh-Hans"...
extern const char *const *const mkwmp_str_tables[];    // mkwmp_str_tables[i] belongs to mkwmp_str_names[i]

// The catalog (index into mkwmp_str_names) a runtime menu language uses, -1 for English: "pt-BR" the catalog of that
// name, "pt" Portuguese of Portugal, "zh-CN" and "zh-Hans" simplified, "zh-TW" and "zh-Hant" traditional, "es-419" and
// every other Spanish "es"; a language with no catalog (ca, gl, eu, uk, th, an unknown code) English.
int mkwmp_str_catalog_of(const char *language);
int mkwmp_str_languages(void);                         // how many catalogs there are

// The language the texts come in: a runtime code ("pt-BR"); NULL or "" English. Pages call it with
// MkwUiBuilder.language at the start of a build (ui_builder_ok does); the UI's start sets MkwUiApi.language first.
void mkwmp_str_set_language(const char *language);
// The catalog name in use ("pt-BR"), "en" for English.
const char *mkwmp_str_language(void);
// Changes whenever the language does: a copy of a table made for one value is stale for another.
unsigned mkwmp_str_generation(void);

// The text for en in the current language (en itself when there is none). A format string (%s, %d) comes back with
// the same specifiers in the same order; a {name} template with the same {names}.
const char *mkwmp_str(const char *en);
// The same for a given language (a runtime code), for tests and tools.
const char *mkwmp_str_in(const char *language, const char *en);
// 1 when the language has a text of its own for en.
int mkwmp_str_has(const char *language, const char *en);

// dst = src (both `bytes` long, an array of const char *: a table of texts) with each pointer replaced by its text.
void mkwmp_str_localize(void *dst, const void *src, size_t bytes);

// TR("text"): the text in the current language, from a function (never from an initializer).
#define TR(en) mkwmp_str(en)

// A table of texts a page keeps in English (a struct of const char * members and arrays of them), used by name as
// before:
//     static const struct {...} kReportEn = {...};
//     MKWMP_STR_TABLE(kReport, kReportEn)        // after the table: the function kReport_get_()
//     #define kReport (*kReport_get_())
// kReport.title is then the title in the current language, copied again only when the language changed.
#define MKWMP_STR_TABLE(name, en_table)                                                                         \
    static __typeof_unqual__(en_table) name##_loc_;                                                             \
    static unsigned name##_gen_;                                                                                \
    static const __typeof_unqual__(en_table) *name##_get_(void) {                                               \
        if (name##_gen_ != mkwmp_str_generation()) {                                                            \
            mkwmp_str_localize(&name##_loc_, &(en_table), sizeof name##_loc_);                                  \
            name##_gen_ = mkwmp_str_generation();                                                               \
        }                                                                                                       \
        return &name##_loc_;                                                                                    \
    }

#endif
