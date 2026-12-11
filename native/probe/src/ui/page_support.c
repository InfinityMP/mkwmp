// Options > Support: see page_support.h. The settings and mkw.ini are read and written on the core's worker; the
// report's zip is made on a thread of its own (it reads and compresses some megabytes). A build only shows what they
// left.
#include "page_support.h"

#include <string.h>

int mkwmp_debug_setting_on(const char *value) { return value && !strcmp(value, "1"); }

#ifdef MKWMP_BUILTIN
int mkwmp_page_support_register(int order) {
    (void)order;
    return 1;
}
#else

#include "ui.h"

#include "../log.h"
#include "../online/bugreport.h"
#include "../online/core.h"
#include "../plat.h"
#include "../plat_files.h"

#include <stdio.h>
#include <stdlib.h>

static const struct {
    const char *title, *found_bug, *found_bug_caption, *saving, *failed, *ready, *step_zip, *step_zip_desktop, *open_issue,
        *open_folder, *debug, *debug_caption, *perf, *perf_desc, *next_start, *debug_on, *debug_on_body;
} kSupportEn = {
    .title = K("support.title", "Support"),
    .found_bug = K("support.found_bug", "Found a Bug?"),
    .found_bug_caption = K("support.found_bug_caption", "Saves the logs as a zip on your Desktop and opens a GitHub issue with your versions filled in"),
    .saving = K("support.saving", "Saving the logs…"),
    .failed = K("support.failed", "The logs could not be saved"),
    .ready = K("support.ready", "Bug report ready"),
    .step_zip = K("support.step_zip", "Drag this file into the GitHub issue:"),
    .step_zip_desktop = K("support.step_zip_desktop", "Drag this file from your Desktop into the GitHub issue:"),
    .open_issue = K("support.open_issue", "Open an Issue"),
    .open_folder = K("support.open_folder", "Show in Folder"),
    .debug = K("support.debug", "Debug Mode"),
    .debug_caption = K("support.debug_caption", "Add more information to your logs during your sessions. It is slow and it should be used only for debugging issues."),
    .perf = K("support.perf", "Performance log"),
    .perf_desc = K("support.perf_desc", "Writes frame timings to a file."),
    .next_start = K("support.next_start", "Changes apply the next time the game starts."),
    .debug_on = K("support.debug_on", "Debug mode is on"),
    .debug_on_body = K("support.debug_on_body", "The game will run slower and write much larger logs. Use it only while you investigate a problem."),
};
MKWMP_STR_TABLE(kSupport, kSupportEn)
#define kSupport (*kSupport_get_())

enum { IDLE, WORKING, DONE, FAILED };

static int32_t g_read, g_debug, g_perf = -1;   // g_perf: -1 no mkw.ini to change
static int32_t g_state = IDLE;
static BugReportOut g_out;                     // the worker's, until g_state says DONE or FAILED
static int g_home;                             // the start screen's card is registered

// The start screen's card while Debug Mode is on (it slows the game down: said where Play is)
static void home_update(void) {
    int want = plat_load(&g_debug) && mkwmp_ui_host() == MKW_UI_HOST_LAUNCHER;
    if (want) {
        g_home = ui_home((MkwUiHomeItem){.kind = MKW_UI_HOME_CARD, .id = "debug-mode", UI_TITLE(kSupportEn.debug_on),
                                         UI_SUBTITLE(kSupportEn.debug_on_body), .icon = ui_icon("warning"), .order = 95,
                                         .tone = MKW_UI_TONE_WARN, .page = "options"});
    } else if (g_home) {
        ui_remove(MKW_UI_HOME_ITEM, "debug-mode");
        g_home = 0;
    }
}

void mkwmp_support_runtime(void) {
    static const char *const kLogs[] = {"mkw.log", "launcher.log", "setup.log", "warm.log", NULL};
    static const char *const kOldLogs[] = {"mkw.1.log", "mkw.2.log", "mkw.3.log", "mkw.4.log", NULL};
    static const char *const kGameFiles[] = {"mkw.ini", "setup-state.json", NULL};
    bugreport_set_runtime(&(BugReportRuntime){.log_dir = "logs", .logs = kLogs, .old_logs = kOldLogs,
                                              .game_files = kGameFiles, .settings = "mkw.ini", .perf_log = 1});
}

static void job_read(void *arg) {
    (void)arg;
    char v[8] = "";
    online_core_setting_get(MKWMP_DEBUG_SETTING, v, sizeof v);
    plat_store(&g_debug, mkwmp_debug_setting_on(v));
    plat_store(&g_perf, perflog_state(NULL));
    plat_store(&g_read, 1);
    home_update();
    ui_invalidate();
}

static void job_write_debug(void *arg) {
    online_core_setting_set(MKWMP_DEBUG_SETTING, arg ? "1" : "0");
    home_update();
}

static void job_write_perf(void *arg) {
    if (!perflog_set(NULL, arg != NULL)) mkwmp_log("support: mkw.ini could not be changed: the performance log stays as it was");
    else mkwmp_log("support: performance log %s from the next start (mkw.ini)", arg ? "on" : "off");
    plat_store(&g_perf, perflog_state(NULL));
    ui_invalidate();
}

// ---- Found a Bug?
typedef struct {
    BugReportIn in;
    char pin[32], network[300], mod_dir[600], version[64], recomp[64];
} Prep;

static void report_thread(void *arg) {
    Prep *p = arg;
    if (p->in.in_game) log_flush();   // the session's lines so far, in mkwmp.log
    static BugReportOut out;
    bugreport_make(&p->in, NULL, &out);
    if (out.ok)
        mkwmp_log("support: bug report saved (%d files, %llu bytes%s)", out.files, (unsigned long long)out.bytes,
                  out.left_out ? ", some left out to stay under 25 MB" : "");
    else mkwmp_log("support: bug report not saved: %s", out.why);
    g_out = out;
    plat_store(&g_state, out.ok ? DONE : FAILED);
    if (out.url[0]) ui_open_url(out.url);   // the issue, as the launcher opened it
    ui_invalidate();
    free(p);
}

static void job_report(void *arg) {
    (void)arg;
    Prep *p = calloc(1, sizeof *p);
    if (!p) {
        snprintf(g_out.why, sizeof g_out.why, "out of memory");
        plat_store(&g_state, FAILED);
        ui_invalidate();
        return;
    }
    char play_on[16] = "", server[256] = "", v[8] = "";
    online_core_setting_get("pin", p->pin, sizeof p->pin);
    online_core_setting_get("play_on", play_on, sizeof play_on);
    online_core_setting_get("server", server, sizeof server);
    online_core_setting_get(MKWMP_DEBUG_SETTING, v, sizeof v);
    if (!strcmp(play_on, "nextendo")) snprintf(p->network, sizeof p->network, "Nextendo Network");
    else if (server[0]) snprintf(p->network, sizeof p->network, "MKWRecompMP server %s", server);
    snprintf(p->mod_dir, sizeof p->mod_dir, "%s", mkwmp_ui_mod_dir());
    snprintf(p->version, sizeof p->version, "%s", mkwmp_ui_version());
    snprintf(p->recomp, sizeof p->recomp, "%s", mkwmp_ui_port_version());
    p->in.mod_dir = p->mod_dir, p->in.mod_version = p->version, p->in.recomp_version = p->recomp;
    p->in.network = p->network;
    p->in.secrets[0] = p->pin;
    p->in.debug_mode = mkwmp_debug_setting_on(v);
    p->in.perf_log = perflog_state(NULL) == 1;
    p->in.in_game = mkwmp_ui_host() == MKW_UI_HOST_GAME;
    if (!plat_thread_start(report_thread, p)) {
        free(p);
        snprintf(g_out.why, sizeof g_out.why, "no thread to save the logs");
        plat_store(&g_state, FAILED);
        ui_invalidate();
    }
}

static void start_report(void) {
    if (plat_load(&g_state) == WORKING) return;
    plat_store(&g_state, WORKING);
    if (!online_core_post(job_report, NULL)) {
        snprintf(g_out.why, sizeof g_out.why, "the mod's worker is not running");
        plat_store(&g_state, FAILED);
    }
}

static void build(const MkwUiBuilder *b, void *user) {
    (void)user;
    if (!ui_builder_ok(b)) return;
    if (b->opened) online_core_post(job_read, NULL);
    char line[1400];
    MkwUiIcon file = ui_icon("file"), error = ui_icon("error");

    b->section(b, kSupport.found_bug);
    b->text(b, MKW_UI_TONE_DIM, kSupport.found_bug_caption);
    int state = plat_load(&g_state);
    if (state == WORKING) b->busy(b, kSupport.saving);
    else if (b->button(b, "sup.report", kSupport.found_bug, MKW_UI_BUTTON_PRIMARY)) start_report();
    if (state == DONE) {
        snprintf(line, sizeof line, "%s\n%s", g_out.on_desktop ? kSupport.step_zip_desktop : kSupport.step_zip, g_out.zip);
        b->card(b, "sup.ready", kSupport.ready, line, &file, MKW_UI_TONE_OK);
        if (b->button(b, "sup.issue", kSupport.open_issue, MKW_UI_BUTTON_NORMAL)) ui_open_url(g_out.url);
        if (b->button(b, "sup.folder", kSupport.open_folder, MKW_UI_BUTTON_NORMAL)) plat_show_file(g_out.zip);
    } else if (state == FAILED) {
        b->card(b, "sup.failed", kSupport.failed, g_out.why, &error, MKW_UI_TONE_ERROR);
        if (g_out.url[0] && b->button(b, "sup.issue", kSupport.open_issue, MKW_UI_BUTTON_NORMAL)) ui_open_url(g_out.url);
    }

    if (!plat_load(&g_read)) {
        b->busy(b, TR("about.reading", "Reading..."));
        return;
    }
    b->section(b, kSupport.debug);
    int debug = plat_load(&g_debug) != 0;
    if (b->row_toggle(b, "sup.debug", kSupport.debug, NULL, &debug)) {
        plat_store(&g_debug, debug != 0);
        online_core_post(job_write_debug, (void *)(uintptr_t)(debug != 0));
    }
    b->text(b, MKW_UI_TONE_DIM, kSupport.debug_caption);
    b->text(b, MKW_UI_TONE_DIM, kSupport.next_start);

    b->section(b, kSupport.perf);
    int perf = plat_load(&g_perf);
    if (perf < 0) b->disabled(b, 1);
    int on = perf == 1;
    if (b->row_toggle(b, "sup.perf", kSupport.perf, NULL, &on) && perf >= 0)
        online_core_post(job_write_perf, (void *)(uintptr_t)(on != 0));
    if (perf < 0) b->disabled(b, 0);
    b->text(b, MKW_UI_TONE_DIM, kSupport.perf_desc);
    b->text(b, MKW_UI_TONE_DIM, kSupport.next_start);
}

int mkwmp_page_support_register(int order) {
    mkwmp_support_runtime();
    plat_store(&g_read, 0);
    plat_store(&g_state, IDLE);
    g_home = 0;
    online_core_post(job_read, NULL);   // the start screen's card is right from the start
    return ui_nav((MkwUiNavItem){.page = "options", .id = "support", UI_LABEL(kSupportEn.title), .icon = ui_icon("file"),
                                 .order = order, .build = build});
}
#endif
