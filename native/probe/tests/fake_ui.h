// A fake of mkw-recomp's "ui" extension (src/mkw_ui.h) for the mod's tests: an MkwUiApi that keeps what a plugin
// registers, with the registry's rules for ids, kinds and limits (runtime/ui/shell/registry.c of the fork), and an
// MkwUiBuilder that writes each descriptor of a build as one line of text, so a test compares a page with a string.
// What the player would do is injected before a build (fake_ui_press, fake_ui_value_*) and reported by that build as
// the runtime reports it: the row's function returns 1 with the new value written, was_activated says 1. One plugin,
// no drawing, no guard: a fault in a callback is the test's.
//
// Threads: the table's entries may be called from any thread, as the runtime's. Builds, events and the calls below
// are the test's thread.
//
// The lines (strings in double quotes, as given; an absent optional part is left out):
//   registrations, fake_ui_dump: pages in the order they came, each followed by its sidebar entries by order; then
//   the tabs, the home items and the toasts
//     page <id> content|sidebar "<title>" [drawer] [icon=<name>] ["<subtitle>"] [flags=N]
//     nav <page>/<id> "<label>" [icon=<name>] order=N [badge=N] [flags=N]
//     tab <id> "<title>" [icon=<name>] [page=<id>] order=N [badge=N] [flags=N]
//     home <id> dock|card|sidebar|shortcut "<title>" ["<subtitle>"] [icon=<name>] [page=<id>] order=N [badge=N] [button=y|x|none]
//          [tone=<tone>] [flags=N]
//     toast <id> <tone> "<title>" "<text>" [page=<id>]
//   descriptors, fake_ui_build
//     section "<title>"                      text <tone> "<text>"            busy "<text>"
//     spacer <height>                        image <texture> <w>x<h>        disabled on|off
//     row_toggle <id> "<label>" on|off
//     row_choice <id> "<label>" <current> [a|b|c]
//     row_range <id> "<label>" <value> <lo>..<hi> step <step> fmt "<fmt>"
//     row_text <id> "<label>" "<text>" cap=N flags=N [hint="<hint>"]
//     row_action <id> "<label>" ["<value>"]
//     button <id> "<label>" normal|primary|danger
//     card <id> "<title>" "<text>" [icon=<name>] <tone>
//     list_begin <id> ["<empty text>"]       list_item <id> "<title>" "<detail>" [icon=<name>] [badge=N] [a|b]
//     list_end                               canvas <id> <w>x<h>
//   tones: normal dim info ok warn error; a badge of -1 is a dot
#ifndef MKWMP_FAKE_UI_H
#define MKWMP_FAKE_UI_H

#include "../src/mkw_ui.h"

// The "Paste" button under a text row (ui/ui.h ui_paste) as a build writes it: only where the mod reaches the clipboard.
#ifdef _WIN32
#define FAKE_PASTE(id) "button " id " \"Paste\" normal\n"
#else
#define FAKE_PASTE(id) ""
#endif

// Forgets everything (registrations, settings, events, counters, callbacks) and makes the table one of host
// (MKW_UI_HOST_*) with mod_dir (may be NULL: "").
void fake_ui_reset(uint32_t host, const char *mod_dir);
// The menu language the table and the builders report ("pt-BR"; "en" at the start; kept by fake_ui_reset).
void fake_ui_set_language(const char *language);
const MkwUiApi *fake_ui_api(void);
// The mod's catalogs, as the runtime reads them (mkw_ui.h, "Languages"): dir holds <lang>.json files, each one flat
// JSON object of texts (native/probe/i18n in the tree, mods/mkwmp/i18n in a package). MkwUiApi.text and format,
// MkwUiBuilder.tr and trf and the *_key fields of a registration then give the text of the menu language of the moment
// by the runtime's chain: the language's file, its base language's ("pt-BR" -> pt.json, "zh-Hant" -> zh.json), en.json,
// then the fallback passed. A file is read the first time its language is asked for; an entry that breaks a rule (the
// key's characters and length, a text over 4095 bytes, an empty text) is left out; a file that is not such an object,
// or is over 1 MiB or 8192 entries, is ignored as a whole. NULL (as at the start): no catalogs, every text is its
// fallback. Kept by fake_ui_reset.
void fake_ui_catalogs(const char *dir);
// 1 when the catalog of `language` itself (no chain) was found and has key; *text (may be NULL) gets its text.
int fake_ui_catalog_has(const char *language, const char *key, const char **text);
// on: the next fake_ui_reset makes a table of a runtime from before the catalogs: it ends before MkwUiApi.text, its
// builders before MkwUiBuilder.tr, and a registration's *_key is never read. Kept by fake_ui_reset.
void fake_ui_no_catalogs(int on);
// An MkwPluginApi.extension for a fake plugin table: the table above for ("ui", 1), else NULL; counts its calls.
const void *fake_ui_extension(const char *name, uint32_t version);
int fake_ui_extension_calls(void);

// The mod's settings (mkwmp.ini), in memory. value NULL removes the key.
void fake_ui_setting(const char *key, const char *value);
int fake_ui_setting_is(const char *key, const char *value);

// ---- what is registered
int fake_ui_dump(char *out, size_t cap);          // the lines above; returns how many registrations
int fake_ui_count(uint32_t kind);                 // MKW_UI_ANY: all
int fake_ui_has(uint32_t kind, const char *id);   // a sidebar entry: "page/entry"
int fake_ui_refusals(void);                       // registrations the fake refused (a bad id, a limit, a closed owner)

// ---- builds and events
// Runs the build callback of a page, a sidebar entry ("page/entry") or a tab without a page, and writes its
// descriptors into out. opened: MkwUiBuilder.opened. Returns how many descriptors, -1 when there is no such
// registration or it has no build. The events injected since the last build are handed to this one and then dropped.
int fake_ui_build(uint32_t kind, const char *id, int opened, char *out, size_t cap);
void fake_ui_press(const char *item_id);                      // a button, a row_action, a card, a list item
void fake_ui_press_action(const char *item_id, int action);   // a list item's action 0 to 3
void fake_ui_value_int(const char *item_id, int value);       // a toggle (0 / 1), a choice (the index)
void fake_ui_value_num(const char *item_id, double value);    // a range
void fake_ui_value_text(const char *item_id, const char *text);
// A home item or a toast pressed: its activate callback runs (when it has one); page (may be NULL) gets the page it
// names, "" for none. 1 when it is registered.
int fake_ui_activate(uint32_t kind, const char *id, char *page, size_t cap);

// The welcome steps (MkwUiApi.welcome; not part of fake_ui_dump): 1 when step `id` is registered, with its flags
// (MKW_UI_WELCOME_*) and the page it opens.
int fake_ui_welcome(const char *id, uint32_t *flags, char *page, size_t cap);
// A document (MkwUiApi.document_set): its length in bytes (text copied into out), -1 when there is none.
int fake_ui_document(const char *id, char *out, size_t cap);
// The table's document_set and the builder's document are there (default) or NULL, as on a runtime without them
// (takes effect at the next fake_ui_reset). Lines of the builder added with them:
//   row_text <id> "<label>" "<text>" cap=N flags=N min=N max=N [hint="<hint>"]   (row_text2)
//   ask <id> "<title>" "<text>" [a|b] normal|primary|danger        document <id>
void fake_ui_no_documents(int on);
// The player answered the question `ask_id` of the next build: answer i, or -1 for Cancel / Back.
void fake_ui_answer(const char *ask_id, int answer);

// The builder's `progress` entry (added within version 1) is there (default) or NULL, as on a runtime without it.
void fake_ui_no_progress(int on);
// A runtime from before drawers and shortcuts (on; off is the default, kept by fake_ui_reset, takes effect at once):
// a page's fields after title_key and a home item's after subtitle_key are not read, MKW_UI_HOME_SHORTCUT is refused.
void fake_ui_no_drawers(int on);
// MkwUiApi.open_url: NULL (default) or an entry that keeps the address (fake_ui_opened_url; "" after fake_ui_reset).
// Takes effect at the next fake_ui_reset.
void fake_ui_with_open_url(int on);
const char *fake_ui_opened_url(void);
// MkwUiApi.popup and MkwUiPage.start_entry: off (default) is a runtime whose table ends at `format` (0.1.22 and
// before), on one that has both (a page then also takes MKW_UI_PRESENT_POPUP, and the dump shows " start=<id>").
// Takes effect at the next fake_ui_reset.
void fake_ui_with_popup(int on);
// The last MkwUiApi.popup: the page, "" for a close, NULL when none was asked; and how many calls there were.
const char *fake_ui_popup_shown(void);
int fake_ui_popup_calls(void);
// MkwUiBuilder.column / columns_end / heading: off (default) is a builder that ends at trf. Takes effect at the next
// build. Reported as: column <weight> start|center inset=N [background] [dark] / columns_end / heading "<text>".
void fake_ui_with_columns(int on);
// ---- canvases and textures
// What one run of a canvas's draw callback put into MkwUiCanvas.triangles (all lists added up).
typedef struct FakeCanvasResult {
    int calls, lists;                         // triangles calls, lists in them
    uint32_t vertices, indices, commands;
    uint32_t untextured;                      // commands with no texture (the runtime would leave them out)
    uint32_t max_texture;                     // the highest texture handle a command names
    uint32_t bad;                             // commands that reach outside their list, indices outside the vertices
    int has_box;
    float min_x, min_y, max_x, max_y;         // the vertices' box
} FakeCanvasResult;
// Runs the draw callback of the canvas `id` of the last build, in a box of width x height pixels and dt seconds since
// its last frame. 1 when there is such a canvas.
int fake_ui_canvas(const char *id, float width, float height, float dt, FakeCanvasResult *out);
// texture_create, texture_update and texture_destroy calls that did something (since the process started; created is
// since fake_ui_reset).
void fake_ui_texture_calls(int *created, int *updated, int *destroyed);

// ---- the host's side
// The host is done with the plugin's UI: its on_close callback, then every registration goes (as ui_ext.c's
// owner_close). 1 when a callback ran. The owner can be used again afterwards (mkw_ui_init again).
int fake_ui_close(void);
// A callback faulted: every registration goes, new ones are refused until fake_ui_reset, the on_fault callback runs.
// 1 when a callback ran.
int fake_ui_fault(void);
uint32_t fake_ui_invalidations(void);
// Waits until invalidate was called more than `above` times; 0 when ms passed first.
int fake_ui_wait_invalidations(uint32_t above, uint32_t ms);
const char *fake_ui_opened(void);     // the last MkwUiApi.open: the page, "" for back, NULL when none was asked
int fake_ui_log_count(void);
const char *fake_ui_last_log(void);   // the last line logged through the table ("" before any); the test's thread only

#endif
