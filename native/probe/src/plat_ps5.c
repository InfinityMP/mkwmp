// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// plat.h for the PS5 build (build_builtin.py): the mod built into the title, on the payload SDK's FreeBSD libc.
// As plat_posix.c, except where the console differs:
//   - no /proc: the "executable's folder" is the folder the title keeps its data in (the mod's home is <that>/mods/mkwmp,
//     backend_plugin.c plat_set_home), and readable memory is asked of the kernel page by page (mincore);
//   - no libraries are loaded (the title is one static program): plat_dl_* answer NULL, so the voice and camera
//     libraries are simply missing;
//   - threads are named by pthread_getthreadid_np, not gettid;
//   - host names are looked up by the console's resolver (plat_dns_ipv4), not getaddrinfo.
#include "plat.h"
#include "plat_net.h"
#include "log.h"

#include <errno.h>
#include <pthread.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread_np.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <unistd.h>

// ---- names: the console's resolver (libSceNet), as PS5SX2's HTTPS client does (ps5/dischelper/https/fe_https_ps5.cpp).
// The title's getaddrinfo is the platform library's ps5_getaddrinfo (PS5_Vulkan's radv-link.sh binds it), which refuses
// every name. Strong declarations: a weak one would not keep libSceNet linked (--as-needed) and would be bound to 0.
int sceNetInit(void);
int sceNetPoolCreate(const char *name, int size, int flags);
int sceNetResolverCreate(const char *name, int memid, int flags);
int sceNetResolverStartNtoa(int rid, const char *hostname, struct in_addr *addr, int timeout, int retry, int flags);
int sceNetResolverDestroy(int rid);

static pthread_once_t g_net_once = PTHREAD_ONCE_INIT;
static int g_net_pool = -1;

static void net_pool(void) {
    sceNetInit();   // an error only means it is up already
    g_net_pool = sceNetPoolCreate("mkwmp-dns", 64 * 1024, 0);
    if (g_net_pool < 0) mkwmp_log("plat: no network memory pool for name lookups (%#x)", (unsigned)g_net_pool);
}

int plat_dns_ipv4(const char *host, uint8_t ip[4]) {
    struct in_addr a;
    if (!host || !*host) return 0;
    if (inet_pton(AF_INET, host, &a) == 1) {
        memcpy(ip, &a, 4);
        return 1;
    }
    pthread_once(&g_net_once, net_pool);
    if (g_net_pool < 0) return 0;
    int rid = sceNetResolverCreate("mkwmp-dns", g_net_pool, 0);
    if (rid < 0) {
        mkwmp_log("plat: no name resolver (%#x)", (unsigned)rid);
        return 0;
    }
    int r = sceNetResolverStartNtoa(rid, host, &a, 0, 0, 0);   // the system's timeout and retries
    sceNetResolverDestroy(rid);
    if (r < 0) {
        mkwmp_log("plat: %s was not found (DNS %#x)", host, (unsigned)r);
        return 0;
    }
    memcpy(ip, &a, 4);
    return 1;
}

typedef struct { void (*fn)(void *); void *arg; } Start;

static void *thread_main(void *p) {
    Start s = *(Start *)p;
    free(p);
    s.fn(s.arg);
    return NULL;
}

int plat_thread_start(void (*fn)(void *arg), void *arg) {
    Start *s = malloc(sizeof *s);
    if (!s) return 0;
    s->fn = fn, s->arg = arg;
    pthread_t t;
    if (pthread_create(&t, NULL, thread_main, s)) { free(s); return 0; }
    pthread_detach(t);
    return 1;
}

struct PlatThread { pthread_t t; void (*fn)(void *); void *arg; };

static void *joined_main(void *p) {
    PlatThread *t = p;
    t->fn(t->arg);
    return NULL;
}

PlatThread *plat_thread_new(void (*fn)(void *arg), void *arg) {
    PlatThread *t = malloc(sizeof *t);
    if (!t) return NULL;
    t->fn = fn, t->arg = arg;
    if (pthread_create(&t->t, NULL, joined_main, t)) { free(t); return NULL; }
    return t;
}

void plat_thread_join(PlatThread *t) {
    if (!t) return;
    pthread_join(t->t, NULL);
    free(t);
}

struct PlatEvent {
    pthread_mutex_t mu;
    pthread_cond_t cv;   // on CLOCK_MONOTONIC
    int manual, set;
};

PlatEvent *plat_event_new(int manual_reset) {
    PlatEvent *e = calloc(1, sizeof *e);
    if (!e) return NULL;
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_mutex_init(&e->mu, NULL);
    pthread_cond_init(&e->cv, &a);
    pthread_condattr_destroy(&a);
    e->manual = manual_reset;
    return e;
}

void plat_event_set(PlatEvent *e) {
    pthread_mutex_lock(&e->mu);
    e->set = 1;
    if (e->manual) pthread_cond_broadcast(&e->cv);
    else pthread_cond_signal(&e->cv);
    pthread_mutex_unlock(&e->mu);
}

void plat_event_reset(PlatEvent *e) {
    pthread_mutex_lock(&e->mu);
    e->set = 0;
    pthread_mutex_unlock(&e->mu);
}

int plat_event_wait(PlatEvent *e, uint32_t ms) {
    struct timespec until;
    clock_gettime(CLOCK_MONOTONIC, &until);
    until.tv_sec += ms / 1000u;
    until.tv_nsec += (long)(ms % 1000u) * 1000000L;
    if (until.tv_nsec >= 1000000000L) until.tv_sec++, until.tv_nsec -= 1000000000L;
    pthread_mutex_lock(&e->mu);
    int r = 0;
    while (!e->set && r != ETIMEDOUT)
        r = ms == PLAT_FOREVER ? pthread_cond_wait(&e->cv, &e->mu) : pthread_cond_timedwait(&e->cv, &e->mu, &until);
    int got = e->set;
    if (got && !e->manual) e->set = 0;   // auto-reset: this wait consumed it
    pthread_mutex_unlock(&e->mu);
    return got;
}

unsigned long plat_thread_id(void) { return (unsigned long)pthread_getthreadid_np(); }
unsigned long plat_last_error(void) { return (unsigned long)errno; }

// ---- files
static char g_home[PATH_MAX];   // plat_set_home's folder, with a trailing '/'

void plat_set_home(const char *dir) {
    size_t n = dir ? strlen(dir) : 0;
    if (!n || n + 2 > sizeof g_home) { g_home[0] = 0; return; }
    memcpy(g_home, dir, n + 1);
    if (g_home[n - 1] != '/') g_home[n] = '/', g_home[n + 1] = 0;
}

int plat_home_path(char *out, size_t cap, const char *name) {
    if (g_home[0]) return snprintf(out, cap, "%s%s", g_home, name) < (int)cap;
    return plat_exe_path(out, cap, name);
}

// The game's folder of the desktop builds is, on the console, the title's data folder: the mod's home is
// <data>/mods/<mod>/ (the runtime's mods/<mod>), so two folders up. What the MKWMP launcher writes there on a PC
// (mkwmp.toml, the lobby CA) can be copied there by hand.
int plat_exe_path(char *out, size_t cap, const char *name) {
    char dir[PATH_MAX];
    size_t n = strlen(g_home);
    if (!n || n >= sizeof dir) return 0;
    memcpy(dir, g_home, n + 1);
    for (int up = 0; up < 2; up++) {   // drop "<mod>/" then "mods/"
        if (n && dir[n - 1] == '/') dir[--n] = 0;
        char *slash = strrchr(dir, '/');
        if (!slash) return 0;
        slash[1] = 0;
        n = (size_t)(slash + 1 - dir);
    }
    return snprintf(out, cap, "%s%s", dir, name) < (int)cap;
}

long plat_read_file(const char *path, void *buf, size_t cap) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t got = 0;
    while (got < cap) {
        ssize_t r = read(fd, (char *)buf + got, cap - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    return (long)got;
}

// A PlatFile is the descriptor + 1 (so NULL stays "none"). flock where the file system has it (an exFAT USB drive may
// not: then the log is simply not locked).
PlatFile *plat_log_create(const char *path, int *in_use) {
    *in_use = 0;
    int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) return NULL;
    if (flock(fd, LOCK_EX | LOCK_NB) && errno == EWOULDBLOCK) {
        *in_use = 1;
        close(fd);
        return NULL;
    }
    if (ftruncate(fd, 0)) {}
    return (PlatFile *)(intptr_t)(fd + 1);
}

void plat_file_write(PlatFile *f, const void *p, size_t n) {
    int fd = (int)(intptr_t)f - 1;
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w <= 0) return;
        p = (const char *)p + w, n -= (size_t)w;
    }
}

// ---- environment: the title's own (the host's MKWMP_* settings come through the plugin API's cfg_get instead)
int plat_getenv(const char *name, char *buf, size_t cap) {
    const char *v = getenv(name);
    if (!v) return 0;
    if (buf && cap) snprintf(buf, cap, "%s", v);
    return 1;
}

void plat_setenv(const char *name, const char *value) {
    if (value) setenv(name, value, 1);
    else unsetenv(name);
}

// ---- dynamic libraries: none on the console
void *plat_dl_open(const char *path) {
    (void)path;
    errno = ENOSYS;
    return NULL;
}
void *plat_dl_sym(void *lib, const char *name) { (void)lib, (void)name; return NULL; }
void plat_dl_close(void *lib) { (void)lib; }
void *plat_dl_loaded(const char *base) { (void)base; return NULL; }

// ---- memory: mincore says which pages are mapped (ENOMEM at the first one that is not). The guest's memory is all
// readable once mapped (the title maps it read-write), so mapped stands for readable here. Up to 1 MiB is looked at:
// enough for every guard and trace that asks.
size_t plat_mem_readable(const void *p) {
    uintptr_t a = (uintptr_t)p;
    if (a < 0x10000) return 0;
    const size_t page = (size_t)getpagesize();
    uintptr_t start = a & ~(uintptr_t)(page - 1);
    size_t n = 0;
    char vec[1];
    for (uintptr_t at = start; n < (1u << 20); at += page) {
        if (mincore((const void *)at, page, vec)) break;
        n = (size_t)(at + page - a);
    }
    return n;
}

// The COFF backend's vtable slots and the camera's are not used on the console: the plugin API's override_address
// hooks instead. Refused rather than guessing the page's protection back.
int plat_mem_write_u64(uint64_t *at, uint64_t v) {
    (void)at, (void)v;
    errno = ENOTSUP;
    return 0;
}

// ---- input: none of the mod's own (the controller comes through the runtime)
int plat_game_focused(void) { return 0; }
int plat_key_down(int key) { (void)key; return 0; }

// ---- process
void plat_no_error_dialogs(void) {}
unsigned long plat_process_id(void) { return (unsigned long)getpid(); }
void plat_allow_foreground(void) {}
int plat_spawn(const char *exe, const char *args) { (void)exe; (void)args; return 0; }
int plat_spawn_proc(const char *exe, const char *args, uintptr_t *proc) { (void)exe; (void)args; *proc = 0; return 0; }
int plat_proc_ended(uintptr_t proc, long *code) { (void)proc; (void)code; return -1; }
void plat_proc_close(uintptr_t proc) { (void)proc; }
