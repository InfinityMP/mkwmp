// See nx_crypto.h. SHA-256 as FIPS 180-4 writes it (sections 4.1.2, 4.2.2, 5.3.3, 6.2), one block at a time.
#include "nx_crypto.h"

#include "../plat.h"

#include <string.h>

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static uint32_t rotr(uint32_t x, int n) { return x >> n | x << (32 - n); }

static void block(uint32_t h[8], const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ w[i - 15] >> 3;
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ w[i - 2] >> 10;
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += hh;
}

void nx_sha256(const void *data, size_t n, uint8_t out[32]) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const uint8_t *p = data;
    size_t left = n;
    for (; left >= 64; p += 64, left -= 64) block(h, p);
    uint8_t tail[128] = {0};   // what is left, 0x80, zeros, the length in bits (big endian) at the end of a block
    if (left) memcpy(tail, p, left);
    tail[left] = 0x80;
    size_t blocks = left < 56 ? 1 : 2;
    uint64_t bits = (uint64_t)n * 8;
    for (int i = 0; i < 8; i++) tail[blocks * 64 - 1 - (size_t)i] = (uint8_t)(bits >> (8 * i));
    for (size_t i = 0; i < blocks; i++) block(h, tail + i * 64);
    for (int i = 0; i < 8; i++)
        out[i * 4] = (uint8_t)(h[i] >> 24), out[i * 4 + 1] = (uint8_t)(h[i] >> 16), out[i * 4 + 2] = (uint8_t)(h[i] >> 8),
        out[i * 4 + 3] = (uint8_t)h[i];
    nx_wipe(tail, sizeof tail);   // a hashed secret (a verifier) does not stay on the stack
}

void nx_sha256_hex(const void *data, size_t n, char *out, int chars) {
    static const char kHex[] = "0123456789abcdef";
    uint8_t d[32];
    nx_sha256(data, n, d);
    if (chars > 64) chars = 64;
    for (int i = 0; i < chars; i++) out[i] = kHex[(d[i / 2] >> (i % 2 ? 0 : 4)) & 15];
    out[chars < 0 ? 0 : chars] = 0;
}

size_t nx_b64url(const void *data, size_t n, char *out, size_t cap) {
    static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    const uint8_t *in = data;
    size_t need = n / 3 * 4 + (n % 3 ? n % 3 + 1 : 0);
    if (need >= cap) {
        if (cap) out[0] = 0;
        return 0;
    }
    size_t k = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[k++] = kB64[v >> 18];
        out[k++] = kB64[(v >> 12) & 63];
        if (i + 1 < n) out[k++] = kB64[(v >> 6) & 63];
        if (i + 2 < n) out[k++] = kB64[v & 63];
    }
    out[k] = 0;
    return k;
}

int nx_pkce_verifier(char out[NX_PKCE_VERIFIER]) {
    uint8_t raw[32];
    out[0] = 0;
    if (!plat_random(raw, sizeof raw)) return 0;
    nx_b64url(raw, sizeof raw, out, NX_PKCE_VERIFIER);
    nx_wipe(raw, sizeof raw);
    return 1;
}

void nx_pkce_challenge(const char *verifier, char out[NX_PKCE_CHALLENGE]) {
    uint8_t d[32];
    nx_sha256(verifier, strlen(verifier), d);
    nx_b64url(d, sizeof d, out, NX_PKCE_CHALLENGE);
}

int nx_pkce_state(char out[NX_PKCE_STATE]) {
    uint8_t raw[16];
    out[0] = 0;
    if (!plat_random(raw, sizeof raw)) return 0;
    nx_b64url(raw, sizeof raw, out, NX_PKCE_STATE);
    return 1;
}

int nx_same_text(const char *a, const char *b) {
    size_t na = strlen(a), nb = strlen(b);
    unsigned diff = na != nb;
    for (size_t i = 0; i < na; i++) diff |= (unsigned)(a[i] ^ b[nb ? i % nb : 0]) & (nb ? 0xffu : 0u);
    return !diff;
}

void nx_wipe(void *p, size_t n) {
    volatile unsigned char *v = p;
    while (n--) *v++ = 0;
}
