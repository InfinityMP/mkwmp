// The fake "ui" extension: see fake_ui.h.
#include "fake_ui.h"

#include "../src/plat.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    ID_MAX = 64, TITLE_MAX = 128, TEXT_MAX = 256,   // the registry's, with the NUL
    MAX_REGS = 96, MAX_SETTINGS = 48, MAX_EVENTS = 32,
    LIMIT_PAGES = 16, LIMIT_NAVS = 48, LIMIT_TABS = 4, LIMIT_HOME = 8, LIMIT_TOASTS = 4,
    EV_ACTIVATE = 1, EV_VALUE = 2, EV_ANSWER = 3,
};

typedef struct Reg {
    uint32_t kind, variant, flags, tone, seq;
    uint32_t present, button;   // a page's MKW_UI_PRESENT_*, a shortcut's MKW_UI_BUTTON_*
    int32_t order, badge;
    char id[ID_MAX], parent[ID_MAX], page[ID_MAX], icon[ID_MAX], title[TITLE_MAX], text[TEXT_MAX];
    char title_key[ID_MAX], text_key[ID_MAX];   // the *_key of the title and of a home item's subtitle ("": none)
    char start[ID_MAX];                          // a page's start_entry, on a runtime with popups ("": none)
    MkwUiBuildFn build;
    void (*activate)(void *user);
    void *user;
} Reg;

typedef struct Event {
    char id[ID_MAX];
    int type;
    int32_t ivalue;
    double num;
    char text[TEXT_MAX];
} Event;

static PlatLock g_lock = PLAT_LOCK_INIT;
static struct {
    MkwUiApi api;
    char mod_dir[512];
    Reg regs[MAX_REGS];
    int nregs;
    uint32_t seq, toasts, textures;
    struct { char key[65], value[1025]; } settings[MAX_SETTINGS];
    int nsettings;
    Event events[MAX_EVENTS];
    int nevents;
    void (*close_cb)(void *user), (*fault_cb)(void *user);
    void *close_user, *fault_user;
    int faulted, refusals, ext_calls, log_count, open_asked;
    uint32_t invalidations;
    char last_log[1024], opened[ID_MAX];
} F;

static struct { char id[ID_MAX]; char *text; size_t len; } g_docs[4];   // MkwUiApi.document_set's texts

static const char *const kTones[] = {"normal", "dim", "info", "ok", "warn", "error"};
static const char *tone_name(uint32_t tone) { return tone < sizeof kTones / sizeof kTones[0] ? kTones[tone] : "?"; }

static int id_ok(const char *id) {
    size_t n = 0;
    if (!id) return 0;
    for (; id[n]; n++) {
        char c = id[n];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("._-:/", c);
        if (!ok || n >= ID_MAX - 1) return 0;
    }
    return n > 0;
}

static void copy(char *dst, size_t cap, const char *src) { snprintf(dst, cap, "%s", src ? src : ""); }

// A struct of the plugin's by its size field, as ui_ext.c takes it: 0 when it ends before need.
static int take(void *dst, size_t cap, const void *src, size_t need) {
    uint32_t size;
    if (!src) return 0;
    memcpy(&size, src, sizeof size);
    if (size < need) return 0;
    memset(dst, 0, cap);
    memcpy(dst, src, size < cap ? size : cap);
    return 1;
}

// ---- the mod's catalogs (fake_ui.h: fake_ui_catalogs)
enum { CAT_LANGS = 32, CAT_ENTRIES = 8192, CAT_FILE = 1 << 20, CAT_TEXT = 4095 };
typedef struct Catalog {
    char lang[24];
    int n;                 // -1: no such file, or not a catalog
    char **keys, **texts;
} Catalog;
static char g_cat_dir[600];
static int g_cat_on, g_no_catalogs;
static Catalog g_cats[CAT_LANGS];
static int g_ncats;
static PlatLock g_cat_lock = PLAT_LOCK_INIT;

static void cat_free(void) {
    for (int i = 0; i < g_ncats; i++) {
        for (int k = 0; k < g_cats[i].n; k++) free(g_cats[i].keys[k]), free(g_cats[i].texts[k]);
        free(g_cats[i].keys), free(g_cats[i].texts);
    }
    g_ncats = 0;
}

void fake_ui_catalogs(const char *dir) {
    plat_lock(&g_cat_lock);
    cat_free();   // a text handed out before is gone: as when the plugin's UI closed
    g_cat_on = dir != NULL;
    snprintf(g_cat_dir, sizeof g_cat_dir, "%s", dir ? dir : "");
    plat_unlock(&g_cat_lock);
}

void fake_ui_no_catalogs(int on) { g_no_catalogs = on; }

static const char *json_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static int hex4(const char *p, unsigned *out) {
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return 0;
        v = v * 16 + (unsigned)d;
    }
    *out = v;
    return 1;
}

// A JSON string at *p (on its quote) as a new UTF-8 text; *p moves past it. NULL: not a string.
static char *json_string(const char **p) {
    const char *s = *p;
    if (*s != '"') return NULL;
    s++;
    char *out = malloc(strlen(s) + 1);
    size_t n = 0;
    while (*s && *s != '"') {
        if ((unsigned char)*s < 0x20) { free(out); return NULL; }
        if (*s != '\\') { out[n++] = *s++; continue; }
        s++;
        unsigned cp = 0;
        switch (*s) {
        case '"': case '\\': case '/': cp = (unsigned char)*s; break;
        case 'b': cp = 8; break;
        case 'f': cp = 12; break;
        case 'n': cp = 10; break;
        case 'r': cp = 13; break;
        case 't': cp = 9; break;
        case 'u': {
            unsigned lo;
            if (!hex4(s + 1, &cp)) { free(out); return NULL; }
            s += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && s[1] == '\\' && s[2] == 'u' && hex4(s + 3, &lo) && lo >= 0xDC00 && lo < 0xE000)
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00), s += 6;
            break;
        }
        default: free(out); return NULL;
        }
        s++;
        if (cp < 0x80) out[n++] = (char)cp;
        else if (cp < 0x800) out[n++] = (char)(0xC0 | (cp >> 6)), out[n++] = (char)(0x80 | (cp & 63));
        else if (cp < 0x10000)
            out[n++] = (char)(0xE0 | (cp >> 12)), out[n++] = (char)(0x80 | ((cp >> 6) & 63)), out[n++] = (char)(0x80 | (cp & 63));
        else
            out[n++] = (char)(0xF0 | (cp >> 18)), out[n++] = (char)(0x80 | ((cp >> 12) & 63)),
            out[n++] = (char)(0x80 | ((cp >> 6) & 63)), out[n++] = (char)(0x80 | (cp & 63));
    }
    if (*s != '"') { free(out); return NULL; }
    out[n] = 0;
    *p = s + 1;
    return out;
}

static int id_ok(const char *id);

// The catalog of lang, read on first use. g_cat_lock held.
static Catalog *cat_of(const char *lang) {
    for (int i = 0; i < g_ncats; i++)
        if (!strcmp(g_cats[i].lang, lang)) return &g_cats[i];
    if (g_ncats == CAT_LANGS || strlen(lang) >= sizeof g_cats[0].lang) return NULL;
    Catalog *c = &g_cats[g_ncats++];
    memset(c, 0, sizeof *c);
    snprintf(c->lang, sizeof c->lang, "%s", lang);
    c->n = -1;
    char path[700];
    snprintf(path, sizeof path, "%s/%s.json", g_cat_dir, lang);
    FILE *f = fopen(path, "rb");
    if (!f) return c;
    char *raw = malloc(CAT_FILE + 2);
    size_t len = fread(raw, 1, CAT_FILE + 1, f);
    fclose(f);
    raw[len] = 0;
    int ok = len <= CAT_FILE && strlen(raw) == len, n = 0;
    char **keys = calloc(CAT_ENTRIES, sizeof *keys), **texts = calloc(CAT_ENTRIES, sizeof *texts);
    const char *p = raw;
    if (!strncmp(p, "\xEF\xBB\xBF", 3)) p += 3;
    p = json_ws(p);
    if (ok && *p == '{') {
        p = json_ws(p + 1);
        int total = 0;
        while (ok && *p != '}') {
            char *key = json_string(&p), *text = NULL;
            p = json_ws(p);
            if (key && *p == ':') {
                p = json_ws(p + 1);
                text = json_string(&p);
            }
            if (!key || !text || ++total > CAT_ENTRIES) {
                ok = 0;
            } else if (id_ok(key) && text[0] && strlen(text) <= CAT_TEXT) {
                keys[n] = key, texts[n++] = text;
                key = text = NULL;
            }
            free(key), free(text);
            p = json_ws(p);
            if (*p == ',') p = json_ws(p + 1);
            else if (*p != '}') ok = 0;
        }
        if (ok && *json_ws(p + 1)) ok = 0;
    } else {
        ok = 0;
    }
    free(raw);
    if (!ok) {
        for (int k = 0; k < n; k++) free(keys[k]), free(texts[k]);
        free(keys), free(texts);
        return c;
    }
    c->n = n, c->keys = keys, c->texts = texts;
    return c;
}

static const char *cat_find(const char *lang, const char *key) {
    Catalog *c = cat_of(lang);
    for (int i = 0; c && i < c->n; i++)
        if (!strcmp(c->keys[i], key)) return c->texts[i];
    return NULL;
}

int fake_ui_catalog_has(const char *language, const char *key, const char **text) {
    plat_lock(&g_cat_lock);
    const char *t = g_cat_on ? cat_find(language, key) : NULL;
    plat_unlock(&g_cat_lock);
    if (text) *text = t;
    return t != NULL;
}

static char g_language[32] = "en";

// The runtime's chain: the menu language, its base language, en, then the fallback as it was passed.
static const char *api_text(void *ctx, const char *key, const char *fallback) {
    (void)ctx;
    if (!key || !id_ok(key)) return fallback;
    plat_lock(&g_cat_lock);
    const char *t = NULL;
    if (g_cat_on) {
        char lang[32], base[32];
        snprintf(lang, sizeof lang, "%s", g_language);
        snprintf(base, sizeof base, "%s", lang);
        char *dash = strchr(base, '-');
        if (dash) *dash = 0;
        if (lang[0]) t = cat_find(lang, key);
        if (!t && dash && base[0]) t = cat_find(base, key);
        if (!t && strcmp(base, "en")) t = cat_find("en", key);
    }
    plat_unlock(&g_cat_lock);
    return t ? t : fallback;
}

// text with every {name} of the n names replaced by its value, into out (cut at a character).
static size_t fill_names(const char *t, const char *const *names, const char *const *values, int n, char *out, size_t cap) {
    size_t k = 0;
    if (!cap) return 0;
    if (n > 16) n = 16;
    while (t && *t) {
        const char *put = NULL;
        size_t take_n = 1, put_n = 1;
        if (*t == '{') {
            for (int i = 0; i < n && !put; i++) {
                size_t l = names && names[i] ? strlen(names[i]) : 0;
                if (l && !strncmp(t + 1, names[i], l) && t[1 + l] == '}') put = values && values[i] ? values[i] : "", take_n = l + 2;
            }
        }
        if (put) put_n = strlen(put);
        else put = t;
        if (k + put_n >= cap) {   // cut, at a whole character
            put_n = cap - 1 - k;
            while (put_n && ((unsigned char)put[put_n] & 0xC0) == 0x80) put_n--;
            memcpy(out + k, put, put_n), k += put_n;
            break;
        }
        memcpy(out + k, put, put_n), k += put_n, t += take_n;
    }
    out[k] = 0;
    return k;
}

static size_t api_format(void *ctx, const char *key, const char *fallback, const char *const *names,
                         const char *const *values, int n, char *out, size_t cap) {
    return fill_names(api_text(ctx, key, fallback), names, values, n, out, cap);
}

// A registration's text as the runtime shows it now: the key's text in the menu language, else what was registered.
static const char *shown(const char *key, const char *text) {
    const char *t = key[0] && !g_no_catalogs ? api_text(NULL, key, NULL) : NULL;
    return t ? t : text;
}

static void icon_copy(Reg *r, const MkwUiIcon *icon) {
    if (icon->kind == MKW_UI_ICON_NAMED) copy(r->icon, sizeof r->icon, icon->name);
    else if (icon->kind == MKW_UI_ICON_TEXTURE) snprintf(r->icon, sizeof r->icon, "texture:%u", (unsigned)icon->texture);
}

// g_lock held.
static Reg *find(uint32_t kind, const char *id, const char *parent) {
    for (int i = 0; i < F.nregs; i++)
        if (F.regs[i].kind == kind && !strcmp(F.regs[i].id, id) && !strcmp(F.regs[i].parent, parent ? parent : ""))
            return &F.regs[i];
    return NULL;
}

static int count(uint32_t kind) {
    int n = 0;
    for (int i = 0; i < F.nregs; i++) n += kind == MKW_UI_ANY ? F.regs[i].kind != MKW_UI_WELCOME : F.regs[i].kind == kind;   // a welcome step is not counted with the rest
    return n;
}

static void drop(int i) {
    memmove(&F.regs[i], &F.regs[i + 1], (size_t)(F.nregs - i - 1) * sizeof F.regs[0]);
    F.nregs--;
}

// Adds r or updates the registration with its kind, id and parent. 1 done.
static int set(const Reg *r, int limit) {
    int ok = 0;
    plat_lock(&g_lock);
    Reg *at = find(r->kind, r->id, r->parent);
    if (F.faulted || !id_ok(r->id)) at = NULL;
    else if (at) {
        uint32_t seq = at->seq;
        *at = *r, at->seq = seq, ok = 1;
    } else {
        if (r->kind == MKW_UI_TOAST && count(MKW_UI_TOAST) == limit)   // a fifth toast replaces the oldest
            for (int i = 0; i < F.nregs; i++)
                if (F.regs[i].kind == MKW_UI_TOAST) { drop(i); break; }
        if (count(r->kind) < limit && F.nregs < MAX_REGS) {
            F.regs[F.nregs] = *r, F.regs[F.nregs++].seq = ++F.seq;
            ok = 1;
        }
    }
    if (!ok) F.refusals++;
    plat_unlock(&g_lock);
    return ok;
}

static int refuse(void) {
    plat_lock(&g_lock);
    F.refusals++;
    plat_unlock(&g_lock);
    return 0;
}

// ---- the table's entries
static int g_no_drawers, g_with_popup;
void fake_ui_no_drawers(int on) { g_no_drawers = on; }
void fake_ui_with_popup(int on) { g_with_popup = on; }

static int api_page(void *ctx, const MkwUiPage *src) {
    MkwUiPage p = {0};
    (void)ctx;
    // a runtime from before drawers: its struct ends with title_key, so what lies behind is never read; one from
    // before popups ends with subtitle_key
    size_t cap = g_no_drawers  ? offsetof(MkwUiPage, title_key) + sizeof p.title_key
                 : !g_with_popup ? offsetof(MkwUiPage, subtitle_key) + sizeof p.subtitle_key
                                 : sizeof p;
    if (!take(&p, cap, src, offsetof(MkwUiPage, user) + sizeof p.user)) return refuse();
    int sidebar = p.layout == MKW_UI_LAYOUT_SIDEBAR_CONTENT;
    if ((!sidebar && p.layout != MKW_UI_LAYOUT_CONTENT) || (!sidebar && !p.build)) return refuse();
    if (p.present > (g_with_popup ? MKW_UI_PRESENT_POPUP : MKW_UI_PRESENT_DRAWER)) return refuse();   // another value is refused
    Reg r = {.kind = MKW_UI_PAGE, .variant = p.layout, .flags = p.flags, .present = p.present, .build = p.build, .user = p.user};
    copy(r.start, sizeof r.start, id_ok(p.start_entry) ? p.start_entry : "");
    copy(r.id, sizeof r.id, id_ok(p.id) ? p.id : "");
    copy(r.title, sizeof r.title, p.title);
    copy(r.title_key, sizeof r.title_key, id_ok(p.title_key) ? p.title_key : "");
    copy(r.text, sizeof r.text, p.subtitle);
    copy(r.text_key, sizeof r.text_key, id_ok(p.subtitle_key) ? p.subtitle_key : "");
    icon_copy(&r, &p.icon);
    return set(&r, LIMIT_PAGES);
}

static int api_nav_item(void *ctx, const MkwUiNavItem *src) {
    MkwUiNavItem n;
    (void)ctx;
    if (!take(&n, sizeof n, src, sizeof n) || !id_ok(n.page)) return refuse();
    plat_lock_shared(&g_lock);
    int has_page = find(MKW_UI_PAGE, n.page, "") != NULL;
    plat_unlock_shared(&g_lock);
    if (!has_page) return refuse();   // a sidebar entry without its page
    Reg r = {.kind = MKW_UI_NAV_ITEM, .flags = n.flags, .order = n.order, .badge = n.badge, .build = n.build, .user = n.user};
    copy(r.id, sizeof r.id, id_ok(n.id) ? n.id : "");
    copy(r.parent, sizeof r.parent, n.page);
    copy(r.title, sizeof r.title, n.label);
    copy(r.title_key, sizeof r.title_key, id_ok(n.label_key) ? n.label_key : "");
    icon_copy(&r, &n.icon);
    return set(&r, LIMIT_NAVS);
}

static int api_tab(void *ctx, const MkwUiTab *src) {
    MkwUiTab t;
    (void)ctx;
    if (!take(&t, sizeof t, src, sizeof t) || (t.page && !id_ok(t.page)) || (!t.page && !t.build)) return refuse();
    Reg r = {.kind = MKW_UI_TAB, .variant = t.where ? t.where : MKW_UI_TAB_OVERLAY, .flags = t.flags, .order = t.order,
             .badge = t.badge, .build = t.build, .user = t.user};
    copy(r.id, sizeof r.id, id_ok(t.id) ? t.id : "");
    copy(r.page, sizeof r.page, t.page);
    copy(r.title, sizeof r.title, t.title);
    copy(r.title_key, sizeof r.title_key, id_ok(t.title_key) ? t.title_key : "");
    icon_copy(&r, &t.icon);
    return set(&r, LIMIT_TABS);
}

static int api_home_item(void *ctx, const MkwUiHomeItem *src) {
    MkwUiHomeItem h = {0};
    (void)ctx;
    // a runtime from before shortcuts: no such kind, and its struct ends with subtitle_key
    uint32_t last = g_no_drawers ? MKW_UI_HOME_SIDEBAR : MKW_UI_HOME_SHORTCUT;
    size_t need = g_no_drawers ? offsetof(MkwUiHomeItem, subtitle_key) + sizeof h.subtitle_key : sizeof h;
    if (!take(&h, need, src, need) || h.kind < MKW_UI_HOME_DOCK || h.kind > last || (h.page && !id_ok(h.page)))
        return refuse();
    // a shortcut: a button of the three (NONE: a hint for the pointer only) and a title
    if (h.kind == MKW_UI_HOME_SHORTCUT && (h.button > MKW_UI_BUTTON_X || ((!h.title || !*h.title) && !id_ok(h.title_key))))
        return refuse();
    Reg r = {.kind = MKW_UI_HOME_ITEM, .variant = h.kind, .flags = h.flags, .tone = h.tone, .order = h.order,
             .badge = h.badge, .button = h.kind == MKW_UI_HOME_SHORTCUT ? h.button : 0, .activate = h.activate, .user = h.user};
    copy(r.id, sizeof r.id, id_ok(h.id) ? h.id : "");
    copy(r.page, sizeof r.page, h.page);
    copy(r.title, sizeof r.title, h.title);
    copy(r.text, sizeof r.text, h.subtitle);
    copy(r.title_key, sizeof r.title_key, id_ok(h.title_key) ? h.title_key : "");
    copy(r.text_key, sizeof r.text_key, id_ok(h.subtitle_key) ? h.subtitle_key : "");
    icon_copy(&r, &h.icon);
    return set(&r, LIMIT_HOME);
}

static int api_toast(void *ctx, const MkwUiToast *src) {
    MkwUiToast t;
    (void)ctx;
    if (!take(&t, sizeof t, src, sizeof t) || (t.id && !id_ok(t.id)) || (t.page && !id_ok(t.page))) return refuse();
    Reg r = {.kind = MKW_UI_TOAST, .tone = t.tone, .activate = t.activate, .user = t.user};
    if (t.id) copy(r.id, sizeof r.id, t.id);
    else snprintf(r.id, sizeof r.id, "toast:%u", (unsigned)plat_inc(&F.toasts));   // each call its own toast
    copy(r.page, sizeof r.page, t.page);
    copy(r.title, sizeof r.title, t.title);
    copy(r.text, sizeof r.text, t.text);
    icon_copy(&r, &t.icon);
    return set(&r, LIMIT_TOASTS);
}

static int api_remove(void *ctx, uint32_t kind, const char *id) {
    int n = 0;
    (void)ctx;
    if (!id) return 0;
    plat_lock(&g_lock);
    if (kind == MKW_UI_ANY || kind == MKW_UI_DOCUMENT)
        for (int i = 0; i < 4; i++)
            if (g_docs[i].text && !strcmp(g_docs[i].id, id)) free(g_docs[i].text), g_docs[i].text = NULL, g_docs[i].id[0] = 0, n++;
    for (int i = F.nregs - 1; i >= 0; i--) {
        Reg *r = &F.regs[i];
        char full[ID_MAX * 2 + 2];
        snprintf(full, sizeof full, "%s/%s", r->parent, r->id);
        int entry = r->kind == MKW_UI_NAV_ITEM;
        int same = (kind == MKW_UI_ANY || kind == r->kind) && !strcmp(entry ? full : r->id, id);
        int of_page = entry && (kind == MKW_UI_ANY || kind == MKW_UI_PAGE) && !strcmp(r->parent, id);
        if (same || of_page) drop(i), n++;
    }
    plat_unlock(&g_lock);
    return n;
}

// ---- the welcome steps (at most 2) and the documents (at most 4, 256 KiB each); a step is not in fake_ui_dump
static int api_welcome(void *ctx, const MkwUiWelcome *src) {
    MkwUiWelcome w;
    (void)ctx;
    if (!take(&w, sizeof w, src, offsetof(MkwUiWelcome, order) + sizeof w.order) || !w.page || !id_ok(w.page)) return refuse();
    Reg r = {.kind = MKW_UI_WELCOME, .flags = w.flags, .order = w.order};
    copy(r.id, sizeof r.id, id_ok(w.id) ? w.id : "");
    copy(r.page, sizeof r.page, w.page);
    return set(&r, 2);
}

static void docs_free(void) {
    for (int i = 0; i < 4; i++) free(g_docs[i].text), g_docs[i].text = NULL, g_docs[i].id[0] = 0;
}
static int api_document_set(void *ctx, const char *id, const char *utf8, size_t len) {
    (void)ctx;
    if (!id_ok(id)) return refuse();
    int ok = 0;
    plat_lock(&g_lock);
    int at = -1, free_at = -1;
    for (int i = 0; i < 4; i++) {
        if (!strcmp(g_docs[i].id, id)) at = i;
        if (!g_docs[i].id[0] && free_at < 0) free_at = i;
    }
    if (!utf8) {
        if (at >= 0) free(g_docs[at].text), g_docs[at].text = NULL, g_docs[at].id[0] = 0;
        ok = 1;
    } else if (!F.faulted && (at >= 0 || free_at >= 0)) {
        if (at < 0) at = free_at;
        if (len > 256 * 1024) len = 256 * 1024;
        char *copy_of = malloc(len + 1);
        if (copy_of) {
            memcpy(copy_of, utf8, len), copy_of[len] = 0;
            free(g_docs[at].text);
            g_docs[at].text = copy_of, g_docs[at].len = len;
            copy(g_docs[at].id, sizeof g_docs[at].id, id);
            ok = 1;
        }
    }
    if (!ok) F.refusals++;
    plat_unlock(&g_lock);
    return ok;
}

int fake_ui_document(const char *id, char *out, size_t cap) {
    int n = -1;
    plat_lock_shared(&g_lock);
    for (int i = 0; i < 4; i++)
        if (g_docs[i].text && !strcmp(g_docs[i].id, id)) {
            n = (int)g_docs[i].len;
            if (cap) snprintf(out, cap, "%s", g_docs[i].text);
        }
    plat_unlock_shared(&g_lock);
    return n;
}

int fake_ui_welcome(const char *id, uint32_t *flags, char *page, size_t cap) {
    int found = 0;
    plat_lock_shared(&g_lock);
    Reg *r = find(MKW_UI_WELCOME, id, "");
    if (r) {
        found = 1;
        if (flags) *flags = r->flags;
        if (page && cap) copy(page, cap, r->page);
    }
    plat_unlock_shared(&g_lock);
    return found;
}

static int g_no_documents;
void fake_ui_no_documents(int on) { g_no_documents = on; }

static void api_invalidate(void *ctx) {
    (void)ctx;
    plat_inc(&F.invalidations);
}

static char g_url[512];
static int g_with_open_url;
void fake_ui_with_open_url(int on) { g_with_open_url = on; }
static int api_open_url(void *ctx, const char *url) {
    (void)ctx;
    if (!url || (strncmp(url, "https://", 8) && strncmp(url, "http://", 7))) return 0;
    plat_lock(&g_lock);
    copy(g_url, sizeof g_url, url);
    plat_unlock(&g_lock);
    return 1;
}
const char *fake_ui_opened_url(void) { return g_url; }

static int api_open(void *ctx, const char *page_id) {
    (void)ctx;
    if (page_id && !id_ok(page_id)) return 0;
    plat_lock(&g_lock);
    copy(F.opened, sizeof F.opened, page_id);
    F.open_asked = 1;
    plat_unlock(&g_lock);
    return 1;
}

static char g_popup[ID_MAX];
static int g_popup_asked, g_popup_calls;
static int api_popup(void *ctx, const char *page_id) {
    (void)ctx;
    if (page_id && !id_ok(page_id)) return 0;
    plat_lock(&g_lock);
    copy(g_popup, sizeof g_popup, page_id);
    g_popup_asked = 1, g_popup_calls++;
    plat_unlock(&g_lock);
    return 1;
}
const char *fake_ui_popup_shown(void) { return g_popup_asked ? g_popup : NULL; }
int fake_ui_popup_calls(void) { return g_popup_calls; }

static void api_log(void *ctx, const char *fmt, ...) {
    char line[1024];
    va_list ap;
    (void)ctx;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt ? fmt : "", ap);
    va_end(ap);
    plat_lock(&g_lock);
    memcpy(F.last_log, line, sizeof line);
    F.log_count++;
    plat_unlock(&g_lock);
    printf("  [mod mkwmp] %s\n", line);
}

static int api_setting_get(void *ctx, const char *key, char *out, size_t cap) {
    int found = 0;
    (void)ctx;
    plat_lock_shared(&g_lock);
    for (int i = 0; i < F.nsettings && !found; i++)
        if (!strcmp(F.settings[i].key, key)) snprintf(out, cap, "%s", F.settings[i].value), found = 1;
    plat_unlock_shared(&g_lock);
    return found;
}

static int api_setting_set(void *ctx, const char *key, const char *value) {
    (void)ctx;
    if (!key || !*key || strlen(key) > 64 || (value && strlen(value) > 1024)) return 0;
    plat_lock(&g_lock);
    int at = 0;
    while (at < F.nsettings && strcmp(F.settings[at].key, key)) at++;
    int ok = 1;
    if (!value) {
        if (at < F.nsettings) F.settings[at] = F.settings[--F.nsettings];
    } else if (at == MAX_SETTINGS) ok = 0;
    else {
        if (at == F.nsettings) F.nsettings++;
        copy(F.settings[at].key, sizeof F.settings[at].key, key);
        copy(F.settings[at].value, sizeof F.settings[at].value, value);
    }
    plat_unlock(&g_lock);
    return ok;
}

static const char *api_i18n(void *ctx, const char *key) { (void)ctx, (void)key; return NULL; }

static uint32_t api_texture_create(void *ctx, int w, int h, const uint8_t *rgba, int row_bytes, int flags) {
    (void)ctx, (void)flags;
    return rgba && w > 0 && h > 0 && row_bytes >= w * 4 ? (uint32_t)plat_inc(&F.textures) : 0;
}
static int g_tex_updates, g_tex_destroys;   // since the process started (fake_ui_texture_calls)
static int api_texture_update(void *ctx, uint32_t texture, const uint8_t *rgba, int row_bytes) {
    (void)ctx, (void)row_bytes;
    if (texture && rgba) plat_inc(&g_tex_updates);
    return texture && rgba;
}
static void api_texture_destroy(void *ctx, uint32_t texture) {
    (void)ctx;
    if (texture) plat_inc(&g_tex_destroys);
}

static void api_on_fault(void *ctx, void (*cb)(void *user), void *user) {
    (void)ctx;
    plat_lock(&g_lock);
    F.fault_cb = cb, F.fault_user = user;
    plat_unlock(&g_lock);
}

static void api_on_close(void *ctx, void (*cb)(void *user), void *user) {
    (void)ctx;
    plat_lock(&g_lock);
    F.close_cb = cb, F.close_user = user;
    plat_unlock(&g_lock);
}

void fake_ui_set_language(const char *language) { snprintf(g_language, sizeof g_language, "%s", language ? language : ""); }

void fake_ui_reset(uint32_t host, const char *mod_dir) {
    plat_lock(&g_lock);
    docs_free();
    memset(&F, 0, sizeof F);
    copy(F.mod_dir, sizeof F.mod_dir, mod_dir);
    F.api = (MkwUiApi){
        .size = sizeof(MkwUiApi), .version = MKW_UI_VERSION, .host = host, .ctx = &F, .port_version = "0.2.0-mkwmp",
        .mod_dir = F.mod_dir, .mod_name = "mkwmp", .language = g_language, .profile_name = "Player", .log = api_log,
        .setting_get = api_setting_get, .setting_set = api_setting_set, .i18n = api_i18n, .page = api_page,
        .nav_item = api_nav_item, .tab = api_tab, .home_item = api_home_item, .toast = api_toast, .remove = api_remove,
        .invalidate = api_invalidate, .open = api_open, .texture_create = api_texture_create,
        .texture_update = api_texture_update, .texture_destroy = api_texture_destroy, .on_fault = api_on_fault,
        .on_close = api_on_close, .welcome = api_welcome, .document_set = g_no_documents ? NULL : api_document_set,
        .text = api_text, .format = api_format, .open_url = g_with_open_url ? api_open_url : NULL,
        .popup = g_with_popup ? api_popup : NULL};
    if (!g_with_popup) F.api.size = offsetof(MkwUiApi, popup);   // a runtime whose table ends at format
    g_url[0] = 0, g_popup[0] = 0, g_popup_asked = 0, g_popup_calls = 0;
    if (g_no_catalogs) F.api.size = offsetof(MkwUiApi, text), F.api.text = NULL, F.api.format = NULL;
    plat_unlock(&g_lock);
    // the player of the tests chose MKWMP servers, which most pages here are about; Nextendo is the mod's default
    // provider (nothing chosen): a test of that default clears it (fake_ui_setting("play_on", ""))
    api_setting_set(&F, "play_on", "mkwmp");
}

const MkwUiApi *fake_ui_api(void) { return &F.api; }

const void *fake_ui_extension(const char *name, uint32_t version) {
    plat_inc(&F.ext_calls);
    return name && !strcmp(name, MKW_UI_EXT_NAME) && version && version <= MKW_UI_VERSION ? &F.api : NULL;
}

int fake_ui_extension_calls(void) { return plat_load(&F.ext_calls); }

void fake_ui_setting(const char *key, const char *value) { api_setting_set(&F, key, value); }

int fake_ui_setting_is(const char *key, const char *value) {
    char v[1025];
    return api_setting_get(&F, key, v, sizeof v) && !strcmp(v, value);
}

// ---- text
typedef struct Text { char *out; size_t cap, len; } Text;

static void put(Text *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(Text *t, const char *fmt, ...) {
    va_list ap;
    if (!t->out || t->len + 1 >= t->cap) return;
    va_start(ap, fmt);
    int n = vsnprintf(t->out + t->len, t->cap - t->len, fmt, ap);
    va_end(ap);
    if (n > 0) t->len = t->len + (size_t)n < t->cap ? t->len + (size_t)n : t->cap - 1;
}

static void put_names(Text *t, const char *const *names, int n) {
    put(t, " [");
    for (int i = 0; i < n; i++) put(t, "%s%s", i ? "|" : "", names && names[i] ? names[i] : "");
    put(t, "]");
}

static void put_reg_tail(Text *t, const Reg *r, int with_order) {
    if (r->icon[0]) put(t, " icon=%s", r->icon);
    if (r->page[0]) put(t, " page=%s", r->page);
    if (with_order) put(t, " order=%d", (int)r->order);
    if (r->badge) put(t, " badge=%d", (int)r->badge);
}

static void put_reg(Text *t, const Reg *r) {
    static const char *const home[] = {"?", "dock", "card", "sidebar", "shortcut"};
    switch (r->kind) {
    case MKW_UI_PAGE:
        put(t, "page %s %s \"%s\"", r->id, r->variant == MKW_UI_LAYOUT_SIDEBAR_CONTENT ? "sidebar" : "content", shown(r->title_key, r->title));
        if (r->present == MKW_UI_PRESENT_DRAWER) put(t, " drawer");
        if (r->present == MKW_UI_PRESENT_POPUP) put(t, " popup");
        if (r->start[0]) put(t, " start=%s", r->start);
        if (r->icon[0]) put(t, " icon=%s", r->icon);
        if (r->text[0] || r->text_key[0]) put(t, " \"%s\"", shown(r->text_key, r->text));
        break;
    case MKW_UI_NAV_ITEM:
        put(t, "nav %s/%s \"%s\"", r->parent, r->id, shown(r->title_key, r->title));
        put_reg_tail(t, r, 1);
        break;
    case MKW_UI_TAB:
        put(t, "tab %s \"%s\"", r->id, shown(r->title_key, r->title));
        put_reg_tail(t, r, 1);
        break;
    case MKW_UI_HOME_ITEM:
        put(t, "home %s %s \"%s\"", r->id, home[r->variant <= 4 ? r->variant : 0], shown(r->title_key, r->title));
        if (r->text[0] || r->text_key[0]) put(t, " \"%s\"", shown(r->text_key, r->text));
        put_reg_tail(t, r, 1);
        if (r->variant == MKW_UI_HOME_SHORTCUT)
            put(t, " button=%s", r->button == MKW_UI_BUTTON_Y ? "y" : r->button == MKW_UI_BUTTON_X ? "x" : "none");
        if (r->tone) put(t, " tone=%s", tone_name(r->tone));
        break;
    default:
        put(t, "toast %s %s \"%s\" \"%s\"", r->id, tone_name(r->tone), r->title, r->text);
        if (r->page[0]) put(t, " page=%s", r->page);
        break;
    }
    if (r->flags) put(t, " flags=%u", (unsigned)r->flags);
    put(t, "\n");
}

// The registrations of kind (parent NULL: any) by order, then age, each once. g_lock held.
static void put_sorted(Text *t, uint32_t kind, const char *parent) {
    char done[MAX_REGS] = {0};
    for (;;) {
        int best = -1;
        for (int i = 0; i < F.nregs; i++) {
            const Reg *r = &F.regs[i];
            if (done[i] || r->kind != kind || (parent && strcmp(r->parent, parent))) continue;
            if (best < 0 || r->order < F.regs[best].order || (r->order == F.regs[best].order && r->seq < F.regs[best].seq))
                best = i;
        }
        if (best < 0) return;
        done[best] = 1;
        put_reg(t, &F.regs[best]);
    }
}

int fake_ui_dump(char *out, size_t cap) {
    Text t = {out, cap, 0};
    if (cap) out[0] = 0;
    plat_lock_shared(&g_lock);
    for (int i = 0; i < F.nregs; i++)
        if (F.regs[i].kind == MKW_UI_PAGE) {
            put_reg(&t, &F.regs[i]);
            put_sorted(&t, MKW_UI_NAV_ITEM, F.regs[i].id);
        }
    put_sorted(&t, MKW_UI_TAB, NULL);
    put_sorted(&t, MKW_UI_HOME_ITEM, NULL);
    put_sorted(&t, MKW_UI_TOAST, NULL);
    int n = count(MKW_UI_ANY);
    plat_unlock_shared(&g_lock);
    return n;
}

int fake_ui_count(uint32_t kind) {
    plat_lock_shared(&g_lock);
    int n = count(kind);
    plat_unlock_shared(&g_lock);
    return n;
}

// "page/entry" for a sidebar entry. g_lock held.
static Reg *find_named(uint32_t kind, const char *id) {
    if (kind != MKW_UI_NAV_ITEM) return find(kind, id, "");
    const char *slash = strchr(id, '/');
    char page[ID_MAX];
    if (!slash || (size_t)(slash - id) >= sizeof page) return NULL;
    memcpy(page, id, (size_t)(slash - id));
    page[slash - id] = 0;
    return find(kind, slash + 1, page);
}

int fake_ui_has(uint32_t kind, const char *id) {
    plat_lock_shared(&g_lock);
    int has = find_named(kind, id) != NULL;
    plat_unlock_shared(&g_lock);
    return has;
}

int fake_ui_refusals(void) {
    plat_lock_shared(&g_lock);
    int n = F.refusals;
    plat_unlock_shared(&g_lock);
    return n;
}

// ---- the builder. MkwUiBuilder has no context of its own: it is the first member of the pass, as in the runtime.
typedef struct Pass {
    MkwUiBuilder b;
    Text t;
    int n;
    Event events[MAX_EVENTS];
    int nevents;
} Pass;

static Pass *pass_of(const MkwUiBuilder *b) { return (Pass *)(uintptr_t)b; }

static const Event *event_of(const MkwUiBuilder *b, const char *id, int type) {
    Pass *p = pass_of(b);
    for (int i = 0; id && i < p->nevents; i++)
        if (p->events[i].type == type && !strcmp(p->events[i].id, id)) return &p->events[i];
    return NULL;
}

static int pressed(const MkwUiBuilder *b, const char *id) {
    const Event *e = event_of(b, id, EV_ACTIVATE);
    return e && e->ivalue == 0;
}

static const char *s(const char *text) { return text ? text : ""; }

static void b_section(const MkwUiBuilder *b, const char *title) {
    pass_of(b)->n++;
    put(&pass_of(b)->t, "section \"%s\"\n", s(title));
}
static void b_text(const MkwUiBuilder *b, uint32_t tone, const char *text) {
    pass_of(b)->n++;
    put(&pass_of(b)->t, "text %s \"%s\"\n", tone_name(tone), s(text));
}
static void b_busy(const MkwUiBuilder *b, const char *text) {
    pass_of(b)->n++;
    put(&pass_of(b)->t, "busy \"%s\"\n", s(text));
}
static void b_spacer(const MkwUiBuilder *b, float height) {
    pass_of(b)->n++;
    put(&pass_of(b)->t, "spacer %g\n", (double)height);
}
static void b_image(const MkwUiBuilder *b, uint32_t texture, float width, float height) {
    pass_of(b)->n++;
    put(&pass_of(b)->t, "image %u %gx%g\n", (unsigned)texture, (double)width, (double)height);
}
static void b_disabled(const MkwUiBuilder *b, int on) { put(&pass_of(b)->t, "disabled %s\n", on ? "on" : "off"); }

static int b_row_toggle(const MkwUiBuilder *b, const char *id, const char *label, const char *desc, int *on) {
    const Event *e = event_of(b, id, EV_VALUE);
    (void)desc;
    if (e) *on = e->ivalue != 0;
    pass_of(b)->n++;
    put(&pass_of(b)->t, "row_toggle %s \"%s\" %s\n", s(id), s(label), *on ? "on" : "off");
    return e != NULL;
}

static int b_row_choice(const MkwUiBuilder *b, const char *id, const char *label, const char *desc,
                        const char *const *names, int n, int *current) {
    const Event *e = event_of(b, id, EV_VALUE);
    (void)desc;
    if (e) *current = e->ivalue;
    pass_of(b)->n++;
    put(&pass_of(b)->t, "row_choice %s \"%s\" %d", s(id), s(label), *current);
    put_names(&pass_of(b)->t, names, n);
    put(&pass_of(b)->t, "\n");
    return e != NULL;
}

static int b_row_range(const MkwUiBuilder *b, const char *id, const char *label, const char *desc, double lo, double hi,
                       double step, const char *fmt, double *value) {
    const Event *e = event_of(b, id, EV_VALUE);
    (void)desc;
    if (e) *value = e->num;
    pass_of(b)->n++;
    put(&pass_of(b)->t, "row_range %s \"%s\" %g %g..%g step %g fmt \"%s\"\n", s(id), s(label), *value, lo, hi, step,
        fmt ? fmt : "%g");
    return e != NULL;
}

static int b_row_text(const MkwUiBuilder *b, const char *id, const char *label, const char *hint, char *buf, int cap,
                      uint32_t flags) {
    const Event *e = event_of(b, id, EV_VALUE);
    if (e && cap > 0) snprintf(buf, (size_t)(cap < 256 ? cap : 256), "%s", e->text);
    pass_of(b)->n++;
    put(&pass_of(b)->t, "row_text %s \"%s\" \"%s\" cap=%d flags=%u", s(id), s(label), buf, cap, (unsigned)flags);
    if (hint && *hint) put(&pass_of(b)->t, " hint=\"%s\"", hint);
    put(&pass_of(b)->t, "\n");
    return e != NULL;
}

static int b_row_action(const MkwUiBuilder *b, const char *id, const char *label, const char *value, const char *desc) {
    (void)desc;
    pass_of(b)->n++;
    put(&pass_of(b)->t, "row_action %s \"%s\"", s(id), s(label));
    if (value) put(&pass_of(b)->t, " \"%s\"", value);
    put(&pass_of(b)->t, "\n");
    return pressed(b, id);
}

static int b_button(const MkwUiBuilder *b, const char *id, const char *label, uint32_t style) {
    static const char *const styles[] = {"normal", "primary", "danger"};
    pass_of(b)->n++;
    put(&pass_of(b)->t, "button %s \"%s\" %s\n", s(id), s(label), style < 3 ? styles[style] : "?");
    return pressed(b, id);
}

// icon=NAME for a named icon; icon=avatar for a person's disc, icon=avatar+texture when a picture is on it.
static void put_icon(const MkwUiBuilder *b, const MkwUiIcon *icon) {
    if (!icon) return;
    if (icon->kind == MKW_UI_ICON_NAMED) put(&pass_of(b)->t, " icon=%s", s(icon->name));
    else if (icon->kind == MKW_UI_ICON_AVATAR) put(&pass_of(b)->t, " icon=avatar%s", icon->texture ? "+texture" : "");
}

static int b_card(const MkwUiBuilder *b, const char *id, const char *title, const char *text, const MkwUiIcon *icon,
                  uint32_t tone) {
    pass_of(b)->n++;
    put(&pass_of(b)->t, "card %s \"%s\" \"%s\"", s(id), s(title), s(text));
    put_icon(b, icon);
    put(&pass_of(b)->t, " %s\n", tone_name(tone));
    return pressed(b, id);
}

static void b_list_begin(const MkwUiBuilder *b, const char *id, const char *empty_text) {
    pass_of(b)->n++;
    put(&pass_of(b)->t, "list_begin %s", s(id));
    if (empty_text) put(&pass_of(b)->t, " \"%s\"", empty_text);
    put(&pass_of(b)->t, "\n");
}

static int b_list_item(const MkwUiBuilder *b, const char *id, const char *title, const char *detail,
                       const MkwUiIcon *icon, int32_t badge, const char *const *actions, int n_actions) {
    const Event *e = event_of(b, id, EV_ACTIVATE);
    pass_of(b)->n++;
    put(&pass_of(b)->t, "list_item %s \"%s\" \"%s\"", s(id), s(title), s(detail));
    put_icon(b, icon);
    if (badge) put(&pass_of(b)->t, " badge=%d", (int)badge);
    if (n_actions > 0) put_names(&pass_of(b)->t, actions, n_actions);
    put(&pass_of(b)->t, "\n");
    return !e ? 0 : e->ivalue == 0 ? 1 : e->ivalue <= n_actions ? 1 + e->ivalue : 0;
}

static int b_list_item2(const MkwUiBuilder *b, const MkwUiListItem *li) {
    const Event *e = event_of(b, li->id, EV_ACTIVATE);
    pass_of(b)->n++;
    put(&pass_of(b)->t, "list_item %s \"%s\" \"%s\"", s(li->id), s(li->title), s(li->detail));
    put_icon(b, &li->icon);
    if (li->badge) put(&pass_of(b)->t, " badge=%d", (int)li->badge);
    if (li->n_actions > 0) put_names(&pass_of(b)->t, li->actions, li->n_actions);
    put(&pass_of(b)->t, "\n");
    return !e ? 0 : e->ivalue == 0 ? 1 : e->ivalue <= li->n_actions ? 1 + e->ivalue : 0;
}

static void b_list_end(const MkwUiBuilder *b) {
    pass_of(b)->n++;
    put(&pass_of(b)->t, "list_end\n");
}

// The canvases of the last build (the test's thread): fake_ui_canvas runs the draw callback of one.
static struct { char id[ID_MAX]; MkwUiDrawFn draw; void *user; } g_canvas[8];
static int g_ncanvas;

static void b_canvas(const MkwUiBuilder *b, const char *id, float width, float height, MkwUiDrawFn draw, void *user) {
    if (g_ncanvas < 8) {
        copy(g_canvas[g_ncanvas].id, sizeof g_canvas[0].id, id);
        g_canvas[g_ncanvas].draw = draw, g_canvas[g_ncanvas].user = user;
        g_ncanvas++;
    }
    pass_of(b)->n++;
    put(&pass_of(b)->t, "canvas %s %gx%g\n", s(id), (double)width, (double)height);
}

// What a canvas drew: the runtime's rules for a list (a command outside its list or an index outside the vertices is
// left out; here it is counted as bad).
static FakeCanvasResult *g_result;
static void canvas_triangles(const MkwUiCanvas *c, const MkwDrawList *lists, int n) {
    FakeCanvasResult *r = g_result;
    (void)c;
    r->calls++;
    for (int i = 0; i < n; i++) {
        const MkwDrawList *l = &lists[i];
        r->lists++, r->vertices += l->n_vtx, r->indices += l->n_idx, r->commands += l->n_cmd;
        for (uint32_t v = 0; v < l->n_vtx; v++) {
            if (!r->has_box || l->vtx[v].x < r->min_x) r->min_x = l->vtx[v].x;
            if (!r->has_box || l->vtx[v].y < r->min_y) r->min_y = l->vtx[v].y;
            if (!r->has_box || l->vtx[v].x > r->max_x) r->max_x = l->vtx[v].x;
            if (!r->has_box || l->vtx[v].y > r->max_y) r->max_y = l->vtx[v].y;
            r->has_box = 1;
        }
        for (uint32_t k = 0; k < l->n_cmd; k++) {
            const MkwDrawCmd *cmd = &l->cmd[k];
            if (!cmd->texture) r->untextured++;
            else if (cmd->texture > r->max_texture) r->max_texture = cmd->texture;
            if (cmd->idx_count % 3 || cmd->idx_offset + cmd->idx_count > l->n_idx) { r->bad++; continue; }
            for (uint32_t x = 0; x < cmd->idx_count; x++)
                if (cmd->vtx_offset + l->idx[cmd->idx_offset + x] >= l->n_vtx) r->bad++;
        }
    }
}

int fake_ui_canvas(const char *id, float width, float height, float dt, FakeCanvasResult *out) {
    memset(out, 0, sizeof *out);
    for (int i = 0; i < g_ncanvas; i++) {
        if (strcmp(g_canvas[i].id, id)) continue;
        MkwUiCanvas c = {.size = sizeof c, .width = width, .height = height, .scale = 1, .dt = dt, .triangles = canvas_triangles};
        g_result = out;
        g_canvas[i].draw(&c, g_canvas[i].user);
        g_result = NULL;
        return 1;
    }
    return 0;
}

void fake_ui_texture_calls(int *created, int *updated, int *destroyed) {
    if (created) *created = (int)F.textures;
    if (updated) *updated = g_tex_updates;
    if (destroyed) *destroyed = g_tex_destroys;
}

static int g_no_progress;
void fake_ui_no_progress(int on) { g_no_progress = on; }
static void b_progress(const MkwUiBuilder *b, const char *label, float fraction, const char *text, uint32_t tone) {
    pass_of(b)->n++;
    put(&pass_of(b)->t, "progress \"%s\" %.2f \"%s\" %s\n", s(label), (double)fraction, s(text), tone_name(tone));
}

// MkwUiBuilder.column / columns_end / heading (a runtime with columns: fake_ui_with_columns)
static int g_with_columns;
void fake_ui_with_columns(int on) { g_with_columns = on; }
static void b_column(const MkwUiBuilder *b, const MkwUiColumn *c) {
    MkwUiColumn k = {0};
    if (c) memcpy(&k, c, c->size < sizeof k ? c->size : sizeof k);
    if (k.background && g_ncanvas < 8) {   // a background is one of the build's canvases
        copy(g_canvas[g_ncanvas].id, sizeof g_canvas[0].id, "column");
        g_canvas[g_ncanvas].draw = k.background, g_canvas[g_ncanvas].user = k.user;
        g_ncanvas++;
    }
    pass_of(b)->n++;
    put(&pass_of(b)->t, "column %g %s inset=%g%s%s\n", (double)k.weight, k.align == MKW_UI_ALIGN_CENTER ? "center" : "start",
        (double)k.inset, k.background ? " background" : "", k.flags & MKW_UI_COLUMN_DARK ? " dark" : "");
}
static void b_columns_end(const MkwUiBuilder *b) {
    pass_of(b)->n++;
    put(&pass_of(b)->t, "columns_end\n");
}
static void b_heading(const MkwUiBuilder *b, const char *text) {
    pass_of(b)->n++;
    put(&pass_of(b)->t, "heading \"%s\"\n", s(text));
}

static int b_was_activated(const MkwUiBuilder *b, const char *id) { return event_of(b, id, EV_ACTIVATE) != NULL; }

static int b_row_text2(const MkwUiBuilder *b, const char *id, const char *label, const char *hint, char *buf, int cap,
                       const MkwUiTextRule *rule) {
    const Event *e = event_of(b, id, EV_VALUE);
    if (e && cap > 0) snprintf(buf, (size_t)(cap < 256 ? cap : 256), "%s", e->text);
    pass_of(b)->n++;
    put(&pass_of(b)->t, "row_text %s \"%s\" \"%s\" cap=%d flags=%u", s(id), s(label), buf, cap, rule ? (unsigned)rule->flags : 0u);
    if (rule) put(&pass_of(b)->t, " min=%d max=%d", (int)rule->min_chars, (int)rule->max_chars);
    if (hint && *hint) put(&pass_of(b)->t, " hint=\"%s\"", hint);
    put(&pass_of(b)->t, "\n");
    return e != NULL;
}

static int b_ask(const MkwUiBuilder *b, const char *id, const char *title, const char *text, const char *const *answers,
                 int n, uint32_t style) {
    static const char *const styles[] = {"normal", "primary", "danger"};
    const Event *e = event_of(b, id, EV_ANSWER);
    pass_of(b)->n++;
    put(&pass_of(b)->t, "ask %s \"%s\" \"%s\"", s(id), s(title), s(text));
    put_names(&pass_of(b)->t, answers, n);
    put(&pass_of(b)->t, " %s\n", style < 3 ? styles[style] : "?");
    return e ? (e->ivalue < 0 ? -1 : 1 + e->ivalue) : 0;
}

static void b_document(const MkwUiBuilder *b, const char *doc_id) {
    pass_of(b)->n++;
    put(&pass_of(b)->t, "document %s\n", s(doc_id));
}

static const char *b_tr(const MkwUiBuilder *b, const char *key, const char *fallback) {
    (void)b;
    return api_text(NULL, key, fallback);
}

static const char *b_trf(const MkwUiBuilder *b, const char *key, const char *fallback, const char *const *names,
                         const char *const *values, int n) {
    static char out[4][1024];   // the build's, valid until it returns (the test's thread only; four at once is plenty)
    static int at;
    (void)b;
    char *o = out[at++ & 3];
    fill_names(api_text(NULL, key, fallback), names, values, n, o, sizeof out[0]);
    return o;
}

int fake_ui_build(uint32_t kind, const char *id, int opened, char *out, size_t cap) {
    static Pass p;   // the test's thread only
    if (cap) out[0] = 0;
    plat_lock(&g_lock);
    Reg *r = find_named(kind, id);
    MkwUiBuildFn build = r ? r->build : NULL;
    void *user = r ? r->user : NULL;
    memset(&p, 0, sizeof p);
    memcpy(p.events, F.events, sizeof p.events);
    p.nevents = F.nevents;
    F.nevents = 0;
    uint32_t host = F.api.host;
    plat_unlock(&g_lock);
    g_ncanvas = 0;
    if (!build) return -1;
    p.t = (Text){out, cap, 0};
    p.b = (MkwUiBuilder){
        .size = sizeof(MkwUiBuilder), .host = host, .scale = 1, .opened = opened, .language = g_language,
        .profile_name = "Player", .section = b_section, .text = b_text, .busy = b_busy, .spacer = b_spacer,
        .image = b_image, .disabled = b_disabled, .row_toggle = b_row_toggle, .row_choice = b_row_choice,
        .row_range = b_row_range, .row_text = b_row_text, .row_action = b_row_action, .button = b_button,
        .card = b_card, .list_begin = b_list_begin, .list_item = b_list_item, .list_end = b_list_end,
        .canvas = b_canvas, .was_activated = b_was_activated, .progress = g_no_progress ? NULL : b_progress,
        .row_text2 = b_row_text2, .list_item2 = b_list_item2, .ask = b_ask, .document = g_no_documents ? NULL : b_document, .tr = b_tr, .trf = b_trf,
        .column = b_column, .columns_end = b_columns_end, .heading = b_heading};
    if (!g_with_columns) p.b.size = offsetof(MkwUiBuilder, column), p.b.column = NULL, p.b.columns_end = NULL, p.b.heading = NULL;
    if (g_no_catalogs) p.b.size = offsetof(MkwUiBuilder, tr), p.b.tr = NULL, p.b.trf = NULL;
    build(&p.b, user);
    return p.n;
}

static void event(const char *id, int type, int32_t ivalue, double num, const char *text) {
    plat_lock(&g_lock);
    if (F.nevents < MAX_EVENTS) {
        Event *e = &F.events[F.nevents++];
        copy(e->id, sizeof e->id, id);
        e->type = type, e->ivalue = ivalue, e->num = num;
        copy(e->text, sizeof e->text, text);
    }
    plat_unlock(&g_lock);
}

void fake_ui_press(const char *item_id) { event(item_id, EV_ACTIVATE, 0, 0, NULL); }
void fake_ui_press_action(const char *item_id, int action) { event(item_id, EV_ACTIVATE, 1 + action, 0, NULL); }
void fake_ui_value_int(const char *item_id, int value) { event(item_id, EV_VALUE, value, 0, NULL); }
void fake_ui_value_num(const char *item_id, double value) { event(item_id, EV_VALUE, 0, value, NULL); }
void fake_ui_value_text(const char *item_id, const char *text) { event(item_id, EV_VALUE, 0, 0, text); }
void fake_ui_answer(const char *ask_id, int answer) { event(ask_id, EV_ANSWER, answer, 0, NULL); }

int fake_ui_activate(uint32_t kind, const char *id, char *page, size_t cap) {
    plat_lock_shared(&g_lock);
    Reg *r = kind == MKW_UI_HOME_ITEM || kind == MKW_UI_TOAST ? find(kind, id, "") : NULL;
    void (*activate)(void *) = r ? r->activate : NULL;
    void *user = r ? r->user : NULL;
    if (page && cap) copy(page, cap, r ? r->page : "");
    plat_unlock_shared(&g_lock);
    if (activate) activate(user);
    return r != NULL;
}

// ---- the host's side
static int end(int fault) {
    plat_lock(&g_lock);
    void (*cb)(void *) = fault ? F.fault_cb : F.close_cb;
    void *user = fault ? F.fault_user : F.close_user;
    if (fault) F.faulted = 1, F.nregs = 0, F.nevents = 0;   // the runtime takes them away before it tells the plugin
    else F.close_cb = NULL;
    plat_unlock(&g_lock);
    if (cb) cb(user);
    plat_lock(&g_lock);
    F.nregs = 0, F.nevents = 0;   // "registrations are gone when it returns"
    docs_free();
    plat_unlock(&g_lock);
    return cb != NULL;
}

int fake_ui_close(void) { return end(0); }
int fake_ui_fault(void) { return end(1); }

uint32_t fake_ui_invalidations(void) { return plat_load(&F.invalidations); }

int fake_ui_wait_invalidations(uint32_t above, uint32_t ms) {
    uint64_t until = plat_ms() + ms;
    while (fake_ui_invalidations() <= above) {
        if (plat_ms() >= until) return 0;
        plat_sleep_ms(1);
    }
    return 1;
}

const char *fake_ui_opened(void) { return F.open_asked ? F.opened : NULL; }
int fake_ui_log_count(void) { return F.log_count; }
const char *fake_ui_last_log(void) { return F.last_log; }
