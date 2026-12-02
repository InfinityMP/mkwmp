// The mod's texts in the menu language, through mkw-recomp's catalogs for mods (mkw_ui.h, "Languages"). A text has a
// stable key and its English wording, side by side in the source:
//     K("servers.title", "Servers")                       in a page's table of texts
//     TR("about.running_game", "Running in the game.")    where a text is used inline
// The translations are files, not code: <mod folder>/i18n/<lang>.json (native/probe/i18n/*.json, written by
// tools/i18n/mod_catalog.py from the launcher's catalogs and from native/probe/i18n/src/). The runtime picks the text
// (the menu language, then its base language, then en.json); the English wording in the source is what shows when no
// catalog has the key, when the catalog's text does not fit the English one (see mkwmp_str), and on a runtime from
// before the catalogs (no MkwUiApi.text): nothing of a translation is compiled into the mod. Nothing here draws or
// touches the game.
#ifndef MKWMP_STRINGS_H
#define MKWMP_STRINGS_H

#include <stddef.h>

#include "../unqual.h"

struct MkwUiApi;

// A text with its key, as one constant: the mark, the key, a NUL, the English wording. It is a `const char *` like
// any other text (a table of texts stays a struct of them), but only mkwmp_str and the two readers below make sense
// of it: print it through one of them, never as it is.
#define K(key, en) "\001" key "\0" en
// 1 when text was written with K().
static inline int mkwmp_str_keyed(const char *text) { return text && text[0] == '\001'; }
// The key of a K() text (NULL for any other text) and its English wording (any other text: itself; NULL: "").
const char *mkwmp_str_key(const char *text);
const char *mkwmp_str_en(const char *text);

// The table the texts come from: the running UI's (ui.c sets it when the UI starts and NULL when it stops; the
// runtime's texts are valid until then). A table without MkwUiApi.text (an older runtime) counts as none: English.
void mkwmp_str_set_api(const struct MkwUiApi *ui);
// 1 when the runtime looks the mod's keys up (a registration then carries its key: the runtime shows the title in the
// language of each frame).
int mkwmp_str_catalogs(void);

// The menu language as the runtime names it ("pt-BR"; NULL or "": "en"). Pages call it with MkwUiBuilder.language at
// the start of a build (ui_builder_ok does). The runtime needs no telling: this only says when a page's copy of its
// table (below) is of another language.
void mkwmp_str_set_language(const char *language);
const char *mkwmp_str_language(void);
// Changes whenever the language or the table does: a copy of a table made for one value is stale for another.
unsigned mkwmp_str_generation(void);

// The text of a K() constant in the menu language of this moment: the runtime's for its key, or the English wording
// when there is none. A catalog is a file anyone can edit, and the mod prints some texts as formats, so a text is only
// taken when it fits the English one: the same printf specifiers in the same order (and no % at all where the English
// text has none), else the English wording. Any other text comes back as it is; NULL as "". Any thread. The result is
// the runtime's (valid until the UI closes) or the constant's.
const char *mkwmp_str(const char *text);

// dst = src (both `bytes` long, an array of const char *: a table of texts) with each pointer replaced by its text.
void mkwmp_str_localize(void *dst, const void *src, size_t bytes);

// TR("key", "English"): the text in the menu language, from a function (never from an initializer).
#define TR(key, en) mkwmp_str(K(key, en))

// A table of texts a page keeps (a struct of const char * members and arrays of them, each K("key", "English")),
// used by name as before:
//     static const struct {...} kReportEn = {.title = K("report.title", "Report Abuse"), ...};
//     MKWMP_STR_TABLE(kReport, kReportEn)        // after the table: the function kReport_get_()
//     #define kReport (*kReport_get_())
// kReport.title is then the title in the menu language, asked for again only when the language changed. A
// registration takes the constant itself (kReportEn.title): ui.h's helpers hand the runtime its key.
#define MKWMP_STR_TABLE(name, en_table)                                                                         \
    static MKWMP_TYPEOF_UNQUAL(en_table) name##_loc_;                                                           \
    static unsigned name##_gen_;                                                                                \
    static const MKWMP_TYPEOF_UNQUAL(en_table) *name##_get_(void) {                                             \
        if (name##_gen_ != mkwmp_str_generation()) {                                                            \
            mkwmp_str_localize(&name##_loc_, &(en_table), sizeof name##_loc_);                                  \
            name##_gen_ = mkwmp_str_generation();                                                               \
        }                                                                                                       \
        return &name##_loc_;                                                                                    \
    }

#endif
