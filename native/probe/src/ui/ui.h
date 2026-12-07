// The mod's UI through mkw-recomp's "ui" extension (mkw_ui.h): the three modes the mod runs in, the life of its UI in
// a host, and the registration helpers its pages use. Descriptors only: the runtime lays out and draws; nothing here
// draws, and nothing here touches the game (this code also runs in the start screen's process, which has no game).
// docs/native-ui/PHASE3-MOD-ONLINE.md, sections 4.1 and 6.1.
#ifndef MKWMP_UI_H
#define MKWMP_UI_H

#include "../mkw_ui.h"
#include "strings.h"

// ---- the mode, chosen once when the process starts
typedef enum {
    MKWMP_MODE_NONE,       // not chosen yet
    MKWMP_MODE_LAUNCHER,   // the MKWMP launcher runs: it holds the seat and shows everything; the mod registers no UI
    MKWMP_MODE_NATIVE,     // no launcher, and the runtime has the "ui" extension: the online core and the mod's pages
    MKWMP_MODE_DIRECT,     // no launcher, no extension (mkw-recomp 0.1.20-mkwmp, upstream): the mod signs in itself
} MkwmpMode;
const char *mkwmp_mode_name(MkwmpMode mode);

// 1 when ui is a table this mod can use: version 1 or newer, reaching on_close, every entry the helpers call there.
int mkwmp_ui_table_ok(const MkwUiApi *ui);
// The game's process, from mkw_plugin_init. launcher: the launcher mkwmp.toml names is in charge. Then the extension
// is not even asked for (asking opens the mod's UI in the runtime). On a runtime whose table ends before `extension`
// (every released one) the entry is never read: direct. *ui gets the table in native mode, else NULL.
MkwmpMode mkwmp_mode_game(int launcher, const MkwPluginApi *api, const MkwUiApi **ui);
// The start screen's process, from mkw_ui_init (there is no MkwPluginApi there): the launcher or native; a table
// this mod cannot use gives MKWMP_MODE_NONE (decline).
MkwmpMode mkwmp_mode_start_screen(int launcher, const MkwUiApi *ui);

// ---- the UI's life in this process (native mode)
// Starts the online core (online/core.h) on ui's settings and log, registers the mod's pages, tab and home items
// (ui/pages.c) and asks for on_close and on_fault. version: the mod's (About). 1 when the UI runs after the call (a
// second call with the table it runs on changes nothing); 0 when the table is not usable, the core has no worker or
// the runtime refused the Options page: nothing is left registered then.
int mkwmp_ui_start(const MkwUiApi *ui, const char *version);
// What on_close does: the core's worker stopped and joined, then every registration removed. Any thread but the
// core's worker. Nothing when the UI does not run.
void mkwmp_ui_stop(void);
int mkwmp_ui_running(void);
const char *mkwmp_ui_version(void);   // mkwmp_ui_start's ("" before)
uint32_t mkwmp_ui_host(void);         // MKW_UI_HOST_* of the running UI, else 0
const char *mkwmp_ui_mod_dir(void);   // MkwUiApi.mod_dir of the running UI ("" when none): where a page's files go
const char *mkwmp_ui_port_version(void);   // MkwUiApi.port_version of the running UI (the mkw-recomp build; "" when none)
uint32_t mkwmp_ui_ext_version(void);       // MkwUiApi.version of the running UI, else 0
// The game's plugin API version (backend_plugin.c sets it from mkw_plugin_init; 0 in the start screen, which has none):
// for About.
void mkwmp_ui_set_plugin_api(uint32_t version);
uint32_t mkwmp_ui_plugin_api(void);

// ---- registration helpers. Each fills the struct's size, registers or updates by id (as the table's entries: the
// runtime keeps a copy) and remembers the id, so the stop above takes it away again. 1 done, 0 refused or no UI. Any
// thread.
int ui_page(MkwUiPage page);
int ui_nav(MkwUiNavItem item);         // an entry of a SIDEBAR_CONTENT page's sidebar
int ui_tab(MkwUiTab tab);
int ui_home(MkwUiHomeItem item);
// A toast: one with the id of a toast still shown replaces it; id NULL: a new one each call. Not remembered (the
// runtime takes it away itself).
int ui_toast(uint32_t tone, const char *id, const char *title, const char *text);
// The same, which the player can press while its card shows: the runtime then opens page (a page of the mod's, e.g.
// "options"). seconds: how long it stays (0: the runtime's default).
int ui_toast_page(uint32_t tone, const char *id, const char *title, const char *text, const char *page, float seconds);
// Opens an http(s) address in the player's browser: MkwUiApi.open_url when the runtime has it, else the system's.
int ui_open_url(const char *url);
// Takes a registration away (a sidebar entry is "page/entry"; a page takes its entries along). How many went.
int ui_remove(uint32_t kind, const char *id);
int ui_open(const char *page_id);      // shows a page of the mod's over the current one (NULL: back)
// 1 when the runtime has MkwUiApi.popup (a centred popup, over the game too) and the page's start_entry: the fork
// adds both in one change, so the one tells of the other.
int ui_has_popup(void);
// MkwUiApi.popup: page_id as a popup (NULL: closes the mod's). 0 on a runtime without it. Any thread.
int ui_popup(const char *page_id);
// 1 while a page must not change online play's setup (network, server, account, consent): in the game once it went
// online in this run (online/core.h online_core_setup_locked); before that the game sets it up as the start screen
// does. And the line such a page shows then.
int mkwmp_setup_locked(const MkwUiBuilder *b);
const char *mkwmp_setup_locked_text(void);
// The table the UI runs on (it stays valid until the process ends), NULL when the UI does not run: for what the
// helpers do not wrap (textures for a canvas: texture_create, texture_update, texture_destroy).
const MkwUiApi *ui_api(void);
void ui_invalidate(void);
// A person's row in a list (between list_begin and list_end): their avatar (a disc with the name's first letter, the
// picture over it when texture is not 0; avatar_pic.h) via list_item2, or the named "user" icon on a runtime without it.
// name: whose avatar (NULL: title). tone: MKW_UI_TONE_* of detail (list_item2 only). The returns of list_item.
int ui_person_item(const MkwUiBuilder *b, const char *id, const char *name, const char *title, const char *detail, uint32_t texture,
                   uint32_t tone, const char *const *actions, int n_actions);
// A "Paste" button under a text row (mkw-recomp's keyboard has no paste): the clipboard's first line, trimmed and cut to
// buf's cap - 1 bytes at a whole character, into buf. 1 in the build it was pressed with some text, as the row's own
// return: the caller then treats buf as the player's new text. Nothing is drawn where the mod reaches no clipboard
// (plat_clipboard_get: Windows only).
int ui_paste(const MkwUiBuilder *b, const char *id, char *buf, int cap);
static inline MkwUiIcon ui_icon(const char *name) {   // an icon of the runtime's set ("friends", "user", "globe"...)
    return (MkwUiIcon){.kind = name ? MKW_UI_ICON_NAMED : MKW_UI_ICON_NONE, .name = name};
}
// A registration's title, label or subtitle from a K() constant (strings.h; a page's English table: kReportEn.title):
// the English wording, which the runtime shows when no catalog has the key, and the key, by which a runtime with
// catalogs shows the text in the menu language of each frame (one without them never reads the field).
//     ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "report", UI_TITLE(kReportEn.title), .build = ...});
// A text made at run time (a count, a version) goes in .title or .subtitle as before, worded when it is registered.
#define UI_TITLE(text) .title = mkwmp_str_en(text), .title_key = mkwmp_str_key(text)
#define UI_LABEL(text) .label = mkwmp_str_en(text), .label_key = mkwmp_str_key(text)
#define UI_SUBTITLE(text) .subtitle = mkwmp_str_en(text), .subtitle_key = mkwmp_str_key(text)
// 1 when b has every entry of version 1's builder (a build callback returns at once otherwise). Every build starts
// with it, so it also tells strings.h the menu language of the build (a page's copy of its table follows it).
static inline int ui_builder_ok(const MkwUiBuilder *b) {
    int ok = b && b->size >= offsetof(MkwUiBuilder, was_activated) + sizeof b->was_activated;
    if (ok) mkwmp_str_set_language(b->language);
    return ok;
}

// ui/pages.c: registers the mod's pages, tab and home items through the helpers above; 0 when the Options page was
// refused. Called by mkwmp_ui_start.
int mkwmp_ui_pages_register(void);

#endif
