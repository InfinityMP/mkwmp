// Options > What's New (the old launcher's What's New page): MKWMP's changelog, newest first, one card per release.
// The card is the release's version and date (and "This version" on the one that runs) over its highlights: the bold
// lead of each item ("No more freezes online."). Pressed, it opens the page "whatsnew-notes" with that release's whole
// notes as Markdown (MkwUiApi.document_set). The text is CHANGELOG.md, which build_plugin.py --package puts in the
// mod's folder: read once when the page is registered, never in a build. English only, as the launcher's was: it is
// written once per release.
#ifndef MKWMP_UI_PAGE_WHATSNEW_H
#define MKWMP_UI_PAGE_WHATSNEW_H

#include <stddef.h>

// Reads <mod folder>/CHANGELOG.md and registers the sidebar entry options/whatsnew (order: its place) and the page
// "whatsnew-notes". 1 done. Called by mkwmp_ui_pages_register after the Options page exists.
int mkwmp_page_whatsnew_register(int order);

// For the tests: the changelog text (len bytes) as the page reads it; how many releases it found.
int whatsnew_parse(const char *text, size_t len);
// Release i (newest first) of the last parse: its version, date ("" when the heading has none), the card's text (the
// date and the highlights) and its notes as the notes page shows them. NULL past the last.
const char *whatsnew_version(int i);
const char *whatsnew_date(int i);
const char *whatsnew_card(int i);
const char *whatsnew_notes(int i);

#endif
