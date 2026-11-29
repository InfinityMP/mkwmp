// The mod's texts in the menu language: see strings.h. The tables are generated (strings_*.c).
#include "strings.h"

#include "strings_tables.h"

#include <ctype.h>
#include <string.h>

static int g_catalog = -1;      // index into mkwmp_str_names, -1 English
static unsigned g_generation = 1;

int mkwmp_str_languages(void) { return MKWMP_STR_LANGS; }

static int ieq(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return !*a && !*b;
}

static int has_prefix(const char *s, const char *prefix) {
    for (; *prefix; s++, prefix++)
        if (tolower((unsigned char)*s) != *prefix) return 0;
    return 1;
}

static int by_name(const char *name) {
    for (int i = 0; i < MKWMP_STR_LANGS; i++)
        if (!strcmp(mkwmp_str_names[i], name)) return i;
    return -1;
}

int mkwmp_str_catalog_of(const char *language) {
    if (!language || !language[0]) return -1;
    for (int i = 0; i < MKWMP_STR_LANGS; i++)
        if (ieq(language, mkwmp_str_names[i])) return i;   // "pt-BR", "zh-Hans", "de"
    char primary[8] = {0};
    size_t k = 0;
    while (language[k] && language[k] != '-' && language[k] != '_' && k + 1 < sizeof primary) primary[k] = (char)tolower((unsigned char)language[k]), k++;
    const char *rest = language[k] ? language + k + 1 : "";
    if (!strcmp(primary, "pt")) {
        if (has_prefix(rest, "br")) return by_name("pt-BR");
        return by_name("pt-PT");   // the runtime's plain "pt" is Portuguese of Portugal
    }
    if (!strcmp(primary, "zh")) {
        if (has_prefix(rest, "hant") || has_prefix(rest, "tw") || has_prefix(rest, "hk") || has_prefix(rest, "mo")) return by_name("zh-Hant");
        return by_name("zh-Hans");   // zh, zh-CN, zh-SG, zh-Hans
    }
    if (!strcmp(primary, "en")) return -1;
    return by_name(primary);   // de, es (and es-419, es-MX), fr, it, ja, ko, nl, pl, ru, tr; -1 for the rest
}

void mkwmp_str_set_language(const char *language) {
    int c = mkwmp_str_catalog_of(language);
    if (c != g_catalog) {
        g_catalog = c;
        g_generation++;
    }
}

const char *mkwmp_str_language(void) { return g_catalog < 0 ? "en" : mkwmp_str_names[g_catalog]; }
unsigned mkwmp_str_generation(void) { return g_generation; }

static int find(const char *en) {
    int lo = 0, hi = mkwmp_str_en_count - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int c = strcmp(en, mkwmp_str_en[mid]);
        if (!c) return mid;
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return -1;
}

static const char *text_in(int catalog, const char *en) {
    if (!en) return "";
    if (catalog < 0) return en;
    int i = find(en);
    const char *t = i < 0 ? NULL : mkwmp_str_tables[catalog][i];
    return t ? t : en;
}

const char *mkwmp_str(const char *en) { return text_in(g_catalog, en); }
const char *mkwmp_str_in(const char *language, const char *en) { return text_in(mkwmp_str_catalog_of(language), en); }

int mkwmp_str_has(const char *language, const char *en) {
    int c = mkwmp_str_catalog_of(language), i = en ? find(en) : -1;
    return c >= 0 && i >= 0 && mkwmp_str_tables[c][i] != NULL;
}

void mkwmp_str_localize(void *dst, const void *src, size_t bytes) {
    const char *const *from = src;
    const char **to = dst;
    for (size_t i = 0; i < bytes / sizeof *from; i++) to[i] = from[i] ? mkwmp_str(from[i]) : NULL;
}
