// Options > What's New: see page_whatsnew.h. The changelog is read and cut into releases once, when the page is
// registered; a build only formats the cards it holds.
#include "page_whatsnew.h"

#include "ui.h"

#include "../plat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    FILE_MAX = 1 << 20,          // a bigger CHANGELOG.md is not read (the launcher's limit)
    RELEASES_MAX = 100,          // cards on the page: the newest
    CARD_MAX = 1000,             // a builder string is cut at 1023 bytes (mkw_ui.h)
    LEAD_MAX = 160,              // one highlight on a card
    NOTES_MAX = 256 * 1024,      // MkwUiApi.document_set's limit
};

static const struct {
    const char *title, *caption, *version, *this_version, *empty;
} kWhatsNewEn = {
    .title = K("whatsnew.title", "What's New"),
    .caption = K("whatsnew.caption", "What changed in each version of MKWRecompMP"),
    .version = K("updates.version", "MKWRecompMP %s"),
    .this_version = K("whatsnew.this_version", "This version"),
    .empty = K("whatsnew.empty", "The list of changes isn't available."),
};
MKWMP_STR_TABLE(kWhatsNew, kWhatsNewEn)
#define kWhatsNew (*kWhatsNew_get_())

typedef struct Release {
    char version[48], date[48];
    char *card, *notes;
} Release;

static Release g_rel[RELEASES_MAX];
static int g_n;
static int g_shown = -1;   // the release the notes page shows (the UI thread)

typedef struct Buf {
    char *p;
    size_t n, cap;
} Buf;

static void put(Buf *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (b->n + n + 1 > cap) cap *= 2;
        char *p = realloc(b->p, cap);
        if (!p) return;
        b->p = p, b->cap = cap;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}
static void puts_(Buf *b, const char *s) { put(b, s, strlen(s)); }

// n cut back to the start of a UTF-8 character
static size_t whole(const char *s, size_t n) {
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    return n;
}

// A line of Markdown as the card shows it: no backticks, no "**", "[text](address)" as text.
static void plain(Buf *out, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '`') continue;
        if (s[i] == '*' && i + 1 < n && s[i + 1] == '*') {
            i++;
            continue;
        }
        if (s[i] == '[') {
            const char *close = memchr(s + i, ']', n - i);
            if (close && (size_t)(close - s) + 1 < n && close[1] == '(') {
                const char *end = memchr(close, ')', n - (size_t)(close - s));
                if (end) {
                    plain(out, s + i + 1, (size_t)(close - s) - i - 1);
                    i = (size_t)(end - s);
                    continue;
                }
            }
        }
        put(out, s + i, 1);
    }
}

// The highlight of a list item: its bold lead ("**No more freezes online.** The mod..."), else its first sentence.
static void lead(Buf *out, const char *s, size_t n) {
    size_t from = 0, to = n;
    if (n > 4 && !memcmp(s, "**", 2)) {
        for (size_t i = 2; i + 1 < n; i++)
            if (s[i] == '*' && s[i + 1] == '*') {
                from = 2, to = i;
                break;
            }
    } else {
        for (size_t i = 0; i + 1 < n; i++)
            if (s[i] == '.' && s[i + 1] == ' ') {
                to = i + 1;
                break;
            }
    }
    Buf t = {0};
    plain(&t, s + from, to - from);
    if (!t.p) return;
    if (t.n > LEAD_MAX) {
        t.n = whole(t.p, LEAD_MAX - 3);
        t.p[t.n] = 0;
        puts_(&t, "\xE2\x80\xA6");   // …
    }
    put(out, t.p, t.n);
    free(t.p);
}

static void clear(void) {
    for (int i = 0; i < g_n; i++) free(g_rel[i].card), free(g_rel[i].notes);
    memset(g_rel, 0, sizeof g_rel);
    g_n = 0, g_shown = -1;
}

// The heading's "1.7.1 — 2026-12-02" into the release's version and date.
static void heading(Release *r, const char *s, size_t n) {
    static const char *const seps[] = {" \xE2\x80\x94 ", " \xE2\x80\x93 ", " - "};   // em dash, en dash, hyphen
    size_t vn = n, ds = n;
    for (size_t k = 0; k < sizeof seps / sizeof seps[0] && vn == n; k++) {
        size_t sl = strlen(seps[k]);
        for (size_t i = 0; i + sl <= n; i++)
            if (!memcmp(s + i, seps[k], sl)) {
                vn = i, ds = i + sl;
                break;
            }
    }
    while (vn > 0 && s[vn - 1] == ' ') vn--;
    snprintf(r->version, sizeof r->version, "%.*s", (int)(vn < sizeof r->version - 1 ? vn : whole(s, sizeof r->version - 1)), s);
    if (ds < n) {
        size_t dn = n - ds;
        if (dn > sizeof r->date - 1) dn = whole(s + ds, sizeof r->date - 1);
        snprintf(r->date, sizeof r->date, "%.*s", (int)dn, s + ds);
    }
}

// One release's body (the lines under its heading): the card's highlights and the notes page's Markdown.
static void body(Release *r, const char *s, size_t n) {
    Buf card = {0}, notes = {0};
    if (r->date[0]) puts_(&card, r->date);
    int code = 0, cut = 0;
    size_t pos = 0;
    while (pos < n) {
        const char *line = s + pos;
        const char *nl = memchr(line, '\n', n - pos);
        size_t len = nl ? (size_t)(nl - line) : n - pos;
        pos += len + (nl ? 1 : 0);
        if (len && line[len - 1] == '\r') len--;
        int fence = len >= 3 && !memcmp(line, "```", 3);
        if (fence) code = !code;
        // the notes: as written, but backticks outside code (the runtime shows them as they are)
        if (notes.n || len) {
            if (code || fence) put(&notes, line, len);
            else
                for (size_t i = 0; i < len; i++)
                    if (line[i] != '`') put(&notes, line + i, 1);
            puts_(&notes, "\n");
        }
        // the card: one line per list item of the release
        if (!code && !fence && !cut && len > 2 && (line[0] == '-' || line[0] == '*') && line[1] == ' ') {
            Buf one = {0};
            puts_(&one, card.n ? "\n\xE2\x80\xA2 " : "\xE2\x80\xA2 ");   // •
            lead(&one, line + 2, len - 2);
            if (one.p && card.n + one.n <= CARD_MAX - 4) put(&card, one.p, one.n);
            else cut = 1, puts_(&card, "\n\xE2\x80\xA6");
            free(one.p);
        }
    }
    while (notes.n && (notes.p[notes.n - 1] == '\n' || notes.p[notes.n - 1] == ' ')) notes.p[--notes.n] = 0;
    if (notes.n > NOTES_MAX) notes.n = whole(notes.p, NOTES_MAX), notes.p[notes.n] = 0;
    r->card = card.p ? card.p : calloc(1, 1);
    r->notes = notes.p ? notes.p : calloc(1, 1);
}

int whatsnew_parse(const char *text, size_t len) {
    clear();
    if (!text) return 0;
    // the releases: each "## " heading outside code; what comes before the first is the file's introduction
    size_t pos = 0, start = 0;
    int code = 0;
    Release *cur = NULL;
    while (pos <= len && g_n <= RELEASES_MAX) {
        const char *line = text + pos;
        const char *nl = pos < len ? memchr(line, '\n', len - pos) : NULL;
        size_t n = nl ? (size_t)(nl - line) : len - pos;
        size_t next = pos + n + 1;
        size_t raw = n;
        if (n && line[n - 1] == '\r') n--;
        if (n >= 3 && !memcmp(line, "```", 3)) code = !code;
        int is_head = !code && n > 3 && !memcmp(line, "## ", 3);
        if (is_head || !nl) {
            if (cur) body(cur, text + start, (is_head ? pos : pos + raw) - start);
            cur = NULL;
            if (is_head && g_n < RELEASES_MAX) {
                cur = &g_rel[g_n++];
                heading(cur, line + 3, n - 3);
                start = next;
            }
        }
        if (!nl) break;
        pos = next;
    }
    return g_n;
}

const char *whatsnew_version(int i) { return i >= 0 && i < g_n ? g_rel[i].version : NULL; }
const char *whatsnew_date(int i) { return i >= 0 && i < g_n ? g_rel[i].date : NULL; }
const char *whatsnew_card(int i) { return i >= 0 && i < g_n ? g_rel[i].card : NULL; }
const char *whatsnew_notes(int i) { return i >= 0 && i < g_n ? g_rel[i].notes : NULL; }

static int has_documents(void) {
    const MkwUiApi *ui = ui_api();
    return ui && MKW_UI_HAS(ui, MkwUiApi, document_set) && ui->document_set;
}

static void open_notes(int i) {
    const MkwUiApi *ui = ui_api();
    if (has_documents()) ui->document_set(ui->ctx, "whatsnew", g_rel[i].notes, strlen(g_rel[i].notes));
    g_shown = i;
    ui_open("whatsnew-notes");
}

static void title_of(int i, char *out, size_t cap) {
    int n = snprintf(out, cap, kWhatsNew.version, g_rel[i].version);
    if (n > 0 && (size_t)n < cap && !strcmp(g_rel[i].version, mkwmp_ui_version()))
        snprintf(out + n, cap - (size_t)n, "  \xC2\xB7  %s", kWhatsNew.this_version);   // ·
}

static void build_whatsnew(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    b->section(b, kWhatsNew.title);
    b->text(b, MKW_UI_TONE_DIM, kWhatsNew.caption);
    if (!g_n) {
        b->text(b, MKW_UI_TONE_NORMAL, kWhatsNew.empty);
        return;
    }
    MkwUiIcon star = ui_icon("star");
    for (int i = 0; i < g_n; i++) {
        char id[16], title[128];
        snprintf(id, sizeof id, "wn.%d", i);
        title_of(i, title, sizeof title);
        int running = !strcmp(g_rel[i].version, mkwmp_ui_version());
        if (b->card(b, id, title, g_rel[i].card, &star, running ? MKW_UI_TONE_OK : MKW_UI_TONE_NORMAL)) open_notes(i);
    }
}

// The notes page: the release's version and date, then its notes as Markdown (as paragraphs of text on a runtime
// without documents).
static void build_notes(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    int i = g_shown;
    if (i < 0 || i >= g_n) {
        b->text(b, MKW_UI_TONE_NORMAL, kWhatsNew.empty);
        return;
    }
    char title[128];
    title_of(i, title, sizeof title);
    b->section(b, title);
    if (g_rel[i].date[0]) b->text(b, MKW_UI_TONE_DIM, g_rel[i].date);
    if (has_documents() && MKW_UI_HAS(b, MkwUiBuilder, document) && b->document) {
        b->document(b, "whatsnew");
        return;
    }
    const char *s = g_rel[i].notes;   // one paragraph per text, each up to the builder's 1023 bytes
    while (*s) {
        const char *end = strstr(s, "\n\n");
        size_t n = end ? (size_t)(end - s) : strlen(s);
        Buf p = {0};
        plain(&p, s, n);
        if (p.p) b->text(b, MKW_UI_TONE_NORMAL, p.p);
        free(p.p);
        s += n;
        while (*s == '\n') s++;
    }
}

int mkwmp_page_whatsnew_register(int order) {
    const char *mod = mkwmp_ui_mod_dir();
    clear();
    if (mod[0]) {
        char path[520];
        snprintf(path, sizeof path, "%s/CHANGELOG.md", mod);
        char *text = malloc(FILE_MAX + 1);
        long n = text ? plat_read_file(path, text, FILE_MAX + 1) : -1;
        if (n > 0 && n <= FILE_MAX) whatsnew_parse(text, (size_t)n);
        free(text);
    }
    int ok = ui_page((MkwUiPage){.layout = MKW_UI_LAYOUT_CONTENT, .id = "whatsnew-notes", UI_TITLE(kWhatsNewEn.title),
                                 .build = build_notes});
    ok &= ui_nav((MkwUiNavItem){.page = "options", .id = "whatsnew", UI_LABEL(kWhatsNewEn.title), .icon = ui_icon("star"),
                                .order = order, .build = build_whatsnew});
    return ok;
}
