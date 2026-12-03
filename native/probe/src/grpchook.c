// The game's online calls in the mod's log: see grpchook.h.
#include "grpchook.h"

#include "grpctrace.h"
#include "guesthook.h"
#include "log.h"
#include "plat.h"
#include "rtapi.h"

#include <string.h>

static uint64_t g_orig_protect, g_orig_unprotect;
static volatile int32_t g_on;   // both hooks are in: one alone would see requests without their answers

static int readable(uint64_t addr, size_t n) { return n && plat_mem_readable((const void *)(uintptr_t)addr) >= n; }

static void line(const char *s) { mkwmp_log("%s", s); }

// tsi_result protect(self, const uint8_t *plain, size_t *plain_size [in: offered, out: taken], uint8_t *frames,
// size_t *frames_size): what it took of plain is the game's next request bytes
static void hook_protect(Cpu *c) {
    uint64_t self = c->x[0], plain = c->x[1], size = c->x[2];
    uint64_t r = guesthook_original(c, g_orig_protect);
    if (!g_on || (uint32_t)r != 0 || !readable(size, 8)) return;
    uint64_t n;
    memcpy(&n, (const void *)(uintptr_t)size, 8);
    if (n && n < (1u << 24) && readable(plain, (size_t)n))
        grpctrace_data((const void *)(uintptr_t)self, 1, (const uint8_t *)(uintptr_t)plain, (size_t)n, plat_ms());
}

// tsi_result unprotect(self, const uint8_t *frames, size_t *frames_size, uint8_t *plain, size_t *plain_size
// [in: room, out: written]): plain[0..*plain_size) is what the server sent
static void hook_unprotect(Cpu *c) {
    uint64_t self = c->x[0], plain = c->x[3], size = c->x[4];
    uint64_t r = guesthook_original(c, g_orig_unprotect);
    if (!g_on || (uint32_t)r != 0 || !readable(size, 8)) return;
    uint64_t n;
    memcpy(&n, (const void *)(uintptr_t)size, 8);
    if (n && n < (1u << 24) && readable(plain, (size_t)n)) {
        uint8_t *bytes = (uint8_t *)(uintptr_t)plain;
        grpctrace_data((const void *)(uintptr_t)self, 0, bytes, (size_t)n, plat_ms());   // logs what the server sent
        // before the game reads it: Nextendo's Room ID name, fixed (grpctrace.h)
        if (grpctrace_fix_alias(bytes, (size_t)n))
            mkwmp_log("grpc: Room ID name \"gameSessionShortAliases\" from the server corrected to \"GameSessionShortAliases\" "
                      "(the game aborts on it otherwise)");
    }
}

int grpc_install(const struct game_addrs *a) {
    static int tried;
    if (tried) return 0;
    tried = 1;
    if (!a || !a->tsi_vtable) {
        mkwmp_log("grpc: this game build has no addresses for the online-call log (1.8.0 and 1.9.0 only)");
        return 0;
    }
    if (!game_guard_grpc(a)) {
        mkwmp_log("grpc: guard mismatch: the online-call log is off");
        return 0;
    }
    char v[8] = "";
    int every = plat_getenv("MKWMP_TRACE_EDGES", v, sizeof v) && !strcmp(v, "1");
    grpctrace_init(line, every);
    // protect first: a response is only matched to a request the log has seen
    if (!guesthook_vtable(a->tsi_vtable, a->tsi_slot_protect, hook_protect, &g_orig_protect) ||
        !guesthook_vtable(a->tsi_vtable, a->tsi_slot_unprotect, hook_unprotect, &g_orig_unprotect)) {
        mkwmp_log("grpc: the TLS frame protector could not be hooked: the online-call log is off");
        return 0;
    }
    plat_xchg(&g_on, 1);
    mkwmp_log("grpc: online calls are logged when they fail or get no answer in 10 s%s",
              every ? "; Debug mode: every call with its time" : "");
    return 1;
}
