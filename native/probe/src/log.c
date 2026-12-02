#include "log.h"

#include "plat.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static PlatFile *g_fh;
static PlatLock g_cs = PLAT_LOCK_INIT;
static int g_ready;
static uint64_t g_start_ms;

static void write_raw(const char *s, size_t n) {
    if (!g_fh || !n) return;
    plat_file_write(g_fh, s, n);
}

// The file is written by a thread of its own, never by the thread that logs. A write can hold its thread for most of
// a second (2026-12-02, the built-in target: the log's drive is the one the game streams from; on a PC an antivirus
// scan, a synced folder or an SD card does the same), and many lines are logged on game threads (the socket calls
// online, a new player's first packet): that held the game's frame, freezes of 0.3 to 1 s each time. Here a game
// thread only copies its line into the queue. The queue keeps 256 KiB: past that, lines are counted and dropped (said
// once the queue has room again), never waited for. Until the writer runs, or if it cannot start, lines are written in
// place as before.
enum { LOGQ_CAP = 256 * 1024 };
static char g_q[LOGQ_CAP];
static size_t g_qn, g_qdropped;
static PlatEvent *g_qwake;
static volatile int32_t g_qstate;     // 0 not started, 1 the writer runs, 2 no writer: write in place
static PlatLock g_wlock = PLAT_LOCK_INIT;   // one writer of the file at a time, so lines stay in order
// The runtime's copy of the lines that ask for one (log_line_mirrored): their text, each ending in a NUL, handed to the
// runtime's log function by the writer too (on the built-in target that function took a game thread 0.3 to 1.8 s).
enum { MIRRORQ_CAP = 64 * 1024 };
static char g_m[MIRRORQ_CAP];
static size_t g_mn;
static void (*volatile g_mirror)(const char *fmt, ...);

// Takes what the queues hold and writes it. Holding g_wlock.
static void write_queued(char *chunk, char *mchunk) {
    plat_lock(&g_cs);
    size_t n = g_qn, dropped = g_qdropped, mn = g_mn;
    memcpy(chunk, g_q, n);
    memcpy(mchunk, g_m, mn);
    g_qn = g_qdropped = g_mn = 0;
    plat_unlock(&g_cs);
    if (n) write_raw(chunk, n);
    if (dropped) {
        char note[96];
        int k = snprintf(note, sizeof note, "[log] %zu bytes of lines dropped: the drive was slower than the log\r\n", dropped);
        if (k > 0) write_raw(note, (size_t)k);
    }
    void (*mirror)(const char *fmt, ...) = g_mirror;
    for (size_t at = 0; mirror && at < mn; at += strlen(mchunk + at) + 1) mirror("mkwmp: %s", mchunk + at);
}

static void log_writer(void *arg) {
    (void)arg;
    static char chunk[LOGQ_CAP], mchunk[MIRRORQ_CAP];
    for (;;) {
        plat_event_wait(g_qwake, 1000);
        plat_lock(&g_wlock);
        write_queued(chunk, mchunk);
        plat_unlock(&g_wlock);
    }
}

#ifndef _WIN32
#include <pthread.h>
// A forked child (the tests fork; a game never does) has no writer thread: its first line starts one of its own. The
// locks are taken around the fork so the child never gets one that a thread it does not have was holding, and the
// queue's lines are the parent's to write.
static void fork_prepare(void) { plat_lock(&g_wlock); plat_lock(&g_cs); }
static void fork_parent(void) { plat_unlock(&g_cs); plat_unlock(&g_wlock); }
static void fork_child(void) {
    g_qstate = 0, g_qn = g_qdropped = g_mn = 0;
    g_qwake = NULL;   // the parent's writer may have been inside it: the child's writer gets a new one
    // fresh locks rather than unlocked ones: glibc's rwlock knows its writer by thread id, and the child's differs
    static const PlatLock fresh = PLAT_LOCK_INIT;
    memcpy(&g_cs, &fresh, sizeof fresh);
    memcpy(&g_wlock, &fresh, sizeof fresh);
}
#endif

// Under g_cs: 1 when the line went to the queue (the writer runs), 0 to write it in place.
static int queue_line(const char *s, size_t n) {
    if (g_qstate == 0) {
#ifndef _WIN32
        static int at_fork;
        if (!at_fork) at_fork = 1, pthread_atfork(fork_prepare, fork_parent, fork_child);
#endif
        if (!g_qwake) g_qwake = plat_event_new(0);
        g_qstate = g_qwake && plat_thread_start(log_writer, NULL) ? 1 : 2;
    }
    if (g_qstate != 1) return 0;
    if (g_qn + n <= LOGQ_CAP) memcpy(g_q + g_qn, s, n), g_qn += n;
    else g_qdropped += n;
    plat_event_set(g_qwake);
    return 1;
}

void log_flush(void) {
    static char chunk[LOGQ_CAP], mchunk[MIRRORQ_CAP];
    plat_lock(&g_wlock);
    write_queued(chunk, mchunk);
    plat_unlock(&g_wlock);
}

void log_set_mirror(void (*fn)(const char *fmt, ...)) { g_mirror = fn; }

// A crash record follows the session's last lines: written by the crashing thread under g_cs alone (the writer's lock
// could be held by a thread that will never run again).
static void drain_queue(void) {
    plat_lock(&g_cs);
    if (g_qn) write_raw(g_q, g_qn);
    g_qn = 0;
    plat_unlock(&g_cs);
}

void log_init(void) {
    if (g_ready) return;
    g_start_ms = plat_ms();
    char path[1024];
    if (plat_home_path(path, sizeof path, "mkwmp.log")) {
        int in_use;
        g_fh = plat_log_create(path, &in_use);   // truncated: each session starts a fresh log
        // mkw-recomp 0.1.12+: started without --play, mkw.exe is first the start screen, which stays open and holds
        // mkwmp.log while it starts the game as a second mkw.exe: that one writes mkwmp-game.log instead.
        if (!g_fh && in_use && plat_home_path(path, sizeof path, "mkwmp-game.log")) g_fh = plat_log_create(path, &in_use);
    }
    g_ready = 1;
    mkwmp_log("=== mkwmp session log ===");
}

// All output funnels here: "[   1234ms] <line>\r\n", queued under the lock so lines from any thread/fiber stay in
// order, and written within milliseconds by the log's writer (log_flush and the crash record write what is left). No
// FlushFileBuffers per line:
// that fsync on the game threads cost the Steam Deck (Proton, SD card) a large share of its frame rate online
// (2026-11-15); the crash record's writer (crash.c) flushes the file once, after its "CRASH <id>" line.
// mirror: the runtime's log gets the line too (log_line_mirrored), from the writer when it runs.
static void emit_to(const char *line, size_t len, int mirror) {
    void (*fn)(const char *fmt, ...) = mirror ? g_mirror : NULL;
    if (!g_ready) {
        if (fn) fn("mkwmp: %.*s", (int)len, line);
        return;
    }
    char out[4096 + 32];
    int sn = snprintf(out, 24, "[%8llums] ", (unsigned long long)(plat_ms() - g_start_ms));
    size_t at = sn < 0 ? 0 : sn < 24 ? (size_t)sn : 23;
    if (len > sizeof out - at - 2) len = sizeof out - at - 2;
    memcpy(out + at, line, len);
    at += len;
    out[at++] = '\r', out[at++] = '\n';
    plat_lock(&g_cs);
    int queued = queue_line(out, at);
    if (!queued) write_raw(out, at);
    else if (fn && g_mn + len + 1 <= MIRRORQ_CAP) memcpy(g_m + g_mn, line, len), g_m[g_mn + len] = 0, g_mn += len + 1, fn = NULL;
    else if (fn) fn = NULL;   // the runtime's copy is a backstop: when its queue is full, the line is in mkwmp.log anyway
    plat_unlock(&g_cs);
    if (fn) fn("mkwmp: %.*s", (int)len, line);   // no writer: in place, as before
}
static void emit(const char *line, size_t len) { emit_to(line, len, 0); }

void log_line_mirrored(const char *s, int mirror) { emit_to(s, strlen(s), mirror); }

void mkwmp_log(const char *fmt, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    emit(buf, n < (int)sizeof buf ? (size_t)n : sizeof buf - 1);
}

static void (*volatile g_event_sink)(const char *line);

void log_set_event_sink(void (*sink)(const char *line)) { g_event_sink = sink; }

void mkwmp_event(const char *fmt, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    emit(buf, n < (int)sizeof buf ? (size_t)n : sizeof buf - 1);
    void (*sink)(const char *line) = g_event_sink;
    if (sink) sink(buf);
}

PlatFile *log_crash_file(uint64_t *start_ms) {
    drain_queue();
    *start_ms = g_start_ms;
    return g_fh;
}

void log_line(const char *s) { emit(s, strlen(s)); }

void log_line2(const char *a, const char *b) { mkwmp_log("%s %s", a, b); }

void log_kv(const char *k, uint64_t v) { mkwmp_log("%s 0x%016llx", k, (unsigned long long)v); }

void log_hex(const char *tag, const void *buf, size_t len) {
    if (!g_ready) return;
    static const char H[] = "0123456789abcdef";
    const unsigned char *b = (const unsigned char *)buf;
    size_t cap = len > 2048 ? 2048 : len;
    mkwmp_log("%s len=%zu", tag, len);
    char line[16 * 3 + 1];
    for (size_t off = 0; off < cap; off += 16) {
        int col = 0;
        for (size_t i = 0; i < 16 && off + i < cap; i++) {
            unsigned char c = b[off + i];
            line[col++] = H[c >> 4];
            line[col++] = H[c & 0xf];
            line[col++] = ' ';
        }
        line[col] = 0;
        emit(line, (size_t)col);
    }
    if (cap < len) emit("...(truncated)", 14);
}
