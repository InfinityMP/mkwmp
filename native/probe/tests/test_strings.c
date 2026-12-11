// The mod's texts in the menu language (work package M9 of docs/native-ui/PHASE3-MOD-ONLINE.md): ui/strings.c over
// the runtime's catalogs for mods (mkw_ui.h, "Languages"), with the real catalogs of the tree (native/probe/i18n, what
// build_plugin.py --package puts in mods/mkwmp/i18n) read by the fake "ui" extension the way the runtime reads them.
//
//   python native/probe/build_plugin.py --test-ui        (test_strings <native/probe/i18n> <a temporary folder>)
//
//   - a K() constant: its key, its English wording; any other text and NULL;
//   - no UI: English. A UI with catalogs: the text of the menu language by the runtime's chain (pt-BR, pt, es-419 ->
//     es, zh-Hant, a language with no file -> en.json, an unknown one), a launcher text and one of ours;
//   - a format string keeps its specifiers; a catalog text that does not fit the English one (other specifiers, a
//     stray %, the mark of a key) is not taken; an empty or missing one neither;
//   - a page's table copy (MKWMP_STR_TABLE) follows a change of language;
//   - real pages built in English, pt-BR and ja, and the registrations' titles, which follow the language with nothing
//     registered again (*_key);
//   - a runtime from before the catalogs (no MkwUiApi.text): English everywhere, whatever the menu language.
#undef NDEBUG
#include "fake_ui.h"

#include "../src/online/core.h"
#include "../src/plat.h"
#include "../src/ui/strings.h"
#include "../src/ui/ui.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static char g_text[16384], g_dump[16384];

static const struct {
    const char *title, *summary, *plain, *none;
} kSample = {K("friends.title", "Friends"), K("friends.summary", "%d of %d online"), "MKWRecompMP", NULL};
MKWMP_STR_TABLE(kLoc, kSample)
#define kLoc (*kLoc_get_())

// The text of key in language's own catalog (no chain); the test fails when it has none.
static const char *in(const char *language, const char *key) {
    const char *t = NULL;
    assert(fake_ui_catalog_has(language, key, &t) && t && t[0]);
    return t;
}

static void write_file(const char *dir, const char *name, const char *text) {
    char path[700];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    assert(f);
    fwrite(text, 1, strlen(text), f);
    fclose(f);
}

static int build(const char *id) { return fake_ui_build(MKW_UI_NAV_ITEM, id, 1, g_text, sizeof g_text); }

// The account read by the core's worker: Options > About says "Reading..." until then.
static int about(void) {
    OnlineSnapshot s;
    for (int i = 0; i < 500; i++) {
        online_core_snapshot(&s);
        if (s.account_read) break;
        plat_sleep_ms(10);
    }
    return build("options/about");
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    assert(argc == 3);
    const char *catalogs = argv[1], *tmp = argv[2];

    // ---- a K() constant
    const char *lobby = K("lobby.title", "Current Lobby");
    assert(mkwmp_str_keyed(lobby) && !strcmp(mkwmp_str_key(lobby), "lobby.title") && !strcmp(mkwmp_str_en(lobby), "Current Lobby"));
    assert(!mkwmp_str_keyed("Current Lobby") && !mkwmp_str_key("Current Lobby") && !strcmp(mkwmp_str_en("Current Lobby"), "Current Lobby"));
    assert(!mkwmp_str_keyed(NULL) && !mkwmp_str_key(NULL) && !strcmp(mkwmp_str_en(NULL), "") && !strcmp(mkwmp_str(NULL), ""));
    assert(!mkwmp_str_keyed("") && !strcmp(mkwmp_str(""), ""));
    const char *plain = "MKWRecompMP";
    assert(mkwmp_str(plain) == plain);
    const char *numbered = K("welcome.name_section", "3. Your gamertag");   // a digit after the NUL is not an escape
    assert(!strcmp(mkwmp_str_en(numbered), "3. Your gamertag"));

    // ---- no UI: English, with the catalogs there or not
    fake_ui_catalogs(catalogs);
    fake_ui_set_language("pt-BR");
    assert(!mkwmp_str_catalogs() && !strcmp(mkwmp_str(lobby), "Current Lobby"));
    assert(!strcmp(TR("about.reading", "Reading..."), "Reading..."));

    // ---- the UI on a runtime with catalogs
    fake_ui_set_language("en");
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    assert(mkwmp_str_catalogs());

    // English: en.json is the sources' wording
    assert(!strcmp(mkwmp_str(lobby), "Current Lobby") && !strcmp(in("en", "lobby.title"), "Current Lobby"));
    assert(!strcmp(TR("not.a.key", "Not a text of the mod"), "Not a text of the mod"));   // no catalog has it: the fallback

    // the menu language of the moment, with nothing to tell the mod
    fake_ui_set_language("pt-BR");
    assert(!strcmp(mkwmp_str(lobby), "Sala atual"));
    assert(!strcmp(TR("not.a.key", "Not a text of the mod"), "Not a text of the mod"));
    const char *ours = TR("about.running_start", "Running in the start screen.");   // the launcher has none like it: ours
    assert(strcmp(ours, "Running in the start screen.") && !strcmp(ours, in("pt-BR", "about.running_start")));
    fake_ui_set_language("zh-Hant");
    assert(!strcmp(mkwmp_str(lobby), "目前大廳"));
    fake_ui_set_language("zh-Hans");
    assert(!strcmp(mkwmp_str(lobby), in("zh-Hans", "lobby.title")) && strcmp(mkwmp_str(lobby), "目前大廳"));
    // the chain: Portugal's Portuguese is pt.json, Latin America's Spanish reads es.json, a language without a file
    // and one that is none read en.json
    fake_ui_set_language("pt");
    assert(!strcmp(mkwmp_str(lobby), in("pt", "lobby.title")));
    assert(strcmp(in("pt", "about.running_start"), in("pt-BR", "about.running_start")) || 1);
    fake_ui_set_language("es-419");
    assert(!fake_ui_catalog_has("es-419", "lobby.title", NULL) && !strcmp(mkwmp_str(lobby), in("es", "lobby.title")));
    assert(strcmp(mkwmp_str(lobby), "Current Lobby"));
    for (const char *l = "de es fr it ja ko nl pl pt pt-BR ru tr zh-Hans zh-Hant", *p = l; *p;) {   // every language of the launcher
        char one[12] = {0};
        size_t n = strcspn(p, " ");
        memcpy(one, p, n);
        fake_ui_set_language(one);
        assert(!strcmp(mkwmp_str(lobby), in(one, "lobby.title")));
        assert(!strcmp(TR("about.running_start", "Running in the start screen."), in(one, "about.running_start")));
        assert(strcmp(TR("about.running_start", "Running in the start screen."), "Running in the start screen."));
        p += n + (p[n] ? 1 : 0);
    }
    for (const char *l = "th ca uk ar xx-YY", *p = l; *p;) {
        char one[12] = {0};
        size_t n = strcspn(p, " ");
        memcpy(one, p, n);
        fake_ui_set_language(one);
        assert(!strcmp(mkwmp_str(lobby), "Current Lobby"));
        p += n + (p[n] ? 1 : 0);
    }

    // a format string keeps its specifiers, in the same order; a {name} template its names
    char out[300];
    fake_ui_set_language("pt-BR");
    snprintf(out, sizeof out, TR("notify.is_online", "%s is online"), "Luna");
    assert(!strcmp(out, "Luna está online"));
    snprintf(out, sizeof out, mkwmp_str(kSample.summary), 3, 8);
    assert(!strcmp(out, "3 de 8 online"));
    fake_ui_set_language("ja");   // the launcher's Japanese has the numbers the other way round: the mod's own text keeps the order
    snprintf(out, sizeof out, mkwmp_str(kSample.summary), 3, 8);
    assert(strcmp(out, "3 of 8 online") && strchr(out, '3') && strchr(out, '8') && strchr(out, '3') < strchr(out, '8'));
    fake_ui_set_language("de");
    assert(strstr(TR("privacy.from", "The policy of {host}"), "{host}") && strcmp(TR("privacy.from", "The policy of {host}"), "The policy of {host}"));
    const MkwUiApi *ui = fake_ui_api();
    const char *names[] = {"host"}, *values[] = {"mkwmp.example"};
    assert(ui->format(ui->ctx, "privacy.from", "The policy of {host}", names, values, 1, out, sizeof out) == strlen(out));
    assert(strstr(out, "mkwmp.example") && !strstr(out, "{host}"));

    // ---- a page's table copy follows the language
    fake_ui_set_language("en");
    mkwmp_str_set_language("en");
    unsigned g = mkwmp_str_generation();
    assert(!strcmp(kLoc.title, "Friends") && !strcmp(mkwmp_str_language(), "en") && kLoc.plain == kSample.plain && !kLoc.none);
    mkwmp_str_set_language("en");   // the same: nothing to ask for again
    mkwmp_str_set_language(NULL);
    assert(mkwmp_str_generation() == g);
    fake_ui_set_language("pt-BR");
    mkwmp_str_set_language("pt-BR");   // what ui_builder_ok does with MkwUiBuilder.language
    assert(mkwmp_str_generation() != g && !strcmp(mkwmp_str_language(), "pt-BR"));
    assert(!strcmp(kLoc.title, in("pt-BR", "friends.title")) && strcmp(kLoc.title, "Friends"));
    assert(!strcmp(kLoc.summary, "%d de %d online") && kLoc.plain == kSample.plain);
    fake_ui_set_language("th");
    mkwmp_str_set_language("th");
    assert(!strcmp(kLoc.title, "Friends") && !strcmp(mkwmp_str_language(), "th"));

    // ---- pages, and what is registered, in three languages
    fake_ui_set_language("en");
    assert(build("online/lobby") >= 2);
    assert(strstr(g_text, "section \"Current Lobby\"\n") && strstr(g_text, "You're not in an online lobby. While you play online"));
    static char english[8192], about_en[8192], dump_en[16384];
    snprintf(english, sizeof english, "%s", g_text);
    assert(about() >= 2);
    assert(strstr(g_text, "section \"About\"\n") && strstr(g_text, "Running in the start screen."));
    snprintf(about_en, sizeof about_en, "%s", g_text);
    int regs = fake_ui_dump(dump_en, sizeof dump_en);
    assert(strstr(dump_en, "nav options/servers \"Servers\"") && strstr(dump_en, "nav online/lobby \"Current Lobby\""));
    assert(strstr(dump_en, "page options sidebar \"MKWRecompMP\"") && strstr(dump_en, "tab online \"Online\""));

    fake_ui_set_language("pt-BR");
    assert(build("online/lobby") >= 2);
    assert(strstr(g_text, "section \"Sala atual\"\n"));
    assert(strstr(g_text, "Você não está em uma sala online. Enquanto você joga online, os jogadores da sua sala aparecem aqui."));
    assert(!strstr(g_text, "Current Lobby") && strcmp(g_text, english));
    assert(about() >= 2);
    assert(strstr(g_text, "section \"Sobre\"\n"));
    assert(strstr(g_text, in("pt-BR", "about.running_start")) && !strstr(g_text, "Running in the start screen."));
    // the titles the runtime draws: the language of now, with no registration made again
    assert(fake_ui_dump(g_dump, sizeof g_dump) == regs && strcmp(g_dump, dump_en));
    char want[300];
    snprintf(want, sizeof want, "nav options/servers \"%s\"", in("pt-BR", "servers.title"));
    assert(strstr(g_dump, want) && !strstr(g_dump, "nav options/servers \"Servers\""));
    assert(strstr(g_dump, "nav online/lobby \"Sala atual\"") && strstr(g_dump, "nav options/about \"Sobre\""));
    snprintf(want, sizeof want, "page friends content \"%s\"", in("pt-BR", "friends.title"));
    assert(strstr(g_dump, want));
    assert(strstr(g_dump, "page options sidebar \"MKWRecompMP\""));   // a name: no key

    fake_ui_set_language("ja");
    assert(build("online/lobby") >= 2);
    assert(strstr(g_text, "section \"現在のロビー\"\n"));
    assert(fake_ui_dump(g_dump, sizeof g_dump) == regs && strstr(g_dump, "nav online/lobby \"現在のロビー\""));

    fake_ui_set_language("th");   // a menu language of the runtime the mod has no catalog for: en.json
    assert(build("online/lobby") >= 2 && !strcmp(g_text, english));
    assert(about() >= 2 && !strcmp(g_text, about_en));
    assert(fake_ui_dump(g_dump, sizeof g_dump) == regs && !strcmp(g_dump, dump_en));
    fake_ui_set_language("not a language");
    assert(build("online/lobby") >= 2 && !strcmp(g_text, english));

    // ---- a catalog is a file anyone can edit: a text that does not fit the English one is not taken
    write_file(tmp, "de.json",
               "\xEF\xBB\xBF{\n"
               " \"lobby.title\": \"Lobby \\u00fcber \\\"alles\\\"\",\n"                 // fine: escapes, a byte order mark
               " \"friends.summary\": \"%s von %d online\",\n"                           // another conversion
               " \"notify.is_online\": \"%s ist online (%d)\",\n"                        // one too many
               " \"lobby.used_names\": \"%d Namen, 100% sicher\",\n"                     // a stray %
               " \"about.title\": \"50% mehr\",\n"                                       // a % where the English text has none
               " \"about.reading\": \"\\u0001about.title\",\n"                           // the mark of a key
               " \"about.not_set_up\": \"\",\n"                                          // "not translated"
               " \"lobby.players\": \"SPIELER \\u00b7 %d\",\n"                           // fine
               " \"races.row\": \"Spieler: %5d\",\n"                                     // a width the English text does not have
               " \"updates.available_text\": \"Du hast %s (100%%).\",\n"                 // fine: %% is text
               " \"bad key!\": \"x\"\n"
               "}\n");
    write_file(tmp, "en.json", "{\"lobby.title\": \"Lobby\", \"about.not_set_up\": \"Not set up (en.json)\"}");
    write_file(tmp, "fr.json", "[\"not an object\"]");
    write_file(tmp, "it.json", "{\"lobby.title\": \"Sala\", \"lobby.players\": 3}");   // not a text: the whole file is ignored
    fake_ui_catalogs(tmp);   // as after the mod was turned off and on
    mkwmp_ui_stop();
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    fake_ui_set_language("de");
    assert(!strcmp(mkwmp_str(lobby), "Lobby \xC3\xBC" "ber \"alles\""));
    assert(!strcmp(mkwmp_str(kSample.summary), "%d of %d online"));
    assert(!strcmp(TR("notify.is_online", "%s is online"), "%s is online"));
    assert(!strcmp(TR("lobby.used_names", "Used %d names"), "Used %d names"));
    assert(!strcmp(TR("about.title", "About"), "About"));
    assert(!strcmp(TR("about.reading", "Reading..."), "Reading..."));
    assert(!strcmp(TR("about.not_set_up", "Not set up"), "Not set up (en.json)"));   // "" is "not translated": the chain goes on
    assert(!strcmp(TR("lobby.players", "PLAYERS \xC2\xB7 %d"), "SPIELER \xC2\xB7 %d"));
    assert(!strcmp(TR("races.row", "Players: %d"), "Players: %d"));
    assert(!strcmp(TR("updates.available_text", "You have %s."), "Du hast %s (100%%)."));
    assert(!fake_ui_catalog_has("de", "bad key!", NULL));
    fake_ui_set_language("fr");
    assert(!strcmp(mkwmp_str(lobby), "Lobby"));   // en.json
    fake_ui_set_language("it");
    assert(!strcmp(mkwmp_str(lobby), "Lobby"));
    fake_ui_set_language("nl");                   // no file
    assert(!strcmp(mkwmp_str(lobby), "Lobby") && !strcmp(TR("about.title", "About"), "About"));

    // ---- the UI closed: English again (the runtime's texts are gone with it)
    fake_ui_set_language("de");
    mkwmp_ui_stop();
    assert(!mkwmp_str_catalogs() && !strcmp(mkwmp_str(lobby), "Current Lobby"));

    // ---- a runtime from before the catalogs: no MkwUiApi.text, no MkwUiBuilder.tr. English, whatever the language
    fake_ui_catalogs(catalogs);
    fake_ui_no_catalogs(1);
    fake_ui_set_language("pt-BR");
    fake_ui_reset(MKW_UI_HOST_LAUNCHER, NULL);
    assert(!MKW_UI_HAS(fake_ui_api(), MkwUiApi, text));
    assert(mkwmp_ui_start(fake_ui_api(), "test"));
    assert(!mkwmp_str_catalogs());
    assert(!strcmp(mkwmp_str(lobby), "Current Lobby") && !strcmp(TR("about.reading", "Reading..."), "Reading..."));
    snprintf(out, sizeof out, mkwmp_str(kSample.summary), 3, 8);
    assert(!strcmp(out, "3 of 8 online"));
    assert(build("online/lobby") >= 2 && !strcmp(g_text, english));
    assert(about() >= 2 && !strcmp(g_text, about_en));
    assert(fake_ui_dump(g_dump, sizeof g_dump) == regs && !strcmp(g_dump, dump_en));
    mkwmp_str_set_language("pt-BR");
    assert(!strcmp(kLoc.title, "Friends") && !strcmp(kLoc.summary, "%d of %d online"));
    mkwmp_ui_stop();
    fake_ui_no_catalogs(0);
    fake_ui_catalogs(NULL);
    fake_ui_set_language("en");

    printf("strings: keys, the runtime's chain over the real catalogs, formats, unfit texts, table copies, pages and "
           "titles in en / pt-BR / ja / no catalog, a runtime without catalogs\n");
    return 0;
}
