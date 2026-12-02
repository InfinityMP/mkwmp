// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// plat.h's last section for the PS5 build (build_builtin.py). As plat_secret_posix.c, except:
//   - random bytes from the kernel's generator (kern.arandom; plat_random says why not arc4random_buf);
//   - a secret is a plain file without the owner and mode check: the console has one user, and the title's data folder
//     may be on an exFAT USB drive, which has no modes at all;
//   - the browser is the console's own (the system service that opens it), for the Nextendo sign-in: its answer comes
//     back to the mod's listener on 127.0.0.1, which on the console is the console;
//   - the data folder is the mod's own (<home>/data/<app>/): no XDG or HOME on the console.
#include "plat.h"
#include "log.h"

#include <cpuid.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>   // before sys/sysctl.h (FreeBSD)
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <unistd.h>

enum { PATH_CAP = 1024 };

// The kernel's generator (sysctl kern.arandom, at most 256 bytes a call), else /dev/urandom, else the CPU's RDRAND;
// never weaker bytes. Not the SDK libc's arc4random_buf: that is FreeBSD's old RC4 one, which seeds itself from the
// clock and the process id when kern.arandom and /dev/urandom refuse, silently, and the sign-in's PKCE secret and
// every TLS key come from here. The same order as PS5SX2's HTTPS client (ps5/dischelper/https/fe_https_ps5.cpp).
static int random_sysctl(unsigned char *p, size_t n) {
    while (n) {
        int mib[2] = {CTL_KERN, KERN_ARND};
        size_t got = n > 256 ? 256 : n;
        if (sysctl(mib, 2, p, &got, NULL, 0) != 0 || !got) return 0;
        p += got, n -= got;
    }
    return 1;
}

static int random_urandom(unsigned char *p, size_t n) {
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return 0;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        p += r, n -= (size_t)r;
    }
    close(fd);
    return n == 0;
}

static int random_rdrand(unsigned char *p, size_t n) {
    unsigned a, b, c, d;
    if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & (1u << 30))) return 0;
    unsigned long long last = 0;
    while (n) {
        unsigned long long v = 0;
        unsigned char ok = 0;
        for (int i = 0; i < 16 && !ok; i++) __asm__ volatile("rdrand %0; setc %1" : "=r"(v), "=qm"(ok));
        if (!ok || v == 0 || v == ~0ull || v == last) return 0;   // a stuck generator is refused
        last = v;
        size_t k = n < sizeof v ? n : sizeof v;
        memcpy(p, &v, k);
        p += k, n -= k;
    }
    return 1;
}

int plat_random(void *out, size_t n) {
    static int said = -1;   // the source, logged once (and again if it changes)
    int used = random_sysctl(out, n) ? 1 : random_urandom(out, n) ? 2 : random_rdrand(out, n) ? 3 : 0;
    if (used != said) {
        static const char *const names[] = {"none: no random numbers from the system", "kern.arandom",
                                            "/dev/urandom (kern.arandom refused)",
                                            "RDRAND (kern.arandom and /dev/urandom refused)"};
        mkwmp_log("plat: random numbers from %s", names[used]);
        said = used;
    }
    return used != 0;
}

int plat_mkdirs(const char *dir) {
    char path[PATH_CAP];
    if (!dir || !dir[0] || snprintf(path, sizeof path, "%s", dir) >= (int)sizeof path) return 0;
    for (char *p = path + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        mkdir(path, 0700);
        *p = '/';
    }
    mkdir(path, 0700);
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}

int plat_write_private(const char *path, const void *data, size_t n) {
    char tmp[PATH_CAP + 8];
    if (!path || snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return 0;
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return 0;
    int ok = 1;
    for (size_t at = 0; ok && at < n;) {
        ssize_t k = write(fd, (const char *)data + at, n - at);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) ok = 0;
        else at += (size_t)k;
    }
    ok = ok && !fsync(fd);
    ok = !close(fd) && ok;
    if (ok && rename(tmp, path)) {
        // a file system whose rename does not replace (exFAT may refuse): the old file goes first, then the new one
        ok = (errno == EEXIST || errno == EPERM || errno == EACCES) && !unlink(path) && !rename(tmp, path);
    }
    if (!ok) unlink(tmp);
    return ok;
}

int plat_remove(const char *path) { return path && (!unlink(path) || errno == ENOENT); }

int plat_secret_set(const char *path, const char *purpose, const void *data, size_t n) {
    (void)purpose;
    return n > 0 && plat_write_private(path, data, n);
}

long plat_secret_get(const char *path, const char *purpose, void *out, size_t cap) {
    (void)purpose;
    struct stat st;
    if (!path || stat(path, &st) || !S_ISREG(st.st_mode) || (size_t)st.st_size > cap) return -1;
    long got = plat_read_file(path, out, cap);
    return got > 0 ? got : -1;
}

void plat_secret_clear(const char *path) {
    char tmp[PATH_CAP + 8];
    plat_remove(path);
    if (path && snprintf(tmp, sizeof tmp, "%s.tmp", path) < (int)sizeof tmp) plat_remove(tmp);
}

// The console's browser, through the system service's launcher (libSceSystemService, as PS4 homebrew calls it). Weak:
// a payload SDK without the stub links anyway, and the sign-in page then shows the address to open elsewhere.
// TODO(console): confirm the call opens the browser on a PS5 with kstuff, and that the title keeps running behind it
// (the sign-in's answer goes to the mod's listener; the code is only good for a minute).
// Strong, not weak: a weak reference does not make --as-needed keep libSceSystemService, and the title's link binds what is
// left undefined to 0 (ps5/toolchain/link_title.sh): the browser never opened. The SDK's samples/browser calls it so.
int sceSystemServiceLaunchWebBrowser(const char *uri, void *param);

int plat_open_url(const char *url) {
    if (!url || (strncmp(url, "https://", 8) && strncmp(url, "http://", 7))) return 0;   // an address, never a file
    int r = sceSystemServiceLaunchWebBrowser(url, NULL);
    if (r) mkwmp_log("plat: the console's browser did not open (%#x)", (unsigned)r);
    return r == 0;
}

int plat_clipboard_set(const char *text) {
    (void)text;
    return 0;   // no clipboard the mod can reach on the console
}

int plat_clipboard_get(char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    return 0;   // as plat_clipboard_set: the Paste buttons find nothing
}

int plat_user_data_dir(char *out, size_t cap, const char *app) {
    char home[PATH_CAP];
    if (!plat_home_path(home, sizeof home, "")) return 0;
    return snprintf(out, cap, "%sdata/%s/", home, app) < (int)cap;
}
