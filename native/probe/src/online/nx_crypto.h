// The small primitives the mod's own sign-in needs (docs/native-ui/PHASE3-MOD-ONLINE.md, section 4.3): SHA-256,
// base64url, and PKCE (RFC 7636, S256) over the system's random bytes (plat.h plat_random). All written here from
// the standards (FIPS 180-4, RFC 4648 section 5, RFC 7636): no third party's code. Pure but for the two functions
// that draw random bytes.
#ifndef MKWMP_NX_CRYPTO_H
#define MKWMP_NX_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

void nx_sha256(const void *data, size_t n, uint8_t out[32]);
// The first `chars` (at most 64) lowercase hex digits of SHA-256(data); out holds chars + 1.
void nx_sha256_hex(const void *data, size_t n, char *out, int chars);

// base64url without padding. Returns the length written (out is NUL-terminated), 0 when cap is too small.
size_t nx_b64url(const void *data, size_t n, char *out, size_t cap);

enum { NX_PKCE_VERIFIER = 44, NX_PKCE_CHALLENGE = 44, NX_PKCE_STATE = 23 };   // buffer sizes, with the NUL
// 43 characters of [A-Za-z0-9-_]: 32 random bytes. 0 when the system gave no random bytes (no sign-in then).
int nx_pkce_verifier(char out[NX_PKCE_VERIFIER]);
// The S256 challenge of a verifier: base64url(SHA-256(ASCII(verifier))).
void nx_pkce_challenge(const char *verifier, char out[NX_PKCE_CHALLENGE]);
// The value that ties the browser's answer to one sign-in: 22 characters, 128 random bits. 0 as above.
int nx_pkce_state(char out[NX_PKCE_STATE]);

// 1 when the two texts are the same, in a time that depends on their lengths only.
int nx_same_text(const char *a, const char *b);
// Overwrites n bytes in a way the compiler keeps.
void nx_wipe(void *p, size_t n);

#endif
