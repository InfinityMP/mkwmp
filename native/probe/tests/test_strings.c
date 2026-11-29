// The mod's texts in the menu language (work package M9 of docs/native-ui/PHASE3-MOD-ONLINE.md): ui/strings.c and the
// tables tools/i18n/mod_catalog.py generates from the launcher's catalogs.
//
//   python native/probe/build_plugin.py --test-ui
//
//   - which catalog each runtime menu language uses (pt-BR, pt, zh-Hans, zh-TW, es-419, no catalog: English);
//   - a text with a translation, one without (English back), a format string keeping its specifiers, a {name} template;
//   - the table copy of a page (MKWMP_STR_TABLE) follows a change of language;
//   - a real page (online/lobby, options/about) built in English, in pt-BR and in a language the mod has no catalog for.
#undef NDEBUG
#include "fake_ui.h"

#include "../src/ui/strings.h"
#include "../src/ui/ui.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static char g_text[16384];

static int catalog(const char *language) { return mkwmp_str_catalog_of(language); }
static const char *name_of(const char *language) {
    int c = catalog(language);
    return c < 0 ? "en" : mkwmp_str_names[c];
}

static const struct {
    const char *title, *summary;
} kSample = {"Friends", "%d of %d online"};
MKWMP_STR_TABLE(kLoc, kSample)
#define kLoc (*kLoc_get_())

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);

    // ---- the generated tables: sorted, one table per language of the launcher
    assert(mkwmp_str_languages() == 14 && mkwmp_str_en_count > 400);
    for (int i = 1; i < mkwmp_str_en_count; i++) assert(strcmp(mkwmp_str_en[i - 1], mkwmp_str_en[i]) < 0);

    // ---- the runtime's menu languages onto the catalogs
    assert(!strcmp(name_of("pt-BR"), "pt-BR") && !strcmp(name_of("pt-br"), "pt-BR") && !strcmp(name_of("pt_BR"), "pt-BR"));
    assert(!strcmp(name_of("pt"), "pt-PT") && !strcmp(name_of("pt-PT"), "pt-PT"));
    assert(!strcmp(name_of("zh-Hans"), "zh-Hans") && !strcmp(name_of("zh-CN"), "zh-Hans") && !strcmp(name_of("zh"), "zh-Hans"));
    assert(!strcmp(name_of("zh-Hant"), "zh-Hant") && !strcmp(name_of("zh-TW"), "zh-Hant") && !strcmp(name_of("zh-HK"), "zh-Hant"));
    assert(!strcmp(name_of("es"), "es") && !strcmp(name_of("es-419"), "es") && !strcmp(name_of("es-MX"), "es"));
    for (const char *l = "de fr it ja ko nl pl ru tr", *p = l; *p;) {   // each of the plain ones is itself
        char one[8] = {0};
        size_t n = strcspn(p, " ");
        memcpy(one, p, n);
        assert(!strcmp(name_of(one), one));
        p += n + (p[n] ? 1 : 0);
    }
    assert(catalog("en") < 0 && catalog("en-US") < 0 && catalog("") < 0 && catalog(NULL) < 0);
    assert(catalog("ca") < 0 && catalog("gl") < 0 && catalog("eu") < 0 && catalog("uk") < 0 && catalog("th") < 0 && catalog("xx-YY") < 0);

    // ---- one text, translated, untranslated, unknown
    assert(!strcmp(mkwmp_str_in("pt-BR", "Current Lobby"), "Sala atual"));
    assert(!strcmp(mkwmp_str_in("zh-TW", "Current Lobby"), "目前大廳"));
    assert(mkwmp_str_has("pt-BR", "Current Lobby") && !mkwmp_str_has("xx", "Current Lobby") && !mkwmp_str_has("pt-BR", "Not a text of the mod"));
    assert(!strcmp(mkwmp_str_in("xx", "Current Lobby"), "Current Lobby"));
    assert(!strcmp(mkwmp_str_in("en", "Current Lobby"), "Current Lobby"));
    assert(!strcmp(mkwmp_str_in("pt-BR", "Not a text of the mod"), "Not a text of the mod"));
    const char *unknown = "Running in the start screen.";   // the mod's, with no launcher text with this meaning
    assert(mkwmp_str_in("pt-BR", unknown) == unknown && !mkwmp_str_has("pt-BR", unknown));
    assert(!strcmp(mkwmp_str_in("pt-BR", NULL), ""));
    // a format string keeps its specifiers, in the same order
    char out[200];
    snprintf(out, sizeof out, mkwmp_str_in("pt-BR", "%s is online"), "Luna");
    assert(!strcmp(out, "Luna está online"));
    snprintf(out, sizeof out, mkwmp_str_in("pt-BR", "%d of %d online"), 3, 8);
    assert(!strcmp(out, "3 de 8 online"));
    // a language that puts the numbers the other way round is not used for this text (English comes back)
    assert(!mkwmp_str_has("ja", "%d of %d online") && !strcmp(mkwmp_str_in("ja", "%d of %d online"), "%d of %d online"));
    // a {name} template keeps its names
    assert(strstr(mkwmp_str_in("pt-BR", "version {version}"), "{version}"));
    assert(strstr(mkwmp_str_in("de", "The policy of {host}"), "{host}"));

    // ---- the language of the process, and a page's table copy that follows it
    mkwmp_str_set_language("en");
    unsigned g = mkwmp_str_generation();
    assert(!strcmp(kLoc.title, "Friends") && !strcmp(mkwmp_str_language(), "en"));
    mkwmp_str_set_language("en-US");   // still English: nothing to copy again
    assert(mkwmp_str_generation() == g);
    mkwmp_str_set_language("pt-BR");
    assert(mkwmp_str_generation() != g && !strcmp(mkwmp_str_language(), "pt-BR"));
    assert(!strcmp(kLoc.title, mkwmp_str_in("pt-BR", "Friends")) && strcmp(kLoc.title, "Friends"));
    assert(!strcmp(kLoc.summary, mkwmp_str_in("pt-BR", "%d of %d online")) && strcmp(kLoc.summary, "%d of %d online"));
    mkwmp_str_set_language("th");   // no catalog: English again
    assert(!strcmp(kLoc.title, "Friends") && !strcmp(mkwmp_str_language(), "en"));
    mkwmp_str_set_language("en");

    // ---- pages through the fake "ui" extension, in three languages
    fake_ui_set_language("en");
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    char english[8192];

    fake_ui_set_language("en");
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/lobby", 1, g_text, sizeof g_text) >= 2);
    assert(strstr(g_text, "section \"Current Lobby\"\n") && strstr(g_text, "You're not in an online lobby. While you play online"));
    snprintf(english, sizeof english, "%s", g_text);
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/about", 1, g_text, sizeof g_text) >= 2);
    assert(strstr(g_text, "section \"About\"\n") && strstr(g_text, "Running in the start screen."));
    char about_en[8192];
    snprintf(about_en, sizeof about_en, "%s", g_text);

    fake_ui_set_language("pt-BR");
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/lobby", 1, g_text, sizeof g_text) >= 2);
    assert(strstr(g_text, "section \"Sala atual\"\n"));
    assert(strstr(g_text, "Você não está em uma sala online. Enquanto você joga online, os jogadores da sua sala aparecem aqui."));
    assert(!strstr(g_text, "Current Lobby") && strcmp(g_text, english));
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/about", 1, g_text, sizeof g_text) >= 2);
    assert(strstr(g_text, "section \"Sobre\"\n"));
    assert(strstr(g_text, "Running in the start screen."));   // the mod's own text: the launcher has none like it, English stays
    assert(strcmp(g_text, about_en));

    fake_ui_set_language("th");   // a menu language of the runtime the mod has no catalog for
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/lobby", 1, g_text, sizeof g_text) >= 2);
    assert(!strcmp(g_text, english));
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "options/about", 1, g_text, sizeof g_text) >= 2);
    assert(!strcmp(g_text, about_en));
    fake_ui_set_language("not a language");
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/lobby", 1, g_text, sizeof g_text) >= 2);
    assert(!strcmp(g_text, english));

    fake_ui_set_language("ja");   // back to a catalog after English: the copies follow
    assert(fake_ui_build(MKW_UI_NAV_ITEM, "online/lobby", 1, g_text, sizeof g_text) >= 2);
    assert(strstr(g_text, "section \"現在のロビー\"\n"));

    fake_ui_set_language("en");
    mkwmp_ui_stop();
    printf("strings: catalogs, lookups, formats, table copies, pages in en / pt-BR / no catalog\n");
    return 0;
}
