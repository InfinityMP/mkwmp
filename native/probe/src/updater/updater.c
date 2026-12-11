// mkwmp-updater: the MKWMP mod's own updater (docs/native-ui/PHASE3-MOD-ONLINE.md, section 4.11, decision D2). It
// ships inside the mod's folder and runs OUTSIDE the game: the mod (online/update.c) found a newer release, the
// player chose Update, the mod started this program and the game closed.
//
//   mkwmp-updater --version X.Y.Z [--tag TAG] [--source DIR|https://...] [--mod-dir DIR] [--game-dir DIR]
//                 [--wait-pid PID] [--wait-seconds N] [--keep-runtime] [--restart] [--live] [--quiet]
//   mkwmp-updater --rollback [--mod-dir DIR] [--game-dir DIR] [--wait-seconds N] [--restart] [--quiet]
//   mkwmp-updater --relaunch --wait-pid PID [--mod-dir DIR] [--game-dir DIR] [--wait-seconds N] [--quiet]
//                 (starts the game once PID is gone, changes nothing; PID still there after N seconds: starts nothing)
//   mkwmp-updater --verify-sums SHA256SUMS SHA256SUMS.sig X.Y.Z        (checks a signed list, changes nothing)
//
// The mod's folder is this program's own unless --mod-dir says so; the game's folder is two above it (<game>/mods/
// <mod>), so a portable install is updated where it stands. Everything this program writes besides the install's own
// files is in <game>/.mkwmp-update/ (the same volume: every swap is a rename).
//
// What it does, in this order, and what it never does:
//   1. gets SHA256SUMS, SHA256SUMS.sig and mkwmp-mod-<version>.zip of the release (from GitHub, or from a folder
//      that already holds them) into .mkwmp-update/stage/;
//   2. VERIFIES before anything else is touched: the Ed25519 signature of SHA256SUMS by the release key built into
//      this program (no option, variable or file replaces the key), that the list is for exactly <version>, the
//      zip's SHA-256 against the list, then the zip itself (safe names, CRC of every file, mod.json's version);
//   3. reads runtime.pin from the verified zip: the mkw-recomp build this mod version needs. When the installed
//      mkw executable is not that build's, the pinned zip is fetched, its SHA-256 and its executable's checked
//      against the pin, and the game code id checked (tools/recomp/check_release.py, check 10): the id in the
//      install's mkwgame.id must be one the new executable accepts, or the update is refused: it never makes the
//      game compile again. Only files that differ are taken, never setup/, never anything made from the player's
//      game, never settings, saves, mods or logs;
//   4. waits until the game is gone: --wait-pid, then no process running <game>/mkw(.exe). It never swaps a file
//      while the game runs; after --wait-seconds it gives up with nothing changed. With --live (the mod's Update from
//      mkw-recomp's start screen, which cannot end its own process) an update of the mod's own files alone does not
//      wait: a file the running process holds is renamed away (Windows lets a loaded library be renamed, never
//      deleted), the new one takes its name, and the next process (the next Play: a new one) loads it. An update that
//      also replaces the runtime still waits;
//   5. swaps file by file: the old file is moved into .mkwmp-update/backup/, the new one moved in, each step
//      written to backup/manifest.txt first. Any failure puts every file back (so does the next start after a
//      crash in the middle). The backup of the last update is kept: --rollback puts it back;
//   6. with --restart, starts the game again, whether or not the update went in.
// The outcome is also written to .mkwmp-update/result.txt ("code=N", "version=X.Y.Z", "message=..."), which the mod
// reads after a --live start (it shows no window then: --quiet).
// Exit: 0 updated (or nothing to do), 1 bad arguments, 2 the release did not verify, 3 the game is still running,
// 4 the swap failed and everything was put back, 5 it failed and could NOT all be put back, 6 anything else
// (download, disk, another updater running). The log is .mkwmp-update/updater.log.
//
// Windows: this file is the shipped mkwmp-updater.exe (native/probe/build_plugin.py). Linux ships
// mkwmp-updater.sh, the same steps as a shell script; this file also builds there for the tests (no download).
#ifndef _WIN32
#define _FILE_OFFSET_BITS 64
#define _DEFAULT_SOURCE
#endif
#include "upd_crypto.h"
#include "upd_semver.h"
#include "upd_zip.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <cpuid.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winhttp.h>
#define RUNTIME_EXE "mkw.exe"
#define PLATFORM "windows-x64"
#else
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#define RUNTIME_EXE "mkw"
#define PLATFORM "linux-x64"
#endif

// The public release keys ("kid:base64url"), as launcher/src/Mkwmp.Update/ReleaseSums.cs. The private half never
// leaves the release machine. A test build adds the tests' own key; a shipped build has no way to add one.
static const char *const kKeys[] = {
    "release1:Zuvb-AuF9DcXEzXRSu49EFrb2ilCQnJl1e4ApQJI9Dw",
#ifdef UPDATER_TEST_KEY
    UPDATER_TEST_KEY,
#endif
};
enum { N_KEYS = sizeof kKeys / sizeof kKeys[0] };

#define RELEASES "https://github.com/InfinityMP/MKWRecompMP/releases/download"
#define WORK_DIR ".mkwmp-update"
enum { PATH_CAP = 1024, MAX_DOWNLOAD_MB = 2048 };
enum { EXIT_OK, EXIT_USAGE, EXIT_VERIFY, EXIT_RUNNING, EXIT_ROLLED_BACK, EXIT_INCOMPLETE, EXIT_OTHER };

// Top-level names of the game's folder an update never touches (launcher/src/Mkwmp.Core/Targets/MkwRecomp/
// RecompRuntime.cs Preserved, plus setup: the bundled toolchain stays as the game was built with it). One '*'
// stands for any run of characters; compared without case.
static const char *const kPreserved[] = {
    "setup", "setup-state.json", "setup.lock", "setup-work", "mkw.ini", "profile", "mods", "mod-settings", "logs",
    "mkwgame.dll", "mkwgame.dll.pdb", "mkwgame.id", "libmkwgame.so", "mkwgame.so", "exefs", "romfs", "sm86", "spirv",
    "spirv-*", "pipeline-*.bin", "seq_nodes-*.tsv", "mkwmp.toml", WORK_DIR,
};

typedef char Path[PATH_CAP];
static struct {
    Path mod, game, work, source;
    char version[UPD_SEMVER_TEXT], tag[64];
    unsigned long wait_pid;
    int wait_seconds, keep_runtime, restart, quiet, rollback, live, relaunch;
    FILE *log;
} C;

static void ui_status(const char *text);
static void ui_pump(void);

// ---- the log
static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf_(const char *fmt, ...) {
    char line[1600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    time_t now = time(NULL);
    struct tm *t = gmtime(&now);
    char stamp[32] = "";
    if (t) strftime(stamp, sizeof stamp, "%Y-%m-%dT%H:%M:%SZ", t);
    if (C.log) fprintf(C.log, "%s %s\n", stamp, line), fflush(C.log);
    fprintf(stderr, "mkwmp-updater: %s\n", line);
}

static int join(char *out, const char *a, const char *b) {
    size_t n = strlen(a);
    int sep = n && a[n - 1] != '/' && a[n - 1] != '\\';
    return snprintf(out, PATH_CAP, "%s%s%s", a, sep ? "/" : "", b) < PATH_CAP;
}

// ---- the system
#ifdef _WIN32
static wchar_t *wide(const char *utf8, wchar_t *buf) {
    if (!MultiByteToWideChar(CP_UTF8, 0, utf8, -1, buf, PATH_CAP)) buf[0] = 0;
    for (wchar_t *p = buf; *p; p++)
        if (*p == L'/') *p = L'\\';
    return buf;
}
static FILE *x_fopen(const char *path, const char *mode) {
    wchar_t w[PATH_CAP], m[8];
    MultiByteToWideChar(CP_UTF8, 0, mode, -1, m, 8);
    return _wfopen(wide(path, w), m);
}
static int x_kind(const char *path) {   // 0 none, 1 file, 2 folder
    wchar_t w[PATH_CAP];
    DWORD a = GetFileAttributesW(wide(path, w));
    return a == INVALID_FILE_ATTRIBUTES ? 0 : a & FILE_ATTRIBUTE_DIRECTORY ? 2 : 1;
}
static int x_mkdir(const char *path) {
    wchar_t w[PATH_CAP];
    return CreateDirectoryW(wide(path, w), NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}
static int x_rename(const char *from, const char *to) {   // never over an existing file
    wchar_t a[PATH_CAP], b[PATH_CAP];
    return MoveFileExW(wide(from, a), wide(to, b), 0) != 0;
}
static int x_remove(const char *path) {
    wchar_t w[PATH_CAP];
    wide(path, w);
    SetFileAttributesW(w, FILE_ATTRIBUTE_NORMAL);
    return DeleteFileW(w) || GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND;
}
static void x_rmdir(const char *path) {
    wchar_t w[PATH_CAP];
    RemoveDirectoryW(wide(path, w));
}
typedef void (*ListFn)(const char *rel, int is_dir, void *arg);
// Every file and folder under root/rel, a folder after what it holds.
static void x_list(const char *root, const char *rel, ListFn fn, void *arg) {
    Path dir, pattern, child;
    wchar_t w[PATH_CAP];
    if (!join(dir, root, rel) || !join(pattern, dir, "*")) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wide(pattern, w), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        char name[PATH_CAP];
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (!WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof name, NULL, NULL)) continue;
        if (rel[0] ? !join(child, rel, name) : snprintf(child, PATH_CAP, "%s", name) >= PATH_CAP) continue;
        int is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
        if (is_dir) x_list(root, child, fn, arg);
        fn(child, is_dir, arg);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
static unsigned long x_pid(void) { return GetCurrentProcessId(); }
static int x_pid_alive(unsigned long pid) {
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;   // there, but not ours to ask
    int alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
    CloseHandle(h);
    return alive;
}
// A process runs the executable at exe. One whose path cannot be asked but has its name counts: never swap under
// a running game.
static int x_game_running(const char *exe) {
    wchar_t w[PATH_CAP], want[PATH_CAP], image[PATH_CAP];
    if (!GetFullPathNameW(wide(exe, w), PATH_CAP, want, NULL)) return 0;
    if (GetLongPathNameW(want, w, PATH_CAP) - 1 < PATH_CAP - 1) wcscpy(want, w);   // "PROGRA~1" and its long name are one file
    const wchar_t *base = wcsrchr(want, L'\\');
    base = base ? base + 1 : want;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe = {.dwSize = sizeof pe};
    int running = 0;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !running; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, base) || pe.th32ProcessID == GetCurrentProcessId()) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        DWORD n = PATH_CAP;
        if (!h) running = GetLastError() == ERROR_ACCESS_DENIED;
        else if (!QueryFullProcessImageNameW(h, 0, image, &n)) running = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
        else {
            if (GetLongPathNameW(image, w, PATH_CAP) - 1 < PATH_CAP - 1) wcscpy(image, w);
            running = !_wcsicmp(image, want);
        }
        if (h) CloseHandle(h);
    }
    CloseHandle(snap);
    return running;
}
static void x_sleep(int ms) { Sleep((DWORD)ms); }
static int x_spawn(const char *exe, const char *cwd) {
    wchar_t we[PATH_CAP], wd[PATH_CAP], line[PATH_CAP + 4];
    wide(exe, we), wide(cwd, wd);
    _snwprintf(line, PATH_CAP + 4, L"\"%ls\"", we);
    STARTUPINFOW si = {.cb = sizeof si};
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(we, line, NULL, NULL, FALSE, CREATE_NEW_PROCESS_GROUP, NULL, wd, &si, &pi)) return 0;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}
static int x_self_dir(char *out) {
    wchar_t w[PATH_CAP];
    DWORD n = GetModuleFileNameW(NULL, w, PATH_CAP);
    if (!n || n >= PATH_CAP) return 0;
    wchar_t *slash = wcsrchr(w, L'\\');
    if (!slash) return 0;
    *slash = 0;
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, PATH_CAP, NULL, NULL) != 0;
}
static int x_lock(const char *path) {   // 1 when this process made the file
    wchar_t w[PATH_CAP];
    HANDLE h = CreateFileW(wide(path, w), GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    char text[32];
    DWORD done, n = (DWORD)snprintf(text, sizeof text, "%lu\n", x_pid());
    WriteFile(h, text, n, &done, NULL);
    CloseHandle(h);
    return 1;
}
static void x_mode(const char *path, uint32_t mode) { (void)path, (void)mode; }

static void ui_progress(uint64_t got, uint64_t total);
// url (https only) into dest, through dest.part. 1 on success.
static int x_download(const char *url, const char *dest, uint64_t max, char *why, size_t cap) {
    wchar_t wurl[2048], host[256], path[1800];
    Path part;
    URL_COMPONENTS u = {.dwStructSize = sizeof u, .lpszHostName = host, .dwHostNameLength = 256, .lpszUrlPath = path, .dwUrlPathLength = 1800};
    if (!MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 2048) || !WinHttpCrackUrl(wurl, 0, 0, &u) || u.nScheme != INTERNET_SCHEME_HTTPS)
        return snprintf(why, cap, "not an https address: %s", url), 0;
    if (snprintf(part, PATH_CAP, "%s.part", dest) >= PATH_CAP) return snprintf(why, cap, "path too long"), 0;
    HINTERNET s = WinHttpOpen(L"mkwmp-updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(L"mkwmp-updater", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET c = NULL, r = NULL;
    FILE *f = NULL;
    int ok = 0;
    snprintf(why, cap, "no connection (error %lu)", GetLastError());
    if (!s) goto out;
    WinHttpSetTimeouts(s, 30000, 30000, 30000, 60000);
    c = WinHttpConnect(s, host, u.nPort, 0);
    r = c ? WinHttpOpenRequest(c, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : NULL;
    if (!r || !WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(r, NULL)) {
        snprintf(why, cap, "no answer from %ls (error %lu)", host, GetLastError());
        goto out;
    }
    DWORD status = 0, size = sizeof status, length = 0;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        snprintf(why, cap, "HTTP %lu for %s", status, url);
        goto out;
    }
    size = sizeof length;
    if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &length, &size, WINHTTP_NO_HEADER_INDEX))
        length = 0;
    if (!(f = x_fopen(part, "wb"))) {
        snprintf(why, cap, "cannot write %s", part);
        goto out;
    }
    static uint8_t buf[1 << 16];
    uint64_t got = 0;
    for (;;) {
        DWORD n = 0;
        if (!WinHttpReadData(r, buf, sizeof buf, &n)) {
            snprintf(why, cap, "the download stopped (error %lu)", GetLastError());
            goto out;
        }
        if (!n) break;
        got += n;
        if (got > max || fwrite(buf, 1, n, f) != n) {
            snprintf(why, cap, "%s", got > max ? "the download is larger than it may be" : "the disk is full");
            goto out;
        }
        ui_progress(got, length);
    }
    if (length && got != length) {
        snprintf(why, cap, "the connection closed early");
        goto out;
    }
    ok = 1;
out:
    if (f) fclose(f);
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    if (ok) {
        x_remove(dest);
        ok = x_rename(part, dest);
        if (!ok) snprintf(why, cap, "cannot write %s", dest);
    }
    return ok;
}

// A small window that says what is going on: the game is closed and nothing else would show for the minutes a
// large download takes.
static HWND g_window, g_label;
static char g_status[300];
static void ui_pump(void) {
    MSG m;
    while (g_window && PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}
static void ui_show(const char *text) {
    wchar_t w[400];
    if (!g_label || !MultiByteToWideChar(CP_UTF8, 0, text, -1, w, 400)) return;
    SetWindowTextW(g_label, w);
    ui_pump();
}
static void ui_status(const char *text) {
    snprintf(g_status, sizeof g_status, "%s", text);
    ui_show(text);
}
static void ui_progress(uint64_t got, uint64_t total) {
    static DWORD last;
    DWORD now = GetTickCount();
    if (now - last < 200) return;
    last = now;
    char line[400];
    if (total) snprintf(line, sizeof line, "%s  %u of %u MB", g_status, (unsigned)(got >> 20), (unsigned)(total >> 20));
    else snprintf(line, sizeof line, "%s  %u MB", g_status, (unsigned)(got >> 20));
    ui_show(line);
}
static void ui_open(void) {
    if (C.quiet) return;
    WNDCLASSW wc = {.lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"MkwmpUpdater",
                    .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1), .hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW)};
    RegisterClassW(&wc);
    int w = 520, h = 130;
    g_window = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"MKWRecompMP update", WS_POPUP | WS_CAPTION | WS_VISIBLE,
                               (GetSystemMetrics(SM_CXSCREEN) - w) / 2, (GetSystemMetrics(SM_CYSCREEN) - h) / 2, w, h, NULL, NULL, wc.hInstance, NULL);
    if (!g_window) return;
    g_label = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 16, 20, w - 40, h - 70, g_window, NULL, wc.hInstance, NULL);
    if (g_label) SendMessageW(g_label, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    ui_pump();
}
static void ui_close(const char *problem) {
    if (g_window) DestroyWindow(g_window);
    g_window = g_label = NULL;
    wchar_t w[1200];
    if (problem && !C.quiet && MultiByteToWideChar(CP_UTF8, 0, problem, -1, w, 1200))
        MessageBoxW(NULL, w, L"MKWRecompMP update", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
}
#else
static FILE *x_fopen(const char *path, const char *mode) { return fopen(path, mode); }
static int x_kind(const char *path) {
    struct stat st;
    return lstat(path, &st) ? 0 : S_ISDIR(st.st_mode) ? 2 : 1;
}
static int x_mkdir(const char *path) { return !mkdir(path, 0755) || errno == EEXIST; }
static int x_rename(const char *from, const char *to) { return !x_kind(to) && !rename(from, to); }
static int x_remove(const char *path) { return !unlink(path) || errno == ENOENT; }
static void x_rmdir(const char *path) { rmdir(path); }
typedef void (*ListFn)(const char *rel, int is_dir, void *arg);
static void x_list(const char *root, const char *rel, ListFn fn, void *arg) {
    Path dir, child, full;
    if (!join(dir, root, rel)) return;
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (rel[0] ? !join(child, rel, e->d_name) : snprintf(child, PATH_CAP, "%s", e->d_name) >= PATH_CAP) continue;
        if (!join(full, root, child)) continue;
        int is_dir = x_kind(full) == 2;
        if (is_dir) x_list(root, child, fn, arg);
        fn(child, is_dir, arg);
    }
    closedir(d);
}
static unsigned long x_pid(void) { return (unsigned long)getpid(); }
static int x_pid_alive(unsigned long pid) { return !kill((pid_t)pid, 0) || errno == EPERM; }
static int x_game_running(const char *exe) {
    Path want, link, image;
    if (!realpath(exe, want)) return 0;
    DIR *d = opendir("/proc");
    if (!d) return 0;
    int running = 0;
    for (struct dirent *e; !running && (e = readdir(d));) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9' || strtoul(e->d_name, NULL, 10) == x_pid()) continue;
        snprintf(link, PATH_CAP, "/proc/%.32s/exe", e->d_name);
        ssize_t n = readlink(link, image, PATH_CAP - 1);
        if (n <= 0) continue;
        image[n] = 0;
        running = !strcmp(image, want);
    }
    closedir(d);
    return running;
}
static void x_sleep(int ms) { usleep((useconds_t)ms * 1000); }
static int x_spawn(const char *exe, const char *cwd) {
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            if (!chdir(cwd)) execl(exe, exe, (char *)NULL);
        }
        _exit(0);
    }
    return 1;
}
static int x_self_dir(char *out) {
    ssize_t n = readlink("/proc/self/exe", out, PATH_CAP - 1);
    if (n <= 0) return 0;
    out[n] = 0;
    char *slash = strrchr(out, '/');
    if (!slash) return 0;
    *slash = 0;
    return 1;
}
static int x_lock(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return 0;
    char text[32];
    int n = snprintf(text, sizeof text, "%lu\n", x_pid());
    if (write(fd, text, (size_t)n) != n) n = 0;
    close(fd);
    return 1;
}
static void x_mode(const char *path, uint32_t mode) {
    if (mode & 0777) chmod(path, mode & 0777);
}
static int x_download(const char *url, const char *dest, uint64_t max, char *why, size_t cap) {
    (void)dest, (void)max;
    return snprintf(why, cap, "this build installs from a folder only (--source), not from %s", url), 0;
}
static void ui_pump(void) {}
static void ui_status(const char *text) { (void)text; }
static void ui_open(void) {}
static void ui_close(const char *problem) { (void)problem; }
#endif

// The processor (and the system) run x86-64-v3 code: AVX2, FMA and BMI2, the checks mkw's main build makes. Without
// them the release's "noavx2" build is the one to install.
static int x_cpu_v3(void) {
    unsigned a, b, c, d;
    if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & (1u << 12)) || !(c & (1u << 27)) || !(c & (1u << 28))) return 0;   // FMA, OSXSAVE, AVX
    unsigned lo, hi;
    __asm__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    if ((lo & 6) != 6) return 0;   // the system keeps the wide registers
    if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return 0;
    return (b & (1u << 5)) && (b & (1u << 8));   // AVX2, BMI2
}

static int x_mkdirs(const char *dir) {   // dir and its missing parents
    Path p;
    if (snprintf(p, PATH_CAP, "%s", dir) >= PATH_CAP) return 0;
    for (char *s = p + 1; *s; s++) {
        if (*s != '/' && *s != '\\') continue;
        if (s[-1] == ':') continue;   // "C:\"
        char c = *s;
        *s = 0;
        x_mkdir(p);
        *s = c;
    }
    x_mkdir(p);
    return x_kind(p) == 2;
}

static int x_mkdirs_for(const char *file) {
    Path p;
    snprintf(p, PATH_CAP, "%s", file);
    char *a = strrchr(p, '/'), *b = strrchr(p, '\\');
    if (b > a) a = b;
    if (!a) return 1;
    *a = 0;
    return x_mkdirs(p);
}

static void rm_one(const char *rel, int is_dir, void *arg) {
    Path p;
    if (!join(p, arg, rel)) return;
    if (is_dir) x_rmdir(p);
    else x_remove(p);
}
static void x_rmtree(const char *dir) {
    if (x_kind(dir) != 2) return;
    Path root;
    snprintf(root, PATH_CAP, "%s", dir);
    x_list(root, "", rm_one, root);
    x_rmdir(dir);
}

// The whole file, malloc'd with a NUL after it; NULL when it is not there or longer than max.
static uint8_t *x_read(const char *path, size_t *n, size_t max) {
    FILE *f = x_fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *data = NULL;
    size_t cap = 0, len = 0;
    for (;;) {
        if (len == cap) {
            cap = cap ? cap * 2 : 1 << 16;
            uint8_t *bigger = realloc(data, cap + 1);
            if (!bigger) break;
            data = bigger;
        }
        size_t got = fread(data + len, 1, cap - len, f);
        len += got;
        if (len > max) break;
        if (got == 0) {
            fclose(f);
            data[len] = 0;
            *n = len;
            return data;
        }
    }
    fclose(f);
    free(data);
    return NULL;
}

static int x_write(const char *path, const void *data, size_t n) {
    if (!x_mkdirs_for(path)) return 0;
    FILE *f = x_fopen(path, "wb");
    if (!f) return 0;
    int ok = fwrite(data, 1, n, f) == n;
    return !fclose(f) && ok;
}

static int x_copy(const char *from, const char *to) {
    FILE *in = x_fopen(from, "rb");
    if (!in || !x_mkdirs_for(to)) return in ? fclose(in), 0 : 0;
    FILE *out = x_fopen(to, "wb");
    static uint8_t buf[1 << 16];
    int ok = out != NULL;
    for (size_t n; ok && (n = fread(buf, 1, sizeof buf, in));) ok = fwrite(buf, 1, n, out) == n;
    ok = ok && !ferror(in);
    fclose(in);
    if (out && fclose(out)) ok = 0;
    return ok;
}

static int x_sha256(const char *path, char hex[65]) {
    FILE *f = x_fopen(path, "rb");
    if (!f) return 0;
    static uint8_t buf[1 << 16];
    UpdSha256 s;
    upd_sha256_init(&s);
    for (size_t n; (n = fread(buf, 1, sizeof buf, f));) {
        upd_sha256_update(&s, buf, n);
        ui_pump();
    }
    int ok = !ferror(f);
    fclose(f);
    uint8_t digest[32];
    upd_sha256_final(&s, digest);
    upd_hex(digest, 32, hex);
    return ok;
}

// ---- small readers
static int charset_ok(const char *s, const char *extra) {
    if (!s[0]) return 0;
    for (; *s; s++)
        if (!((*s >= '0' && *s <= '9') || (*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || strchr(extra, *s))) return 0;
    return 1;
}

static int hex_ok(const char *s, size_t n) {
    if (strlen(s) != n) return 0;
    for (; *s; s++)
        if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f'))) return 0;
    return 1;
}

// "version": "..." of a mod.json (the mod's own file: one flat object).
static int mod_json_version(const char *text, char *out, size_t cap) {
    const char *p = strstr(text, "\"version\"");
    if (!p || !(p = strchr(p + 9, ':')) || !(p = strchr(p, '"'))) return 0;
    const char *end = strchr(++p, '"');
    if (!end || (size_t)(end - p) >= cap) return 0;
    memcpy(out, p, (size_t)(end - p));
    out[end - p] = 0;
    return 1;
}

// key=value of runtime.pin (one per line; '#' starts a comment line).
static int pin_get(const char *text, const char *key, char *out, size_t cap) {
    size_t kn = strlen(key);
    for (const char *p = text; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
        if (strncmp(p, key, kn) || p[kn] != '=') continue;
        const char *v = p + kn + 1;
        size_t n = strcspn(v, "\r\n");
        while (n && (v[n - 1] == ' ' || v[n - 1] == '\t')) n--;
        if (n >= cap) return 0;
        memcpy(out, v, n);
        out[n] = 0;
        return 1;
    }
    return 0;
}

static int wild(const char *pattern, const char *name) {   // one '*', without case
    const char *star = strchr(pattern, '*');
    size_t n = strlen(name);
#ifdef _WIN32
#define ncase _strnicmp
#else
#define ncase strncasecmp
#endif
    if (!star) return strlen(pattern) == n && !ncase(pattern, name, n);
    size_t head = (size_t)(star - pattern), tail = strlen(star + 1);
    return n >= head + tail && !ncase(pattern, name, head) && !ncase(star + 1, name + n - tail, tail);
}

static int preserved(const char *rel) {
    char top[256];
    size_t n = strcspn(rel, "/");
    if (n >= sizeof top) return 1;
    memcpy(top, rel, n);
    top[n] = 0;
    for (size_t i = 0; i < sizeof kPreserved / sizeof kPreserved[0]; i++)
        if (wild(kPreserved[i], top)) return 1;
    return 0;
}

// 1 when id (16 lowercase hex) is in exe as a whole NUL-terminated string after a NUL: a game code id the runtime
// accepts (RT_GAME_ID as tools/recomp/check_release.py game_id_candidates finds it).
static int exe_accepts_game_id(const uint8_t *exe, size_t n, const char *id) {
    if (n < 18) return 0;
    for (size_t i = 1; i + 17 <= n; i++)
        if (exe[i] == (uint8_t)id[0] && exe[i - 1] == 0 && exe[i + 16] == 0 && !memcmp(exe + i, id, 16)) return 1;
    return 0;
}

// ---- the plan: what the swap will do, and what it did
typedef struct {
    char op;      // 'R' replaced (the old file is in the backup), 'A' added (there was none), 'D' taken away (in the backup)
    char root;    // 'm' the mod's folder, 'g' the game's
    char *rel;
} Step;
static Step *g_steps;
static int g_nsteps, g_cap;

static int step_add(char op, char root, const char *rel) {
    if (g_nsteps == g_cap) {
        int cap = g_cap ? g_cap * 2 : 256;
        Step *bigger = realloc(g_steps, (size_t)cap * sizeof *bigger);
        if (!bigger) return 0;
        g_steps = bigger, g_cap = cap;
    }
    char *copy = malloc(strlen(rel) + 1);
    if (!copy) return 0;
    strcpy(copy, rel);
    g_steps[g_nsteps++] = (Step){op, root, copy};
    return 1;
}

static int step_paths(const Step *s, char *dest, char *fresh, char *backup) {
    Path sub;
    snprintf(sub, PATH_CAP, "new/%c/%s", s->root, s->rel);
    int ok = join(dest, s->root == 'm' ? C.mod : C.game, s->rel) && join(fresh, C.work, sub);
    snprintf(sub, PATH_CAP, "backup/%c/%s", s->root, s->rel);
    return ok && join(backup, C.work, sub);
}

// A file of the new version for root/rel: nothing when the install has the same bytes, else written under new/ and
// planned. 0 on an error (why).
static int plan_file(char root, const char *rel, const uint8_t *data, size_t n, uint32_t mode, char *why, size_t cap) {
    Step s = {0, root, (char *)(uintptr_t)rel};
    Path dest, fresh, backup;
    if (!step_paths(&s, dest, fresh, backup)) return snprintf(why, cap, "path too long: %s", rel), 0;
    int kind = x_kind(dest);
    if (kind == 2) return snprintf(why, cap, "%s is a folder in the install", rel), 0;
    if (kind == 1) {
        size_t have_n = 0;
        uint8_t *have = x_read(dest, &have_n, n);
        int same = have && have_n == n && !memcmp(have, data, n);
        free(have);
        if (same) return 1;
    }
    if (!x_write(fresh, data, n)) return snprintf(why, cap, "cannot write %s", fresh), 0;
    x_mode(fresh, mode);
    if (!step_add(kind ? 'R' : 'A', root, rel)) return snprintf(why, cap, "out of memory"), 0;
    return 1;
}

// Undoes the first n steps, last first. A step that was written down but not (or half) done is undone as far as it
// went. Returns how many files could not be put back.
static int roll_back(int n) {
    int failed = 0;
    for (int i = n - 1; i >= 0; i--) {
        const Step *s = &g_steps[i];
        Path dest, fresh, backup;
        if (!step_paths(s, dest, fresh, backup)) continue;
        if (s->op == 'A') {
            if (x_kind(dest) == 1 && !x_remove(dest)) failed++, logf_("rollback: cannot remove %s", dest);
            continue;
        }
        if (x_kind(backup) != 1) continue;   // the old file never left
        if ((x_kind(dest) && !x_remove(dest)) || !x_rename(backup, dest)) failed++, logf_("rollback: cannot put back %s", dest);
    }
    return failed;
}

static int manifest_path(char *out) { return join(out, C.work, "backup/manifest.txt"); }

// The steps of a manifest into the plan. 1 when it ends with "done" (a finished update's backup), 0 when the swap
// it describes was cut short, -1 when there is none.
static int manifest_load(void) {
    Path path;
    size_t n = 0;
    manifest_path(path);
    char *text = (char *)x_read(path, &n, 64 << 20);
    if (!text) return -1;
    int done = 0;
    for (char *line = text, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        size_t len = strlen(line);
        if (len && line[len - 1] == '\r') line[--len] = 0;
        if (!strcmp(line, "done")) done = 1;
        else if (len > 4 && strchr("RAD", line[0]) && line[1] == ' ' && (line[2] == 'm' || line[2] == 'g') && line[3] == ' ' &&
                 upd_zip_name_ok(line + 4))
            step_add(line[0], line[2], line + 4);
    }
    free(text);
    return done;
}

static void manifest_retire(const char *suffix) {
    Path path, to;
    manifest_path(path);
    snprintf(to, PATH_CAP, "%s.%s", path, suffix);
    x_remove(to);
    x_rename(path, to);
}

// Moves the old files out and the new ones in. EXIT_OK, or after putting everything back EXIT_ROLLED_BACK, or
// EXIT_INCOMPLETE.
static int swap(const char *from_version) {
    Path path, dest, fresh, backup;
    manifest_path(path);
    if (!x_mkdirs_for(path)) return logf_("cannot write %s", path), EXIT_ROLLED_BACK;
    FILE *m = x_fopen(path, "wb");
    if (!m) return logf_("cannot write %s", path), EXIT_ROLLED_BACK;
    fprintf(m, "mkwmp-update 1\nfrom %s\nto %s\n", from_version, C.version);
    long fail_at = -1;
#ifdef UPDATER_TEST_KEY
    if (getenv("MKWMP_UPDATER_FAIL_AT")) fail_at = strtol(getenv("MKWMP_UPDATER_FAIL_AT"), NULL, 10);   // tests: the disk "fails" at a step
#endif
    int i = 0, ok = 1;
    for (; i < g_nsteps && ok; i++) {
        const Step *s = &g_steps[i];
        ok = step_paths(s, dest, fresh, backup);
        fprintf(m, "%c %c %s\n", s->op, s->root, s->rel);   // written down before it is done
        if (fflush(m)) ok = 0;
        if (ok && i == fail_at) ok = 0, logf_("test: step %d fails", i);
        if (ok && s->op != 'A') ok = x_mkdirs_for(backup) && x_rename(dest, backup);
        if (ok && s->op != 'D') ok = x_mkdirs_for(dest) && x_rename(fresh, dest);
        if (!ok) logf_("swap: step %d failed at %s", i, dest);
        ui_pump();
    }
    if (ok) {
        fprintf(m, "done\n");
        ok = !fclose(m);
        if (ok) return EXIT_OK;
        logf_("swap: the manifest could not be finished");
    } else {
        fclose(m);
    }
    int failed = roll_back(i);
    if (failed) return logf_("ROLLBACK INCOMPLETE: %d files could not be put back; they are in %s/backup", failed, C.work), EXIT_INCOMPLETE;
    manifest_retire("failed");
    logf_("everything was put back: the install is as it was");
    return EXIT_ROLLED_BACK;
}

// Waits for the game to be gone. 1 when it is.
static int wait_for_game(void) {
    Path exe;
    join(exe, C.game, RUNTIME_EXE);
    time_t until = time(NULL) + C.wait_seconds;
    int said = 0;
    for (;;) {
        int pid_alive = C.wait_pid && x_pid_alive(C.wait_pid);
        if (!pid_alive && !x_game_running(exe)) {
            if (said) x_sleep(500);   // the files of a process that just ended are let go a moment later
            return 1;
        }
        if (!said) logf_("waiting for the game to close"), ui_status("Close the game to finish the update."), said = 1;
        if (time(NULL) >= until) return 0;
        for (int i = 0; i < 5; i++) x_sleep(50), ui_pump();
    }
}

// name of the release into stage/: copied from the source folder, or downloaded from base/name.
static int fetch(const char *base, const char *name, const char *stage, uint64_t max, char *why, size_t cap) {
    Path from, to;
    char url[1500];
    if (!join(to, stage, name)) return snprintf(why, cap, "path too long"), 0;
    if (!strncmp(base, "https://", 8)) {
        snprintf(url, sizeof url, "%s/%s", base, name);
        logf_("downloading %s", url);
        return x_download(url, to, max, why, cap);
    }
    if (!join(from, base, name) || x_kind(from) != 1) return snprintf(why, cap, "%s is not in %s", name, base), 0;
    if (!x_copy(from, to)) return snprintf(why, cap, "cannot copy %s", name), 0;
    return 1;
}

static Path g_lock_path;
static void unlock(void) {
    if (g_lock_path[0]) x_remove(g_lock_path);
    g_lock_path[0] = 0;
}

// One updater at a time: the lock names its process; one left by an updater that is gone is taken over.
static int lock(void) {
    Path path;
    join(path, C.work, "lock");
    if (!x_lock(path)) {
        size_t n = 0;
        char *text = (char *)x_read(path, &n, 64);
        unsigned long pid = text ? strtoul(text, NULL, 10) : 0;
        free(text);
        if (pid && pid != x_pid() && x_pid_alive(pid)) return 0;
        x_remove(path);
        if (!x_lock(path)) return 0;
    }
    snprintf(g_lock_path, PATH_CAP, "%s", path);
    return 1;
}

static void stale_one(const char *rel, int is_dir, void *arg) {
    const UpdZip *zip = arg;
    char name[PATH_CAP], in_mod[PATH_CAP];
    if (is_dir || snprintf(in_mod, PATH_CAP, "plugin/%s", rel) >= PATH_CAP || snprintf(name, PATH_CAP, "mkwmp/%s", in_mod) >= PATH_CAP) return;
    if (!upd_zip_find(zip, name)) step_add('D', 'm', in_mod);
}

// What the mod reads after it started this program with --live (update.c): the exit code, the version, the problem.
// In <game>/.mkwmp-update/result.txt; before that folder exists (no game beside the mod, a game folder this user
// cannot write), in the mod's own folder as RESULT_FALLBACK, which the mod reads too.
#define RESULT_FALLBACK "updater-result.txt"
static void write_result(int code, const char *problem) {
    Path path;
    if (!(C.work[0] ? join(path, C.work, "result.txt") : C.mod[0] && join(path, C.mod, RESULT_FALLBACK))) return;
    FILE *f = x_fopen(path, "wb");
    if (!f) return;
    fprintf(f, "code=%d\nversion=%s\nmessage=%s\n", code, C.version, problem ? problem : "");
    fclose(f);
}

static int finish(int code, const char *problem) {
    write_result(code, problem);
    unlock();
    ui_close(problem);
    if (C.restart && C.game[0]) {
        Path exe;
        join(exe, C.game, RUNTIME_EXE);
        if (x_kind(exe) == 1 && x_spawn(exe, C.game)) logf_("started %s", exe);
        else logf_("could not start %s", exe);
    }
    logf_("exit %d", code);
    if (C.log) fclose(C.log);
    return code;
}

static int verify_sums_command(const char *sums_path, const char *sig_path, const char *version) {
    size_t n = 0, sn = 0;
    char why[200] = "";
    char *sums = (char *)x_read(sums_path, &n, UPD_SUMS_MAX), *sig = (char *)x_read(sig_path, &sn, 4096);
    int ok = sums && sig && upd_sums_verify(sums, n, sig, kKeys, N_KEYS, version, why, sizeof why);
    printf("%s\n", ok ? "verified" : why[0] ? why : "cannot read the files");
    return ok ? EXIT_OK : EXIT_VERIFY;
}

static int run(void) {
    char why[400] = "", line[900];
    Path stage, path, fresh;
    join(stage, C.work, "stage");
    join(fresh, C.work, "new");

    // an update that was cut short in the middle of its swap (a crash, the power): everything back first
    int before = manifest_load();
    if (before == 0) {
        logf_("an update was interrupted while it swapped files: putting %d files back", g_nsteps);
        if (!wait_for_game()) return finish(EXIT_RUNNING, "The game is still running. MKWRecompMP was not updated.");
        if (roll_back(g_nsteps)) return finish(EXIT_INCOMPLETE, "An interrupted update could not be undone. See .mkwmp-update\\updater.log in the game's folder.");
        manifest_retire("failed");
    }
    if (C.rollback) {
        if (before != 1) return logf_("there is no finished update to undo"), finish(EXIT_OTHER, "There is no update to undo.");
        ui_status("Putting the previous version back...");
        if (!wait_for_game()) return finish(EXIT_RUNNING, "The game is still running. Nothing was changed.");
        if (roll_back(g_nsteps)) return finish(EXIT_INCOMPLETE, "The previous version could not be put back completely. See .mkwmp-update\\updater.log in the game's folder.");
        manifest_retire("undone");
        logf_("the previous version is back (%d files)", g_nsteps);
        return finish(EXIT_OK, NULL);
    }
    for (int i = 0; i < g_nsteps; i++) free(g_steps[i].rel);
    g_nsteps = 0;

    // ---- 1 and 2: the release's files, verified
    x_rmtree(stage), x_rmtree(fresh);
    if (!x_mkdirs(stage)) return logf_("cannot write %s", stage), finish(EXIT_OTHER, "The update could not be written into the game's folder.");
    char zip_name[96], base[700];
    snprintf(zip_name, sizeof zip_name, "mkwmp-mod-%s.zip", C.version);
    if (C.source[0]) snprintf(base, sizeof base, "%s", C.source);
    else snprintf(base, sizeof base, "%s/%s", RELEASES, C.tag);
    ui_status("Downloading the update...");
    if (!fetch(base, "SHA256SUMS", stage, UPD_SUMS_MAX, why, sizeof why) || !fetch(base, "SHA256SUMS.sig", stage, 4096, why, sizeof why) ||
        !fetch(base, zip_name, stage, (uint64_t)MAX_DOWNLOAD_MB << 20, why, sizeof why)) {
        logf_("%s", why);
        snprintf(line, sizeof line, "The update could not be downloaded (%s). MKWRecompMP was not changed.", why);
        return finish(EXIT_OTHER, line);
    }
    ui_status("Checking the update...");
    size_t sums_n = 0, sig_n = 0;
    join(path, stage, "SHA256SUMS");
    char *sums = (char *)x_read(path, &sums_n, UPD_SUMS_MAX);
    join(path, stage, "SHA256SUMS.sig");
    char *sig = (char *)x_read(path, &sig_n, 4096);
    char want[65], have[65];
    Path zip_path;
    join(zip_path, stage, zip_name);
    if (!sums || !sig || !upd_sums_verify(sums, sums_n, sig, kKeys, N_KEYS, C.version, why, sizeof why)) {
        logf_("NOT VERIFIED: %s", why[0] ? why : "the signed list cannot be read");
        return finish(EXIT_VERIFY, "The update's signature is not MKWRecompMP's. Nothing was changed.");
    }
    if (!upd_sums_find(sums, sums_n, zip_name, want) || !x_sha256(zip_path, have) || strcmp(want, have)) {
        logf_("NOT VERIFIED: %s does not have the hash the signed list gives", zip_name);
        return finish(EXIT_VERIFY, "The update's files are not the ones MKWRecompMP signed. Nothing was changed.");
    }
    logf_("verified: SHA256SUMS is signed for %s, %s is %s", C.version, zip_name, have);

    // what is installed: never an older version over a newer one
    char installed[UPD_SEMVER_TEXT] = "";
    size_t n = 0;
    join(path, C.mod, "mod.json");
    char *text = (char *)x_read(path, &n, 1 << 20);
    if (!text) return logf_("%s: no mod.json, not a mod's folder", C.mod), finish(EXIT_USAGE, "This is not the MKWRecompMP mod's folder.");
    mod_json_version(text, installed, sizeof installed);
    free(text);
    if (upd_semver_older(C.version, installed)) {
        logf_("refused: %s is older than the installed %s", C.version, installed);
        return finish(EXIT_VERIFY, "The update is older than the installed version. Nothing was changed.");
    }

    // ---- the mod's files
    UpdZip zip;
    FILE *f = x_fopen(zip_path, "rb");
    if (!f || !upd_zip_open(&zip, f, why, sizeof why)) {
        logf_("NOT VERIFIED: %s: %s", zip_name, f ? why : "cannot be opened");
        return finish(EXIT_VERIFY, "The update's package is damaged. Nothing was changed.");
    }
    const UpdZipEntry *meta = upd_zip_find(&zip, "mkwmp/mod.json");
    char inside[UPD_SEMVER_TEXT] = "";
    uint8_t *data = meta ? upd_zip_read(&zip, meta, why, sizeof why) : NULL;
    if (data) data[meta->usize] = 0, mod_json_version((char *)data, inside, sizeof inside);
    free(data);
    if (strcmp(inside, C.version)) {
        logf_("NOT VERIFIED: the package's mod.json says \"%s\", not %s", inside, C.version);
        return finish(EXIT_VERIFY, "The update's package is not the version it claims. Nothing was changed.");
    }
    char *pin = NULL;
    for (int i = 0; i < zip.n; i++) {
        const UpdZipEntry *e = &zip.e[i];
        size_t len = strlen(e->name);
        if (strncmp(e->name, "mkwmp/", 6)) {
            logf_("NOT VERIFIED: the package holds %s, outside mkwmp/", e->name);
            return finish(EXIT_VERIFY, "The update's package is not a mod. Nothing was changed.");
        }
        if (len == 6 || e->name[len - 1] == '/') continue;
        if (!(data = upd_zip_read(&zip, e, why, sizeof why))) {
            logf_("NOT VERIFIED: %s: %s", e->name, why);
            return finish(EXIT_VERIFY, "The update's package is damaged. Nothing was changed.");
        }
        int ok = plan_file('m', e->name + 6, data, e->usize, e->mode, why, sizeof why);
        if (ok && !strcmp(e->name, "mkwmp/runtime.pin")) data[e->usize] = 0, pin = (char *)data;
        else free(data);
        if (!ok) return logf_("%s", why), finish(EXIT_OTHER, "The update could not be written into the game's folder.");
        ui_pump();
    }
    // a library of the old version that the new one no longer has must not stay: the runtime loads every one in plugin/
    Path plugin;
    join(plugin, C.mod, "plugin");
    x_list(plugin, "", stale_one, &zip);
    upd_zip_close(&zip);

    // ---- 3: the runtime this version needs
    if (pin && !C.keep_runtime) {
        char rt_version[64] = "", repo[100] = "", tag[100] = "", game_id[32] = "", asset[160] = "", zip_sha[80] = "", exe_sha[80] = "",
             other_exe[80] = "", key[64];
        const char *variant = x_cpu_v3() ? PLATFORM : PLATFORM "-noavx2";
        pin_get(pin, "version", rt_version, sizeof rt_version), pin_get(pin, "repo", repo, sizeof repo), pin_get(pin, "tag", tag, sizeof tag);
        pin_get(pin, "game_id", game_id, sizeof game_id);
        snprintf(key, sizeof key, "%s.asset", variant), pin_get(pin, key, asset, sizeof asset);
        snprintf(key, sizeof key, "%s.sha256", variant), pin_get(pin, key, zip_sha, sizeof zip_sha);
        snprintf(key, sizeof key, "%s.exe_sha256", variant), pin_get(pin, key, exe_sha, sizeof exe_sha);
        // on a processor with AVX2 the build without it runs too: an install of it is up to date
        if (x_cpu_v3()) pin_get(pin, PLATFORM "-noavx2.exe_sha256", other_exe, sizeof other_exe);
        const char *slash = strchr(repo, '/');
        if (!charset_ok(rt_version, ".-") || !slash || slash == repo || strchr(slash + 1, '/') || !charset_ok(repo, "._-/") ||
            !charset_ok(tag, "._-") || !charset_ok(asset, "._-") || !hex_ok(zip_sha, 64) || !hex_ok(exe_sha, 64) ||
            (game_id[0] && !hex_ok(game_id, 16))) {
            logf_("runtime.pin names no usable mkw-recomp build for %s", variant);
            return finish(EXIT_OTHER, "This update needs a newer mkw-recomp that has no build for this PC. Nothing was changed.");
        }
        Path exe;
        char exe_have[65] = "";
        join(exe, C.game, RUNTIME_EXE);
        if (x_kind(exe) != 1 || !x_sha256(exe, exe_have)) return logf_("%s: no " RUNTIME_EXE, C.game), finish(EXIT_USAGE, "The game was not found next to the mod.");
        if (!strcmp(exe_have, exe_sha) || (other_exe[0] && !strcmp(exe_have, other_exe))) {
            logf_("the runtime is mkw-recomp %s already", rt_version);
        } else {
            logf_("the runtime (%s) is not mkw-recomp %s: getting %s", exe_have, rt_version, asset);
            snprintf(line, sizeof line, "Downloading mkw-recomp %s...", rt_version);
            ui_status(line);
            if (!C.source[0] || !strncmp(C.source, "https://", 8)) snprintf(base, sizeof base, "https://github.com/%s/releases/download/%s", repo, tag);
            if (!fetch(base, asset, stage, (uint64_t)MAX_DOWNLOAD_MB << 20, why, sizeof why)) {
                logf_("%s", why);
                snprintf(line, sizeof line, "mkw-recomp %s could not be downloaded (%s). Nothing was changed.", rt_version, why);
                return finish(EXIT_OTHER, line);
            }
            ui_status("Checking mkw-recomp...");
            Path rt_zip;
            join(rt_zip, stage, asset);
            if (!x_sha256(rt_zip, have) || strcmp(have, zip_sha)) {
                logf_("NOT VERIFIED: %s is %s, the pin says %s", asset, have, zip_sha);
                return finish(EXIT_VERIFY, "The mkw-recomp download is not the one this update names. Nothing was changed.");
            }
            f = x_fopen(rt_zip, "rb");
            if (!f || !upd_zip_open(&zip, f, why, sizeof why)) {
                logf_("NOT VERIFIED: %s: %s", asset, f ? why : "cannot be opened");
                return finish(EXIT_VERIFY, "The mkw-recomp download is damaged. Nothing was changed.");
            }
            // the folder the zip's files are under: the one that holds the executable ("mkw-recomp/"), or none
            char prefix[200] = "";
            const UpdZipEntry *exe_entry = upd_zip_find(&zip, RUNTIME_EXE);
            for (int i = 0; !exe_entry && i < zip.n; i++) {
                const char *s = strchr(zip.e[i].name, '/');
                if (s && s == strrchr(zip.e[i].name, '/') && !strcmp(s + 1, RUNTIME_EXE) && (size_t)(s + 1 - zip.e[i].name) < sizeof prefix) {
                    exe_entry = &zip.e[i];
                    memcpy(prefix, zip.e[i].name, (size_t)(s + 1 - zip.e[i].name));
                }
            }
            uint8_t *exe_data = exe_entry ? upd_zip_read(&zip, exe_entry, why, sizeof why) : NULL;
            if (!exe_data) {
                logf_("NOT VERIFIED: %s holds no usable " RUNTIME_EXE " (%s)", asset, why);
                return finish(EXIT_VERIFY, "The mkw-recomp download is damaged. Nothing was changed.");
            }
            UpdSha256 s;
            uint8_t digest[32];
            upd_sha256_init(&s), upd_sha256_update(&s, exe_data, exe_entry->usize), upd_sha256_final(&s, digest);
            upd_hex(digest, 32, have);
            if (strcmp(have, exe_sha)) {
                logf_("NOT VERIFIED: " RUNTIME_EXE " in %s is %s, the pin says %s", asset, have, exe_sha);
                return finish(EXIT_VERIFY, "The mkw-recomp download is not the one this update names. Nothing was changed.");
            }
            // the game code built on this PC must still be the new executable's: an update never makes it compile again
            char id[32] = "";
            join(path, C.game, "mkwgame.id");
            char *id_text = (char *)x_read(path, &n, 4096);
            if (id_text) {
                const char *p = id_text + strspn(id_text, " \t\r\n");
                snprintf(id, 17, "%s", p);
                free(id_text);
                int ok = hex_ok(id, 16) && exe_accepts_game_id(exe_data, exe_entry->usize, id) && (!game_id[0] || !strcmp(game_id, id));
                if (!ok) {
                    logf_("refused: the game code here is \"%s\"; mkw-recomp %s takes %s", id, rt_version, game_id[0] ? game_id : "another");
                    free(exe_data);
                    return finish(EXIT_OTHER, "This update needs a mkw-recomp that would have to build the game again. It was not installed: "
                                              "update with the MKWRecompMP installer instead. Nothing was changed.");
                }
                logf_("game code %s: accepted by mkw-recomp %s", id, rt_version);
            } else if (game_id[0] && !exe_accepts_game_id(exe_data, exe_entry->usize, game_id)) {
                logf_("NOT VERIFIED: " RUNTIME_EXE " does not hold the game id the pin names");
                free(exe_data);
                return finish(EXIT_VERIFY, "The mkw-recomp download is not the one this update names. Nothing was changed.");
            }
            free(exe_data);
            size_t pn = strlen(prefix);
            int taken = 0;
            for (int i = 0; i < zip.n; i++) {
                const UpdZipEntry *e = &zip.e[i];
                size_t len = strlen(e->name);
                if (strncmp(e->name, prefix, pn) || len == pn || e->name[len - 1] == '/') continue;
                const char *rel = e->name + pn;
                if (preserved(rel)) continue;   // setup/, what was made from the player's game, settings, saves, mods
                if (!(data = upd_zip_read(&zip, e, why, sizeof why))) {
                    logf_("NOT VERIFIED: %s: %s", e->name, why);
                    return finish(EXIT_VERIFY, "The mkw-recomp download is damaged. Nothing was changed.");
                }
                int before_n = g_nsteps;
                int ok = plan_file('g', rel, data, e->usize, e->mode, why, sizeof why);
                free(data);
                if (!ok) return logf_("%s", why), finish(EXIT_OTHER, "The update could not be written into the game's folder.");
                taken += g_nsteps - before_n;
                ui_pump();
            }
            upd_zip_close(&zip);
            logf_("mkw-recomp %s: %d files differ", rt_version, taken);
        }
    } else if (pin) {
        logf_("--keep-runtime: the runtime is left as it is");
    }
    free(pin);
    free(sums), free(sig);

    if (g_nsteps == 0) {
        logf_("nothing to do: the install has every file of %s", C.version);
        x_rmtree(stage), x_rmtree(fresh);
        return finish(EXIT_OK, NULL);
    }

    // ---- 4: never while the game runs; with --live, the mod's own files alone at once (the next start loads them)
    int live = C.live;
    for (int i = 0; i < g_nsteps && live; i++) live = g_steps[i].root == 'm';
    if (C.live && !live) logf_("--live: this update also replaces the runtime: it waits for the game to close");
    if (live) {
        logf_("--live: the mod's files are swapped now; the game's next start loads %s", C.version);
    } else if (!wait_for_game()) {
        logf_("the game is still running after %d s: nothing was changed", C.wait_seconds);
        x_rmtree(stage), x_rmtree(fresh);
        return finish(EXIT_RUNNING, "The game is still running. MKWRecompMP was not updated: close the game and choose Update again.");
    }

    // ---- 5: the swap. The backup of the update before this one goes now, not earlier: until here it could be put back
    ui_status("Installing the update...");
    join(path, C.work, "backup");
    x_rmtree(path);
    if (live && x_kind(path)) {
        // a file of the last update's backup is still loaded (an earlier --live update in this run): that backup moves
        // aside whole, and goes at a later update once nothing holds it
        Path old;
        join(old, C.work, "backup.old");
        x_rmtree(old);
        if (!x_kind(old) && x_rename(path, old)) logf_("--live: the last backup is still in use: kept as backup.old");
    }
    logf_("installing %s over %s: %d files", C.version, installed[0] ? installed : "?", g_nsteps);
    int code = swap(installed[0] ? installed : "?");
    x_rmtree(stage), x_rmtree(fresh);
    if (code == EXIT_OK) {
        logf_("updated to %s; the files it replaced are in %s/backup (mkwmp-updater --rollback puts them back)", C.version, C.work);
        return finish(EXIT_OK, NULL);
    }
    return finish(code, code == EXIT_INCOMPLETE
                            ? "The update failed and could not be undone completely. The files it replaced are in .mkwmp-update\\backup in the game's folder."
                            : "The update could not be installed (a file could not be replaced). Everything was put back.");
}

// The mod's update in mkw-recomp's start screen is in place and that start screen closes (online/update.c): waits for
// the process and starts it again. No lock and no result.txt: nothing is changed here.
static int relaunch(void) {
    Path exe;
    time_t until = time(NULL) + C.wait_seconds;
    while (x_pid_alive(C.wait_pid)) {
        if (time(NULL) >= until) {
            logf_("--relaunch: process %lu is still there after %d s: nothing is started", C.wait_pid, C.wait_seconds);
            return EXIT_RUNNING;
        }
        x_sleep(100);
    }
    x_sleep(500);   // the files of a process that just ended are let go a moment later
    join(exe, C.game, RUNTIME_EXE);
    int ok = x_spawn(exe, C.game);
    logf_(ok ? "--relaunch: started %s" : "--relaunch: could not start %s", exe);
    return ok ? EXIT_OK : EXIT_OTHER;
}

static int usage(void) {
    fprintf(stderr, "usage: mkwmp-updater --version X.Y.Z [--tag TAG] [--source DIR|https://...] [--mod-dir DIR] [--game-dir DIR]\n"
                    "                     [--wait-pid PID] [--wait-seconds N] [--keep-runtime] [--restart] [--live] [--quiet]\n"
                    "       mkwmp-updater --rollback [--mod-dir DIR] [--game-dir DIR] [--wait-seconds N] [--restart] [--quiet]\n"
                    "       mkwmp-updater --relaunch --wait-pid PID [--mod-dir DIR] [--game-dir DIR] [--wait-seconds N] [--quiet]\n"
                    "       mkwmp-updater --verify-sums SHA256SUMS SHA256SUMS.sig X.Y.Z\n");
    return EXIT_USAGE;
}

static int updater_main(int argc, char **argv) {
    C.wait_seconds = 900;
    if (argc == 5 && !strcmp(argv[1], "--verify-sums")) return verify_sums_command(argv[2], argv[3], argv[4]);
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--keep-runtime")) C.keep_runtime = 1;
        else if (!strcmp(a, "--restart")) C.restart = 1;
        else if (!strcmp(a, "--quiet")) C.quiet = 1;
        else if (!strcmp(a, "--rollback")) C.rollback = 1;
        else if (!strcmp(a, "--live")) C.live = 1;
        else if (!strcmp(a, "--relaunch")) C.relaunch = 1;
        else if (!v) return usage();
        else if (!strcmp(a, "--version")) snprintf(C.version, sizeof C.version, "%s", v), i++;
        else if (!strcmp(a, "--tag")) snprintf(C.tag, sizeof C.tag, "%s", v), i++;
        else if (!strcmp(a, "--source")) snprintf(C.source, PATH_CAP, "%s", v), i++;
        else if (!strcmp(a, "--mod-dir")) snprintf(C.mod, PATH_CAP, "%s", v), i++;
        else if (!strcmp(a, "--game-dir")) snprintf(C.game, PATH_CAP, "%s", v), i++;
        else if (!strcmp(a, "--wait-pid")) C.wait_pid = strtoul(v, NULL, 10), i++;
        else if (!strcmp(a, "--wait-seconds")) C.wait_seconds = atoi(v), i++;
        else return usage();
    }
    UpdSemVer version;
    if (C.relaunch && (!C.wait_pid || C.rollback || C.version[0])) return usage();
    if (!C.rollback && !C.relaunch) {
        if (!upd_semver_parse(C.version, &version)) return usage();
        if (!C.tag[0]) snprintf(C.tag, sizeof C.tag, "%s%s", upd_semver_is_rc(&version) ? "alpha-v" : "v", C.version);
        if (!charset_ok(C.tag, "._-")) return usage();
        if (C.source[0] && !strncmp(C.source, "http://", 7)) return usage();   // never a release over plain HTTP
    }
    if (!C.mod[0] && !x_self_dir(C.mod)) return usage();
    if (!C.game[0]) {
        Path up;
        if (!join(up, C.mod, "../..")) return usage();
        snprintf(C.game, PATH_CAP, "%s", up);
    }
    Path path;
    join(path, C.game, RUNTIME_EXE);
    if (x_kind(path) != 1) {
        fprintf(stderr, "mkwmp-updater: %s is not the game's folder (no " RUNTIME_EXE ")\n", C.game);
        C.game[0] = 0;
        write_result(EXIT_USAGE, "The game (" RUNTIME_EXE ") was not found two folders above the mod's folder.");
        return EXIT_USAGE;
    }
    if (!join(C.work, C.game, WORK_DIR) || !x_mkdirs(C.work)) {
        C.work[0] = 0;
        write_result(EXIT_OTHER, "The update could not be written into the game's folder.");
        return fprintf(stderr, "mkwmp-updater: cannot write into %s\n", C.game), EXIT_OTHER;
    }
    join(path, C.work, "updater.log");
    C.log = x_fopen(path, "ab");
    if (C.relaunch) {
        int code = relaunch();
        if (C.log) fclose(C.log);
        return code;
    }
    logf_("mkwmp-updater: %s%s, mod %s, game %s", C.rollback ? "rollback" : "to ", C.rollback ? "" : C.version, C.mod, C.game);
    if (!lock()) {
        logf_("another mkwmp-updater is at work here");
        write_result(EXIT_OTHER, "Another update is already being installed.");
        if (C.log) fclose(C.log);
        return EXIT_OTHER;
    }
    ui_open();
    return run();
}

#ifdef _WIN32
int main(void) {
    int argc = 0;
    wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    char **argv = wargv ? calloc((size_t)argc + 1, sizeof *argv) : NULL;
    if (!argv) return EXIT_OTHER;
    for (int i = 0; i < argc; i++) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, NULL, 0, NULL, NULL);
        if (n <= 0 || !(argv[i] = malloc((size_t)n))) return EXIT_OTHER;
        WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, argv[i], n, NULL, NULL);
    }
    return updater_main(argc, argv);
}
#else
int main(int argc, char **argv) { return updater_main(argc, argv); }
#endif
