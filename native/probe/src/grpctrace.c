// The game's online calls, read from its gRPC's TLS plaintext: see grpctrace.h.
#include "grpctrace.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- HPACK's tables (RFC 7541 appendices A and B; generated from python-hpack, which our test server uses) ----
static const struct { uint32_t code; uint8_t bits; } kHuff[257] = {
    {0x1ff8, 13}, {0x7fffd8, 23}, {0xfffffe2, 28}, {0xfffffe3, 28}, {0xfffffe4, 28}, {0xfffffe5, 28},
    {0xfffffe6, 28}, {0xfffffe7, 28}, {0xfffffe8, 28}, {0xffffea, 24}, {0x3ffffffc, 30}, {0xfffffe9, 28},
    {0xfffffea, 28}, {0x3ffffffd, 30}, {0xfffffeb, 28}, {0xfffffec, 28}, {0xfffffed, 28}, {0xfffffee, 28},
    {0xfffffef, 28}, {0xffffff0, 28}, {0xffffff1, 28}, {0xffffff2, 28}, {0x3ffffffe, 30}, {0xffffff3, 28},
    {0xffffff4, 28}, {0xffffff5, 28}, {0xffffff6, 28}, {0xffffff7, 28}, {0xffffff8, 28}, {0xffffff9, 28},
    {0xffffffa, 28}, {0xffffffb, 28}, {0x14, 6}, {0x3f8, 10}, {0x3f9, 10}, {0xffa, 12},
    {0x1ff9, 13}, {0x15, 6}, {0xf8, 8}, {0x7fa, 11}, {0x3fa, 10}, {0x3fb, 10},
    {0xf9, 8}, {0x7fb, 11}, {0xfa, 8}, {0x16, 6}, {0x17, 6}, {0x18, 6},
    {0x0, 5}, {0x1, 5}, {0x2, 5}, {0x19, 6}, {0x1a, 6}, {0x1b, 6},
    {0x1c, 6}, {0x1d, 6}, {0x1e, 6}, {0x1f, 6}, {0x5c, 7}, {0xfb, 8},
    {0x7ffc, 15}, {0x20, 6}, {0xffb, 12}, {0x3fc, 10}, {0x1ffa, 13}, {0x21, 6},
    {0x5d, 7}, {0x5e, 7}, {0x5f, 7}, {0x60, 7}, {0x61, 7}, {0x62, 7},
    {0x63, 7}, {0x64, 7}, {0x65, 7}, {0x66, 7}, {0x67, 7}, {0x68, 7},
    {0x69, 7}, {0x6a, 7}, {0x6b, 7}, {0x6c, 7}, {0x6d, 7}, {0x6e, 7},
    {0x6f, 7}, {0x70, 7}, {0x71, 7}, {0x72, 7}, {0xfc, 8}, {0x73, 7},
    {0xfd, 8}, {0x1ffb, 13}, {0x7fff0, 19}, {0x1ffc, 13}, {0x3ffc, 14}, {0x22, 6},
    {0x7ffd, 15}, {0x3, 5}, {0x23, 6}, {0x4, 5}, {0x24, 6}, {0x5, 5},
    {0x25, 6}, {0x26, 6}, {0x27, 6}, {0x6, 5}, {0x74, 7}, {0x75, 7},
    {0x28, 6}, {0x29, 6}, {0x2a, 6}, {0x7, 5}, {0x2b, 6}, {0x76, 7},
    {0x2c, 6}, {0x8, 5}, {0x9, 5}, {0x2d, 6}, {0x77, 7}, {0x78, 7},
    {0x79, 7}, {0x7a, 7}, {0x7b, 7}, {0x7ffe, 15}, {0x7fc, 11}, {0x3ffd, 14},
    {0x1ffd, 13}, {0xffffffc, 28}, {0xfffe6, 20}, {0x3fffd2, 22}, {0xfffe7, 20}, {0xfffe8, 20},
    {0x3fffd3, 22}, {0x3fffd4, 22}, {0x3fffd5, 22}, {0x7fffd9, 23}, {0x3fffd6, 22}, {0x7fffda, 23},
    {0x7fffdb, 23}, {0x7fffdc, 23}, {0x7fffdd, 23}, {0x7fffde, 23}, {0xffffeb, 24}, {0x7fffdf, 23},
    {0xffffec, 24}, {0xffffed, 24}, {0x3fffd7, 22}, {0x7fffe0, 23}, {0xffffee, 24}, {0x7fffe1, 23},
    {0x7fffe2, 23}, {0x7fffe3, 23}, {0x7fffe4, 23}, {0x1fffdc, 21}, {0x3fffd8, 22}, {0x7fffe5, 23},
    {0x3fffd9, 22}, {0x7fffe6, 23}, {0x7fffe7, 23}, {0xffffef, 24}, {0x3fffda, 22}, {0x1fffdd, 21},
    {0xfffe9, 20}, {0x3fffdb, 22}, {0x3fffdc, 22}, {0x7fffe8, 23}, {0x7fffe9, 23}, {0x1fffde, 21},
    {0x7fffea, 23}, {0x3fffdd, 22}, {0x3fffde, 22}, {0xfffff0, 24}, {0x1fffdf, 21}, {0x3fffdf, 22},
    {0x7fffeb, 23}, {0x7fffec, 23}, {0x1fffe0, 21}, {0x1fffe1, 21}, {0x3fffe0, 22}, {0x1fffe2, 21},
    {0x7fffed, 23}, {0x3fffe1, 22}, {0x7fffee, 23}, {0x7fffef, 23}, {0xfffea, 20}, {0x3fffe2, 22},
    {0x3fffe3, 22}, {0x3fffe4, 22}, {0x7ffff0, 23}, {0x3fffe5, 22}, {0x3fffe6, 22}, {0x7ffff1, 23},
    {0x3ffffe0, 26}, {0x3ffffe1, 26}, {0xfffeb, 20}, {0x7fff1, 19}, {0x3fffe7, 22}, {0x7ffff2, 23},
    {0x3fffe8, 22}, {0x1ffffec, 25}, {0x3ffffe2, 26}, {0x3ffffe3, 26}, {0x3ffffe4, 26}, {0x7ffffde, 27},
    {0x7ffffdf, 27}, {0x3ffffe5, 26}, {0xfffff1, 24}, {0x1ffffed, 25}, {0x7fff2, 19}, {0x1fffe3, 21},
    {0x3ffffe6, 26}, {0x7ffffe0, 27}, {0x7ffffe1, 27}, {0x3ffffe7, 26}, {0x7ffffe2, 27}, {0xfffff2, 24},
    {0x1fffe4, 21}, {0x1fffe5, 21}, {0x3ffffe8, 26}, {0x3ffffe9, 26}, {0xffffffd, 28}, {0x7ffffe3, 27},
    {0x7ffffe4, 27}, {0x7ffffe5, 27}, {0xfffec, 20}, {0xfffff3, 24}, {0xfffed, 20}, {0x1fffe6, 21},
    {0x3fffe9, 22}, {0x1fffe7, 21}, {0x1fffe8, 21}, {0x7ffff3, 23}, {0x3fffea, 22}, {0x3fffeb, 22},
    {0x1ffffee, 25}, {0x1ffffef, 25}, {0xfffff4, 24}, {0xfffff5, 24}, {0x3ffffea, 26}, {0x7ffff4, 23},
    {0x3ffffeb, 26}, {0x7ffffe6, 27}, {0x3ffffec, 26}, {0x3ffffed, 26}, {0x7ffffe7, 27}, {0x7ffffe8, 27},
    {0x7ffffe9, 27}, {0x7ffffea, 27}, {0x7ffffeb, 27}, {0xffffffe, 28}, {0x7ffffec, 27}, {0x7ffffed, 27},
    {0x7ffffee, 27}, {0x7ffffef, 27}, {0x7fffff0, 27}, {0x3ffffee, 26}, {0x3fffffff, 30},
};
static const struct { const char *name, *value; } kStatic[61] = {
    {":authority", ""},
    {":method", "GET"},
    {":method", "POST"},
    {":path", "/"},
    {":path", "/index.html"},
    {":scheme", "http"},
    {":scheme", "https"},
    {":status", "200"},
    {":status", "204"},
    {":status", "206"},
    {":status", "304"},
    {":status", "400"},
    {":status", "404"},
    {":status", "500"},
    {"accept-charset", ""},
    {"accept-encoding", "gzip, deflate"},
    {"accept-language", ""},
    {"accept-ranges", ""},
    {"accept", ""},
    {"access-control-allow-origin", ""},
    {"age", ""},
    {"allow", ""},
    {"authorization", ""},
    {"cache-control", ""},
    {"content-disposition", ""},
    {"content-encoding", ""},
    {"content-language", ""},
    {"content-length", ""},
    {"content-location", ""},
    {"content-range", ""},
    {"content-type", ""},
    {"cookie", ""},
    {"date", ""},
    {"etag", ""},
    {"expect", ""},
    {"expires", ""},
    {"from", ""},
    {"host", ""},
    {"if-match", ""},
    {"if-modified-since", ""},
    {"if-none-match", ""},
    {"if-range", ""},
    {"if-unmodified-since", ""},
    {"last-modified", ""},
    {"link", ""},
    {"location", ""},
    {"max-forwards", ""},
    {"proxy-authenticate", ""},
    {"proxy-authorization", ""},
    {"range", ""},
    {"referer", ""},
    {"refresh", ""},
    {"retry-after", ""},
    {"server", ""},
    {"set-cookie", ""},
    {"strict-transport-security", ""},
    {"transfer-encoding", ""},
    {"user-agent", ""},
    {"vary", ""},
    {"via", ""},
    {"www-authenticate", ""},
};

// The Huffman code as a tree: g_tree[node][bit] > 0 is the next node, < 0 is -(symbol + 1), 0 is no code.
static int16_t g_tree[2 * 257][2];
static int g_nodes;

static void huff_build(void) {
    if (g_nodes) return;
    g_nodes = 1;
    for (int s = 0; s < 257; s++) {
        int node = 0;
        for (int b = kHuff[s].bits - 1; b >= 0; b--) {
            int bit = (int)((kHuff[s].code >> b) & 1);
            if (b == 0) {
                g_tree[node][bit] = (int16_t)-(s + 1);
            } else {
                if (g_tree[node][bit] <= 0) g_tree[node][bit] = (int16_t)g_nodes++;
                node = g_tree[node][bit];
            }
        }
    }
}

// Decodes into out (at most cap bytes); returns the whole decoded length (it may be over cap), -1 when invalid.
int grpctrace_huffman(const uint8_t *in, size_t n, char *out, size_t cap) {
    huff_build();
    size_t k = 0;
    int node = 0, depth = 0;
    for (size_t i = 0; i < n; i++) {
        for (int b = 7; b >= 0; b--) {
            int child = g_tree[node][(in[i] >> b) & 1];
            if (child == 0) return -1;
            depth++;
            if (child < 0) {
                int sym = -child - 1;
                if (sym == 256) return -1;   // EOS in a string is an error
                if (k < cap) out[k] = (char)sym;
                k++;
                node = 0;
                depth = 0;
            } else {
                node = child;
            }
        }
    }
    if (depth > 7) return -1;   // more padding than one byte's worth
    return (int)k;
}

// ---- HPACK decoding ----
enum { STR_CAP = 255, HP_ENTRIES = 256, HP_MAX_SIZE = 65536 };

typedef struct {
    char *name, *value;   // as far as STR_CAP; size counts their whole length
    uint32_t size;
} HpEntry;

typedef struct {
    HpEntry e[HP_ENTRIES];   // a ring: the newest at head - 1
    int count, head;
    uint32_t size, max;
} HpTable;

static void hp_evict(HpTable *t, uint32_t room) {
    while (t->count > 0 && (t->size + room > t->max || t->count == HP_ENTRIES)) {
        HpEntry *old = &t->e[(t->head - t->count + HP_ENTRIES) % HP_ENTRIES];
        t->size -= old->size;
        free(old->name);
        free(old->value);
        old->name = old->value = NULL;
        t->count--;
    }
}

static void hp_free(HpTable *t) {
    t->max = 0;
    hp_evict(t, 0);
    t->size = 0;
    t->max = 4096;
}

static char *dup_str(const char *s) {
    size_t n = strlen(s);
    char *d = malloc(n + 1);
    if (d) memcpy(d, s, n + 1);
    return d;
}

static void hp_insert(HpTable *t, const char *name, const char *value, uint32_t size) {
    if (size > t->max) {   // larger than the table: it empties the table and is not kept
        hp_evict(t, t->max + 1);
        return;
    }
    hp_evict(t, size);
    if (t->count == HP_ENTRIES) return;
    HpEntry *e = &t->e[t->head];
    e->name = dup_str(name);
    e->value = dup_str(value);
    e->size = size;
    t->head = (t->head + 1) % HP_ENTRIES;
    t->count++;
    t->size += size;
}

// Index i (1-based, static then dynamic): 0 when it names nothing.
static int hp_get(const HpTable *t, uint32_t i, const char **name, const char **value) {
    if (i >= 1 && i <= 61) {
        *name = kStatic[i - 1].name;
        *value = kStatic[i - 1].value;
        return 1;
    }
    uint32_t d = i - 62;
    if (i < 62 || d >= (uint32_t)t->count) return 0;
    const HpEntry *e = &t->e[(t->head - 1 - (int)d + 2 * HP_ENTRIES) % HP_ENTRIES];
    *name = e->name ? e->name : "";
    *value = e->value ? e->value : "";
    return 1;
}

static int hp_int(const uint8_t **p, const uint8_t *end, int prefix, uint32_t *out) {
    if (*p >= end) return 0;
    uint32_t max = (1u << prefix) - 1, v = **p & max;
    (*p)++;
    if (v < max) {
        *out = v;
        return 1;
    }
    for (int shift = 0; shift <= 21; shift += 7) {
        if (*p >= end) return 0;
        uint8_t b = **p;
        (*p)++;
        v += (uint32_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) {
            *out = v;
            return 1;
        }
    }
    return 0;
}

// A string literal into out (NUL-terminated, at most STR_CAP); *full is its whole length.
static int hp_str(const uint8_t **p, const uint8_t *end, char *out, uint32_t *full) {
    if (*p >= end) return 0;
    int huff = **p & 0x80;
    uint32_t n;
    if (!hp_int(p, end, 7, &n) || n > (uint32_t)(end - *p)) return 0;
    if (huff) {
        int k = grpctrace_huffman(*p, n, out, STR_CAP);
        if (k < 0) return 0;
        *full = (uint32_t)k;
        out[k < STR_CAP ? k : STR_CAP] = 0;
    } else {
        uint32_t k = n < STR_CAP ? n : STR_CAP;
        memcpy(out, *p, k);
        out[k] = 0;
        *full = n;
    }
    *p += n;
    return 1;
}

typedef void (*HeaderFn)(void *ctx, const char *name, const char *value);

// One header block; 0 when it cannot be decoded (the table is then out of step: the direction stops).
static int hp_block(HpTable *t, const uint8_t *p, size_t n, HeaderFn fn, void *ctx) {
    const uint8_t *end = p + n;
    char name[STR_CAP + 1], value[STR_CAP + 1];
    while (p < end) {
        uint8_t b = *p;
        uint32_t idx;
        const char *sn, *sv;
        if (b & 0x80) {   // indexed
            if (!hp_int(&p, end, 7, &idx) || !hp_get(t, idx, &sn, &sv)) return 0;
            fn(ctx, sn, sv);
        } else if ((b & 0xe0) == 0x20) {   // dynamic table size update
            if (!hp_int(&p, end, 5, &idx) || idx > HP_MAX_SIZE) return 0;
            t->max = idx;
            hp_evict(t, 0);
        } else {   // a literal: with incremental indexing (01), without (0000) or never indexed (0001)
            int incidx = (b & 0xc0) == 0x40;
            uint32_t name_len, value_len;
            if (!hp_int(&p, end, incidx ? 6 : 4, &idx)) return 0;
            if (idx) {
                if (!hp_get(t, idx, &sn, &sv)) return 0;
                snprintf(name, sizeof name, "%s", sn);
                name_len = (uint32_t)strlen(name);
            } else if (!hp_str(&p, end, name, &name_len)) {
                return 0;
            }
            if (!hp_str(&p, end, value, &value_len)) return 0;
            if (incidx) hp_insert(t, name, value, 32 + name_len + value_len);
            fn(ctx, name, value);
        }
    }
    return 1;
}

// ---- HTTP/2 frames and the calls ----
enum { F_DATA = 0, F_HEADERS = 1, F_RST = 3, F_GOAWAY = 7, F_CONT = 9 };
enum { FL_END_STREAM = 1, FL_END_HEADERS = 4, FL_PADDED = 8, FL_PRIORITY = 0x20 };
enum { CONNS = 8, CALLS = 64, KEEP_MAX = 1 << 20, BODY_MAX = 4096, STALL_MS = 10000, PATH_CAP = 128 };

typedef struct {
    int seen;                 // bytes seen (the client preface is looked for at 0)
    int preface;              // preface bytes still to skip
    uint8_t hdr[9];
    int hdr_have;
    uint32_t need;            // payload bytes left of the current frame
    uint32_t len, stream;
    uint8_t type, flags;
    int keep;                 // the payload is kept (else skipped)
    uint8_t *buf;
    uint32_t buf_len, buf_cap;
    uint8_t *blk;             // a header block across HEADERS + CONTINUATION
    uint32_t blk_len, blk_cap, blk_stream;
    int blk_end_stream, in_block;
    HpTable hp;
    int broken;
} Dir;

typedef struct {
    uint32_t stream;
    char path[PATH_CAP];
    uint64_t start;
    int answered, warned, used;
    int body;   // the answer's message is logged (show_body)
} Call;

// Calls whose answer is logged: the Room ID (GameSessionShortAlias). Its name must be
// "tenants/<t>/GameSessionShortAliases/<id>": the game aborts on anything else that is not empty (1.8.0 0x1507f60).
static int show_body(const char *path) {
    size_t n = strlen(path);
    static const char tail[] = "GameSessionShortAlias";
    return n >= sizeof tail - 1 && !strcmp(path + n - (sizeof tail - 1), tail);
}

typedef struct {
    const void *key;
    uint64_t last_use;
    Dir dir[2];   // [1] = out (the game's requests), [0] = in
    Call calls[CALLS];
} Conn;

static Conn g_conns[CONNS];
static atomic_flag g_lock = ATOMIC_FLAG_INIT;
static GrpcTraceLog g_log;
static int g_every;
static uint64_t g_last_tick;
static int g_version_refused;   // grpctrace_version_refused

static void lock(void) { while (atomic_flag_test_and_set_explicit(&g_lock, memory_order_acquire)) {} }
static void unlock(void) { atomic_flag_clear_explicit(&g_lock, memory_order_release); }

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
    if (!g_log) return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    g_log(line);
}

static const char *grpc_name(int s) {
    static const char *const k[] = {"OK", "CANCELLED", "UNKNOWN", "INVALID_ARGUMENT", "DEADLINE_EXCEEDED", "NOT_FOUND",
                                    "ALREADY_EXISTS", "PERMISSION_DENIED", "RESOURCE_EXHAUSTED", "FAILED_PRECONDITION",
                                    "ABORTED", "OUT_OF_RANGE", "UNIMPLEMENTED", "INTERNAL", "UNAVAILABLE", "DATA_LOSS",
                                    "UNAUTHENTICATED"};
    return s >= 0 && s <= 16 ? k[s] : "?";
}

static const char *h2_name(uint32_t c) {
    static const char *const k[] = {"NO_ERROR", "PROTOCOL_ERROR", "INTERNAL_ERROR", "FLOW_CONTROL_ERROR", "SETTINGS_TIMEOUT",
                                    "STREAM_CLOSED", "FRAME_SIZE_ERROR", "REFUSED_STREAM", "CANCEL", "COMPRESSION_ERROR",
                                    "CONNECT_ERROR", "ENHANCE_YOUR_CALM", "INADEQUATE_SECURITY", "HTTP_1_1_REQUIRED"};
    return c <= 13 ? k[c] : "?";
}

static void dir_free(Dir *d) {
    free(d->buf);
    free(d->blk);
    hp_free(&d->hp);
    memset(d, 0, sizeof *d);
    d->hp.max = 4096;
}

static Conn *conn_for(const void *key, uint64_t now) {
    Conn *free_one = NULL, *oldest = NULL;
    for (int i = 0; i < CONNS; i++) {
        Conn *c = &g_conns[i];
        if (c->key == key) {
            c->last_use = now;
            return c;
        }
        if (!c->key && !free_one) free_one = c;
        if (!oldest || c->last_use < oldest->last_use) oldest = c;
    }
    Conn *c = free_one ? free_one : oldest;
    dir_free(&c->dir[0]);
    dir_free(&c->dir[1]);
    memset(c->calls, 0, sizeof c->calls);
    c->key = key;
    c->last_use = now;
    return c;
}

static Call *call_find(Conn *c, uint32_t stream) {
    for (int i = 0; i < CALLS; i++)
        if (c->calls[i].used && c->calls[i].stream == stream) return &c->calls[i];
    return NULL;
}

static void call_start(Conn *c, uint32_t stream, const char *path, uint64_t now) {
    Call *slot = call_find(c, stream);
    for (int i = 0; i < CALLS && !slot; i++)
        if (!c->calls[i].used) slot = &c->calls[i];
    if (!slot) {   // full: the oldest goes
        slot = &c->calls[0];
        for (int i = 1; i < CALLS; i++)
            if (c->calls[i].start < slot->start) slot = &c->calls[i];
    }
    memset(slot, 0, sizeof *slot);
    slot->used = 1;
    slot->stream = stream;
    slot->start = now;
    snprintf(slot->path, sizeof slot->path, "%s", path);
    slot->body = show_body(slot->path);
}

// The call on stream ends: ok (grpc-status 0), else how it failed (what). Unknown streams fail as "?".
static void call_end(Conn *c, uint32_t stream, int ok, const char *what, uint64_t now) {
    Call *call = call_find(c, stream);
    unsigned long long ms = call ? (unsigned long long)(now - call->start) : 0;
    const char *path = call ? call->path : "?";
    if (!ok) {
        if (call) say("grpc: %s failed: %s after %llu ms", path, what, ms);
        else say("grpc: a call on stream %u failed: %s", stream, what);
    } else if (g_every || (call && call->warned)) {
        say("grpc: %s ok in %llu ms", path, ms);
    }
    if (call) call->used = 0;
}

typedef struct {
    char path[PATH_CAP];
    int status;          // :status, -1 when absent
    int grpc;            // grpc-status, -1 when absent
    char message[161];
} Heads;

static void heads_fn(void *ctx, const char *name, const char *value) {
    Heads *h = ctx;
    if (!strcmp(name, ":path")) snprintf(h->path, sizeof h->path, "%s", value);
    else if (!strcmp(name, ":status")) h->status = atoi(value);
    else if (!strcmp(name, "grpc-status")) h->grpc = atoi(value);
    else if (!strcmp(name, "grpc-message")) {
        // percent-encoded (gRPC's rule); shown printable only
        size_t k = 0;
        for (const char *s = value; *s && k < sizeof h->message - 1; s++) {
            int ch = (unsigned char)*s;
            if (ch == '%' && s[1] && s[2]) {
                char hex[3] = {s[1], s[2], 0};
                ch = (int)strtol(hex, NULL, 16);
                s += 2;
            }
            h->message[k++] = ch >= 0x20 && ch < 0x7f && ch != '"' ? (char)ch : '?';
        }
        h->message[k] = 0;
    }
}

static void on_block(Conn *c, int out, Dir *d, uint64_t now) {
    Heads h = {{0}, -1, -1, {0}};
    if (!hp_block(&d->hp, d->blk, d->blk_len, heads_fn, &h)) {
        d->broken = 1;
        if (g_every) say("grpc: the %s headers of a connection could not be read: its calls are no longer followed", out ? "game's" : "server's");
        return;
    }
    uint32_t stream = d->blk_stream;
    if (out) {
        if (h.path[0]) call_start(c, stream, h.path, now);
        return;
    }
    char what[256];
    if (h.grpc >= 0) {
        if (h.grpc == 0) {
            call_end(c, stream, 1, "", now);
        } else {
            if (h.grpc == 9 && strstr(h.message, "game version mismatch")) g_version_refused = 1;
            snprintf(what, sizeof what, "status %d (%s)%s%s%s", h.grpc, grpc_name(h.grpc), h.message[0] ? " \"" : "",
                     h.message, h.message[0] ? "\"" : "");
            call_end(c, stream, 0, what, now);
        }
    } else if (h.status >= 0 && h.status != 200) {
        snprintf(what, sizeof what, "HTTP status %d", h.status);
        call_end(c, stream, 0, what, now);
    } else if (d->blk_end_stream) {
        call_end(c, stream, 0, "ended without a status", now);
    } else {
        Call *call = call_find(c, stream);
        if (call) call->answered = 1;
    }
}

static int append(uint8_t **buf, uint32_t *len, uint32_t *cap, const uint8_t *p, uint32_t n) {
    if (*len + n > KEEP_MAX) return 0;
    if (*len + n > *cap) {
        uint32_t want = *cap ? *cap : 1024;
        while (want < *len + n) want *= 2;
        uint8_t *grown = realloc(*buf, want);
        if (!grown) return 0;
        *buf = grown;
        *cap = want;
    }
    memcpy(*buf + *len, p, n);
    *len += n;
    return 1;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static int pb_varint(const uint8_t **p, const uint8_t *end, uint64_t *v) {
    *v = 0;
    for (int shift = 0; shift < 64 && *p < end; shift += 7) {
        uint8_t b = *(*p)++;
        *v |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) return 1;
    }
    return 0;
}

// A string field shown printable, quoted, at most 120 characters ("(none)" when absent).
static void pb_show(char *out, size_t cap, const uint8_t *s, size_t n, int present) {
    if (!present) {
        snprintf(out, cap, "(none)");
        return;
    }
    size_t k = 0;
    if (k + 1 < cap) out[k++] = '"';
    for (size_t i = 0; i < n && i < 120 && k + 2 < cap; i++)
        out[k++] = s[i] >= 0x20 && s[i] < 0x7f && s[i] != '"' ? (char)s[i] : '?';
    if (n > 120 && k + 4 < cap) out[k++] = '.', out[k++] = '.', out[k++] = '.';
    if (k + 1 < cap) out[k++] = '"';
    out[k] = 0;
}

// One DATA frame of a show_body call's answer: a gRPC message (1 byte compressed, 4 bytes length, the protobuf)
// whose fields 1 and 2 are strings (GameSessionShortAlias: name, game session).
static void on_body(Call *call, const uint8_t *p, uint32_t n, uint8_t flags) {
    if (flags & FL_PADDED) {
        if (n < 1 || p[0] >= n) return;
        n -= 1u + p[0];
        p++;
    }
    if (n == 0) return;
    if (n < 5 || p[0] != 0 || be32(p + 1) != n - 5) {
        say("grpc: %s answered %u bytes that are not one whole uncompressed message", call->path, n);
        return;
    }
    const uint8_t *q = p + 5, *end = p + n, *f1 = NULL, *f2 = NULL;
    size_t n1 = 0, n2 = 0;
    while (q < end) {
        uint64_t key, len;
        if (!pb_varint(&q, end, &key)) break;
        int wt = (int)(key & 7);
        if (wt == 0) {
            if (!pb_varint(&q, end, &len)) break;
        } else if (wt == 1 || wt == 5) {
            if ((size_t)(end - q) < (wt == 1 ? 8u : 4u)) break;
            q += wt == 1 ? 8 : 4;
        } else if (wt == 2) {
            if (!pb_varint(&q, end, &len) || len > (uint64_t)(end - q)) break;
            if ((key >> 3) == 1) f1 = q, n1 = (size_t)len;
            else if ((key >> 3) == 2) f2 = q, n2 = (size_t)len;
            q += len;
        } else {
            break;
        }
    }
    char s1[160], s2[160];
    pb_show(s1, sizeof s1, f1, n1, f1 != NULL);
    pb_show(s2, sizeof s2, f2, n2, f2 != NULL);
    say("grpc: %s answered name=%s game_session=%s%s", call->path, s1, s2, q < end ? " (the rest did not parse)" : "");
}

static void on_frame(Conn *c, int out, Dir *d, uint64_t now) {
    const uint8_t *p = d->buf;
    uint32_t n = d->buf_len;
    switch (d->type) {
    case F_HEADERS:
    case F_CONT: {
        if (d->type == F_HEADERS) {
            uint32_t pad = 0;
            if (d->flags & FL_PADDED) {
                if (n < 1) { d->broken = 1; return; }
                pad = p[0];
                p++;
                n--;
            }
            if (d->flags & FL_PRIORITY) {
                if (n < 5) { d->broken = 1; return; }
                p += 5;
                n -= 5;
            }
            if (pad > n) { d->broken = 1; return; }
            n -= pad;
            d->blk_len = 0;
            d->blk_stream = d->stream;
            d->blk_end_stream = d->flags & FL_END_STREAM;
            d->in_block = 1;
        } else if (!d->in_block || d->stream != d->blk_stream) {
            d->broken = 1;
            return;
        }
        if (!append(&d->blk, &d->blk_len, &d->blk_cap, p, n)) { d->broken = 1; return; }
        if (d->flags & FL_END_HEADERS) {
            d->in_block = 0;
            on_block(c, out, d, now);
        }
        break;
    }
    case F_RST:
        if (n >= 4) {
            uint32_t code = be32(p);
            char what[96];
            snprintf(what, sizeof what, out ? "the game cancelled it (%s)" : "the server reset it (%s)", h2_name(code));
            if (call_find(c, d->stream) || code != 0) call_end(c, d->stream, 0, what, now);
        }
        break;
    case F_GOAWAY:
        if (n >= 8 && !out) {
            uint32_t last = be32(p) & 0x7fffffff, code = be32(p + 4);
            if (code != 0 || g_every) say("grpc: the server closed the connection (GOAWAY %s, last stream %u)", h2_name(code), last);
            for (int i = 0; i < CALLS; i++)
                if (c->calls[i].used && c->calls[i].stream > last)
                    call_end(c, c->calls[i].stream, 0, "refused: the server closed the connection (GOAWAY)", now);
        }
        break;
    case F_DATA: {
        Call *call = out ? NULL : call_find(c, d->stream);
        if (call && call->body) on_body(call, p, n, d->flags);
        if (!out && (d->flags & FL_END_STREAM)) call_end(c, d->stream, 0, "ended without a status", now);
        break;
    }
    default:
        break;
    }
}

static void feed(Conn *c, int out, const uint8_t *buf, size_t n, uint64_t now) {
    Dir *d = &c->dir[out];
    while (n > 0 && !d->broken) {
        if (d->seen == 0 && out && buf[0] == 'P') d->preface = 24;   // the client preface, "PRI * HTTP/2.0..."
        if (d->preface > 0) {
            size_t k = n < (size_t)d->preface ? n : (size_t)d->preface;
            d->preface -= (int)k;
            d->seen += (int)k;
            buf += k;
            n -= k;
            continue;
        }
        if (d->seen < 1 << 30) d->seen++;   // only "not the first byte" matters
        if (d->need == 0 && d->hdr_have < 9) {
            d->hdr[d->hdr_have++] = *buf++;
            n--;
            if (d->hdr_have < 9) continue;
            d->len = (uint32_t)d->hdr[0] << 16 | (uint32_t)d->hdr[1] << 8 | d->hdr[2];
            d->type = d->hdr[3];
            d->flags = d->hdr[4];
            d->stream = be32(d->hdr + 5) & 0x7fffffff;
            if (d->len > (1u << 24) - 1 || d->type > 9) { d->broken = 1; return; }
            d->keep = (d->type == F_HEADERS || d->type == F_CONT || d->type == F_RST || d->type == F_GOAWAY) && d->len <= KEEP_MAX;
            if (d->type == F_DATA && !out && d->len <= BODY_MAX) {
                Call *call = call_find(c, d->stream);
                d->keep = call && call->body;
            }
            d->buf_len = 0;
            d->need = d->len;
            // a kept DATA frame ends its call in on_frame, after its message was logged
            if (d->type == F_DATA && !out && !d->keep && (d->flags & FL_END_STREAM))
                call_end(c, d->stream, 0, "ended without a status", now);
            if (d->need == 0) {
                d->hdr_have = 0;
                if (d->keep) on_frame(c, out, d, now);
            }
            continue;
        }
        size_t k = n < d->need ? n : d->need;
        if (d->keep && !append(&d->buf, &d->buf_len, &d->buf_cap, buf, (uint32_t)k)) { d->broken = 1; return; }
        d->need -= (uint32_t)k;
        buf += k;
        n -= k;
        if (d->need == 0) {
            d->hdr_have = 0;
            if (d->keep) on_frame(c, out, d, now);
        }
    }
}

static void tick_locked(uint64_t now) {
    g_last_tick = now;
    for (int i = 0; i < CONNS; i++) {
        Conn *c = &g_conns[i];
        if (!c->key) continue;
        for (int k = 0; k < CALLS; k++) {
            Call *call = &c->calls[k];
            if (call->used && !call->answered && !call->warned && now - call->start >= STALL_MS) {
                call->warned = 1;
                say("grpc: %s has had no answer for %llu s", call->path, (unsigned long long)((now - call->start) / 1000));
            }
        }
    }
}

void grpctrace_init(GrpcTraceLog log, int every_call) {
    lock();
    huff_build();
    g_log = log;
    g_every = every_call;
    unlock();
}

void grpctrace_data(const void *conn, int out, const uint8_t *buf, size_t n, uint64_t now_ms) {
    if (!conn || !buf || !n) return;
    lock();
    feed(conn_for(conn, now_ms), out ? 1 : 0, buf, n, now_ms);
    if (now_ms - g_last_tick >= 1000) tick_locked(now_ms);
    unlock();
}

int grpctrace_fix_alias(uint8_t *buf, size_t n) {
    static const char want[] = "/gameSessionShortAliases/";
    const size_t k = sizeof want - 1;
    int fixed = 0;
    for (size_t i = 0; buf && i + k <= n; i++) {
        if (buf[i] == '/' && buf[i + 1] == 'g' && !memcmp(buf + i, want, k)) {
            buf[i + 1] = 'G';
            fixed++;
            i += k - 1;
        }
    }
    return fixed;
}

int grpctrace_version_refused(void) {
    lock();
    int r = g_version_refused;
    g_version_refused = 0;
    unlock();
    return r;
}

void grpctrace_tick(uint64_t now_ms) {
    lock();
    tick_locked(now_ms);
    unlock();
}

void grpctrace_reset(void) {
    lock();
    for (int i = 0; i < CONNS; i++) {
        dir_free(&g_conns[i].dir[0]);
        dir_free(&g_conns[i].dir[1]);
        memset(&g_conns[i], 0, sizeof g_conns[i]);
        g_conns[i].dir[0].hp.max = g_conns[i].dir[1].hp.max = 4096;
    }
    g_last_tick = 0;
    g_version_refused = 0;
    unlock();
}
