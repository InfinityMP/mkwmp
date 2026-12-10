// The mod's texts in the menu language: see strings.h. The runtime holds the catalogs (mods/mkwmp/i18n/<lang>.json)
// and picks the language; what is here is the English wording's place as the fallback, and the check that a catalog's
// text can stand where the English one is printed.
#include "strings.h"

#include "../mkw_ui.h"

#include <stdio.h>
#include <string.h>

static const MkwUiApi *volatile g_api;   // the table with text(), NULL: English
static char g_language[24] = "en";
static volatile unsigned g_generation = 1;

const char *mkwmp_str_key(const char *text) { return mkwmp_str_keyed(text) ? text + 1 : NULL; }

const char *mkwmp_str_en(const char *text) {
    if (!text) return "";
    if (!mkwmp_str_keyed(text)) return text;
    return text + 1 + strlen(text + 1) + 1;
}

void mkwmp_str_set_api(const MkwUiApi *ui) {
    if (ui && !(MKW_UI_HAS(ui, MkwUiApi, text) && ui->text)) ui = NULL;   // a runtime from before the catalogs
    if (ui != g_api) {
        g_api = ui;
        g_generation++;
    }
}

int mkwmp_str_catalogs(void) { return g_api != NULL; }

void mkwmp_str_set_language(const char *language) {
    if (!language || !language[0]) language = "en";
    if (strcmp(language, g_language)) {
        snprintf(g_language, sizeof g_language, "%s", language);
        g_generation++;
    }
}

const char *mkwmp_str_language(void) { return g_language; }
unsigned mkwmp_str_generation(void) { return g_generation; }

// The next printf conversion of *p as "<length><conversion>" ("d", "s", "lld"), with what stands between the % and
// them ("-08.3") in mid; *p moves past it. 0 at the end of the text; -1 for a % that starts no conversion the mod
// prints (a lone %, %n, a * width: all refused). "%%" is text.
static int next_spec(const char **p, char *spec, size_t cap, char *mid, size_t mid_cap) {
    const char *s = *p;
    for (;;) {
        s = strchr(s, '%');
        if (!s) return 0;
        if (s[1] == '%') { s += 2; continue; }
        break;
    }
    s++;
    size_t m = 0, k = 0;
    while (*s && strchr("-+ #0123456789.", *s)) {
        if (m + 1 < mid_cap) mid[m++] = *s;
        s++;
    }
    mid[m] = 0;
    while (*s && strchr("hlzjt", *s)) {
        if (k + 2 < cap) spec[k++] = *s;
        s++;
    }
    if (!*s || !strchr("diuxXcsfg", *s)) return -1;
    spec[k++] = *s++;
    spec[k] = 0;
    *p = s;
    return 1;
}

// 1 when text can be printed wherever en is: the same conversions, one for one.
static int fits(const char *text, const char *en) {
    if (!strchr(en, '%')) return !strchr(text, '%');
    for (;;) {
        char a[8], b[8], am[24], bm[24];
        int ra = next_spec(&text, a, sizeof a, am, sizeof am), rb = next_spec(&en, b, sizeof b, bm, sizeof bm);
        if (ra < 0 || rb < 0 || ra != rb) return 0;
        if (!ra) return 1;
        if (strcmp(a, b) || strcmp(am, bm)) return 0;
    }
}

const char *mkwmp_str(const char *text) {
    if (!text) return "";
    if (!mkwmp_str_keyed(text)) return text;
    const char *key = text + 1, *en = key + strlen(key) + 1;
    const MkwUiApi *ui = g_api;
    if (!ui) return en;
    const char *t = ui->text(ui->ctx, key, NULL);
    return t && t[0] && t[0] != '\001' && fits(t, en) ? t : en;   // \001: K()'s mark, never a text
}

// The shared mod core's texts (npln/mod-core): its keys and English come apart, and the catalogs hold them like ours.
const char *npln_tr(const char *key, const char *en) __attribute__((format_arg(2)));
const char *npln_tr(const char *key, const char *en) {
    const MkwUiApi *ui = g_api;
    const char *t = ui ? ui->text(ui->ctx, key, NULL) : NULL;
    return t && t[0] && t[0] != '\001' && fits(t, en) ? t : en;
}

void mkwmp_str_localize(void *dst, const void *src, size_t bytes) {
    const char *const *from = src;
    const char **to = dst;
    for (size_t i = 0; i < bytes / sizeof *from; i++) to[i] = from[i] ? mkwmp_str(from[i]) : NULL;
}
