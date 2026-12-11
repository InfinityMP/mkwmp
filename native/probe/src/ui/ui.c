// The mod's UI through mkw-recomp's "ui" extension: see ui.h. g_lock guards the table in use and the list of what is
// registered (held over a call into the runtime, which copies and returns: it never calls back from there). Start and
// stop are one at a time by g_busy, a flag and not a lock: the runtime calls them one after the other, and a fault
// inside a start (the runtime's guard leaves it where it was) must not make the on_close that follows wait for ever.
#include "ui.h"

#include "strings.h"
#include "../online/account.h"   // account_migrate_retired
#include "../online/core.h"
#include "../online/nextendo_auth.h"   // nextendo_provider
#include "../online/servers.h"
#include "../plat.h"

#include <stdio.h>
#include <string.h>

int ui_paste(const MkwUiBuilder *b, const char *id, char *buf, int cap) {
    char clip[1024];
#ifndef _WIN32
    (void)b, (void)id, (void)buf, (void)cap, (void)clip;
    return 0;   // the runtime's SDL has the clipboard, not the mod (plat_clipboard_get)
#else
    if (!b || !buf || cap < 2) return 0;
    if (!b->button(b, id, TR("common.paste", "Paste"), MKW_UI_BUTTON_NORMAL)) return 0;
    if (!plat_clipboard_get(clip, sizeof clip)) return 0;
    const char *s = clip;
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
    if (n > (size_t)cap - 1) {
        n = (size_t)cap - 1;
        while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--;   // a whole character
    }
    if (!n) return 0;
    memcpy(buf, s, n);
    buf[n] = 0;
    ui_invalidate();
    return 1;
#endif
}

// ---- the mode
const char *mkwmp_mode_name(MkwmpMode mode) {
    switch (mode) {
    case MKWMP_MODE_LAUNCHER: return "launcher";
    case MKWMP_MODE_NATIVE: return "native";
    case MKWMP_MODE_DIRECT: return "direct";
    default: return "none";
    }
}

int mkwmp_ui_table_ok(const MkwUiApi *ui) {
    return ui && ui->version >= MKW_UI_VERSION && ui->size >= offsetof(MkwUiApi, on_close) + sizeof ui->on_close &&
           ui->log && ui->setting_get && ui->setting_set && ui->page && ui->nav_item && ui->tab && ui->home_item &&
           ui->toast && ui->remove && ui->invalidate && ui->open && ui->on_fault && ui->on_close;
}

MkwmpMode mkwmp_mode_game(int launcher, const MkwPluginApi *api, const MkwUiApi **ui) {
    if (ui) *ui = NULL;
    if (launcher) return MKWMP_MODE_LAUNCHER;
    const MkwUiApi *table = mkw_ui_get(api);   // NULL by the table's size on a runtime without `extension`
    if (!mkwmp_ui_table_ok(table)) return MKWMP_MODE_DIRECT;
    if (ui) *ui = table;
    return MKWMP_MODE_NATIVE;
}

MkwmpMode mkwmp_mode_start_screen(int launcher, const MkwUiApi *ui) {
    if (!mkwmp_ui_table_ok(ui)) return MKWMP_MODE_NONE;
    return launcher ? MKWMP_MODE_LAUNCHER : MKWMP_MODE_NATIVE;
}

// ---- the UI's life
enum { MAX_RECORDS = 80, RECORD_ID = 130 };   // the registry's limits per plugin: 16 pages, 48 entries, 4 tabs, 8 home items

static int32_t g_busy;
static PlatLock g_lock = PLAT_LOCK_INIT;
static const MkwUiApi *g_ui;   // the table the UI runs on; NULL: no UI
static char g_version[48];
static struct { uint32_t kind; char id[RECORD_ID]; } g_records[MAX_RECORDS];
static int g_nrecords;

int mkwmp_ui_running(void) {
    plat_lock_shared(&g_lock);
    int on = g_ui != NULL;
    plat_unlock_shared(&g_lock);
    return on;
}

uint32_t mkwmp_ui_host(void) {
    plat_lock_shared(&g_lock);
    uint32_t host = g_ui ? g_ui->host : 0;
    plat_unlock_shared(&g_lock);
    return host;
}

const char *mkwmp_ui_version(void) { return g_version; }   // written before the first registration, then left alone
static char g_mod_dir[400];
const char *mkwmp_ui_mod_dir(void) { return g_mod_dir; }   // likewise
static char g_port[64];
const char *mkwmp_ui_port_version(void) { return g_port; }   // likewise
static uint32_t g_plugin_api;
void mkwmp_ui_set_plugin_api(uint32_t version) { g_plugin_api = version; }
uint32_t mkwmp_ui_plugin_api(void) { return g_plugin_api; }
uint32_t mkwmp_ui_ext_version(void) {
    plat_lock_shared(&g_lock);
    uint32_t v = g_ui ? g_ui->version : 0;
    plat_unlock_shared(&g_lock);
    return v;
}

// g_lock held.
static void remember(uint32_t kind, const char *id) {
    for (int i = 0; i < g_nrecords; i++)
        if (g_records[i].kind == kind && !strcmp(g_records[i].id, id)) return;
    if (g_nrecords == MAX_RECORDS || strlen(id) >= RECORD_ID) return;   // past the runtime's own limits: it refused
    g_records[g_nrecords].kind = kind;
    snprintf(g_records[g_nrecords++].id, RECORD_ID, "%s", id);
}

// g_lock held. A page's sidebar entries ("page/...") go with it.
static void forget(uint32_t kind, const char *id) {
    size_t n = strlen(id);
    int kept = 0;
    for (int i = 0; i < g_nrecords; i++) {
        const char *r = g_records[i].id;
        int same = (kind == MKW_UI_ANY || g_records[i].kind == kind) && !strcmp(r, id);
        int entry_of = (kind == MKW_UI_ANY || kind == MKW_UI_PAGE) && g_records[i].kind == MKW_UI_NAV_ITEM &&
                       !strncmp(r, id, n) && r[n] == '/';
        if (!same && !entry_of) g_records[kept++] = g_records[i];
    }
    g_nrecords = kept;
}

int ui_page(MkwUiPage page) {
    page.size = sizeof page;
    plat_lock(&g_lock);
    int ok = g_ui && page.id && g_ui->page(g_ui->ctx, &page);
    if (ok) remember(MKW_UI_PAGE, page.id);
    plat_unlock(&g_lock);
    return ok;
}

int ui_nav(MkwUiNavItem item) {
    char id[RECORD_ID];
    item.size = sizeof item;
    if (!item.page || !item.id || snprintf(id, sizeof id, "%s/%s", item.page, item.id) >= (int)sizeof id) return 0;
    plat_lock(&g_lock);
    int ok = g_ui && g_ui->nav_item(g_ui->ctx, &item);
    if (ok) remember(MKW_UI_NAV_ITEM, id);
    plat_unlock(&g_lock);
    return ok;
}

int ui_tab(MkwUiTab tab) {
    tab.size = sizeof tab;
    plat_lock(&g_lock);
    int ok = g_ui && tab.id && g_ui->tab(g_ui->ctx, &tab);
    if (ok) remember(MKW_UI_TAB, tab.id);
    plat_unlock(&g_lock);
    return ok;
}

int ui_home(MkwUiHomeItem item) {
    item.size = sizeof item;
    plat_lock(&g_lock);
    int ok = g_ui && item.id && g_ui->home_item(g_ui->ctx, &item);
    if (ok) remember(MKW_UI_HOME_ITEM, item.id);
    plat_unlock(&g_lock);
    return ok;
}

int ui_toast(uint32_t tone, const char *id, const char *title, const char *text) {
    MkwUiToast toast = {.size = sizeof toast, .tone = tone, .id = id, .title = title, .text = text};
    plat_lock(&g_lock);
    int ok = g_ui && g_ui->toast(g_ui->ctx, &toast);
    plat_unlock(&g_lock);
    return ok;
}

int ui_toast_page(uint32_t tone, const char *id, const char *title, const char *text, const char *page, float seconds) {
    MkwUiToast toast = {.size = sizeof toast, .tone = tone, .id = id, .title = title, .text = text, .seconds = seconds,
                        .page = page};
    plat_lock(&g_lock);
    int ok = g_ui && g_ui->toast(g_ui->ctx, &toast);
    plat_unlock(&g_lock);
    return ok;
}

int ui_open_url(const char *url) {
    if (!url) return 0;
    plat_lock_shared(&g_lock);
    const MkwUiApi *ui = g_ui;
    plat_unlock_shared(&g_lock);
    if (ui && MKW_UI_HAS(ui, MkwUiApi, open_url) && ui->open_url) return ui->open_url(ui->ctx, url);
    return plat_open_url(url);   // a runtime from before open_url
}

int ui_remove(uint32_t kind, const char *id) {
    if (!id) return 0;
    plat_lock(&g_lock);
    int n = g_ui ? g_ui->remove(g_ui->ctx, kind, id) : 0;
    if (g_ui) forget(kind, id);
    plat_unlock(&g_lock);
    return n;
}

int ui_open(const char *page_id) {
    plat_lock(&g_lock);
    int ok = g_ui && g_ui->open(g_ui->ctx, page_id);
    plat_unlock(&g_lock);
    return ok;
}

int ui_has_popup(void) {
    plat_lock_shared(&g_lock);
    int has = g_ui && MKW_UI_HAS(g_ui, MkwUiApi, popup) && g_ui->popup;
    plat_unlock_shared(&g_lock);
    return has;
}

int ui_popup(const char *page_id) {
    plat_lock_shared(&g_lock);
    const MkwUiApi *ui = g_ui && MKW_UI_HAS(g_ui, MkwUiApi, popup) ? g_ui : NULL;
    plat_unlock_shared(&g_lock);
    return ui && ui->popup && ui->popup(ui->ctx, page_id);
}

int mkwmp_setup_locked(const MkwUiBuilder *b) { return b && b->host == MKW_UI_HOST_GAME && online_core_setup_locked(); }

const char *mkwmp_setup_locked_text(void) {
    return TR("setup.locked", "Online play started with this setup: start the game again to change it.");
}

const MkwUiApi *ui_api(void) {
    plat_lock_shared(&g_lock);
    const MkwUiApi *ui = g_ui;
    plat_unlock_shared(&g_lock);
    return ui;
}

int ui_person_item(const MkwUiBuilder *b, const char *id, const char *name, const char *title, const char *detail, uint32_t texture,
                   uint32_t tone, const char *const *actions, int n_actions) {
    if (b && MKW_UI_HAS(b, MkwUiBuilder, list_item2) && b->list_item2) {
        MkwUiListItem li = {.size = sizeof li, .id = id, .title = title, .detail = detail ? detail : "", .badge = MKW_UI_BADGE_NONE,
                            .tone = tone, .actions = actions, .n_actions = n_actions};
        li.icon = (MkwUiIcon){.kind = MKW_UI_ICON_AVATAR, .texture = texture, .name = name && name[0] ? name : title};
        return b->list_item2(b, &li);
    }
    MkwUiIcon icon = ui_icon("user");   // a runtime from before list_item2: the named icon
    return b->list_item(b, id, title, detail ? detail : "", &icon, MKW_UI_BADGE_NONE, actions, n_actions);
}

void ui_invalidate(void) {
    plat_lock(&g_lock);
    if (g_ui) g_ui->invalidate(g_ui->ctx);
    plat_unlock(&g_lock);
}

// ---- the core's host: the table's settings and log (ctx is the table, which stays valid until the process ends)
static void host_log(void *ctx, const char *line) {
    const MkwUiApi *ui = ctx;
    ui->log(ui->ctx, "%s", line);
}
static int host_setting_get(void *ctx, const char *key, char *out, size_t cap) {
    const MkwUiApi *ui = ctx;
    return ui->setting_get(ui->ctx, key, out, cap);
}
static int host_setting_set(void *ctx, const char *key, const char *value) {
    const MkwUiApi *ui = ctx;
    return ui->setting_set(ui->ctx, key, value);
}
static void host_invalidate(void *ctx) {
    const MkwUiApi *ui = ctx;
    ui->invalidate(ui->ctx);
}

static int enter(void) { return plat_cas(&g_busy, 1, 0) == 0; }
static void leave(void) { plat_store(&g_busy, 0); }

// Between enter and leave. The core's worker first (it may be inside a helper above, waiting for g_lock), then what
// is registered: home items and tabs, then the pages with their entries. Nothing when the UI does not run.
static void stop_now(const char *why) {
    if (!mkwmp_ui_running()) return;
    online_core_stop();
    plat_lock(&g_lock);
    const MkwUiApi *ui = g_ui;
    int n = 0;
    for (int pass = 0; ui && pass < 2; pass++)
        for (int i = 0; i < g_nrecords; i++)
            if ((g_records[i].kind == MKW_UI_NAV_ITEM) == pass) n += ui->remove(ui->ctx, g_records[i].kind, g_records[i].id);
    g_nrecords = 0;
    g_ui = NULL;
    plat_unlock(&g_lock);
    mkwmp_str_set_api(NULL);   // the runtime's texts end with the UI: English until the next start
    if (ui) ui->log(ui->ctx, "ui: closed (%s): the online core stopped, %d registration(s) removed", why, n);
}

static void on_close(void *user) {
    (void)user;
    if (!enter()) return;
    stop_now("the host is done with the mod's UI");
    leave();
}

// A callback of ours faulted: the runtime already took every registration away and refuses new ones until the next
// start, so the core has nobody to show its state to.
static void on_fault(void *user) {
    (void)user;
    if (!enter()) return;
    stop_now("a page of the mod faulted; no pages until the next start");
    leave();
}

void mkwmp_ui_stop(void) {
    if (!enter()) return;
    stop_now("stopped by the mod");
    leave();
}

// A server can name an Identity Provider the settings do not have yet (a mod updated from one that knew none): asked
// once at each start, on the worker, and never while PLAY goes to the other network.
static void job_follow(void *arg) {
    (void)arg;
    if (nextendo_provider() != NX_PLAY_MKWMP) return;
    servers_follow();
    account_consent_sync(0);   // behind it: a new privacy policy has to be accepted again
}

int mkwmp_ui_start(const MkwUiApi *ui, const char *version) {
    if (!mkwmp_ui_table_ok(ui) || !enter()) return 0;
    plat_lock_shared(&g_lock);
    const MkwUiApi *running = g_ui;
    plat_unlock_shared(&g_lock);
    int ok = running == ui;
    if (!running) {
        OnlineHost host = {.ctx = (void *)(uintptr_t)ui,
                           .where = ui->host == MKW_UI_HOST_GAME ? ONLINE_HOST_GAME : ONLINE_HOST_START_SCREEN,
                           .log = host_log, .setting_get = host_setting_get, .setting_set = host_setting_set,
                           .invalidate = host_invalidate};
        if (!online_core_start(&host)) {
            ui->log(ui->ctx, "ui: the online core has no worker thread: no pages");
        } else {
            plat_lock(&g_lock);
            snprintf(g_version, sizeof g_version, "%s", version ? version : "");
            snprintf(g_mod_dir, sizeof g_mod_dir, "%s", ui->mod_dir ? ui->mod_dir : "");
            snprintf(g_port, sizeof g_port, "%s", ui->port_version ? ui->port_version : "");
            g_ui = ui;
            plat_unlock(&g_lock);
            ui->on_close(ui->ctx, on_close, NULL);
            ui->on_fault(ui->ctx, on_fault, NULL);
            mkwmp_str_set_api(ui);   // the mod's catalogs, when this runtime reads them (else English)
            mkwmp_str_set_language(MKW_UI_HAS(ui, MkwUiApi, language) ? ui->language : NULL);
            account_migrate_retired();   // before the pages' first reads: the official server's old address, rewritten once
            ok = mkwmp_ui_pages_register();
            if (!ok) stop_now("the runtime refused the Options page");
            else {
                online_core_post(job_follow, NULL);   // the pages are there: servers_on_selected is set
                plat_lock_shared(&g_lock);
                int n = g_nrecords;
                plat_unlock_shared(&g_lock);
                ui->log(ui->ctx, "ui: MKWRecompMP %s in %s (\"ui\" %u): the online core runs, %d registration(s)", g_version,
                        ui->host == MKW_UI_HOST_GAME ? "the game" : "the start screen", (unsigned)ui->version, n);
            }
        }
    }
    leave();
    return ok;
}
