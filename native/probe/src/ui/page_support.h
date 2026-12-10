// Options > Support: the old launcher's Settings > Support, in the mod.
//   - Found a Bug?: the logs as a zip on the Desktop and the GitHub issue opened with the versions filled in
//     (online/bugreport.h), then where the zip is, "Open an Issue" again and "Show in Folder";
//   - Debug Mode: the mod's detailed trace (MKWMP_TRACE_EDGES=1) from the next game start, stored in the mod's
//     settings as debug_mode; while it is on the start screen's home has a card that says so;
//   - Performance log: mkw-recomp's frame-time trace and slow-frame dumps from the next game start (mkw.ini lines,
//     online/bugreport.h perflog_*), which Found a Bug? puts into the zip.
// Not on a console (the built-in target): no Desktop to save to, no browser to drag a file into.
#ifndef MKWMP_UI_PAGE_SUPPORT_H
#define MKWMP_UI_PAGE_SUPPORT_H

#define MKWMP_DEBUG_SETTING "debug_mode"

// Names mkw-recomp's logs and settings file to online/bugreport.h: before any report or perflog_* call.
void mkwmp_support_runtime(void);

// Registers the entry options/support at order. 1 done (also when nothing is registered on a console).
int mkwmp_page_support_register(int order);
// 1 when the value of the setting turns Debug Mode on ("1").
int mkwmp_debug_setting_on(const char *value);

#endif
