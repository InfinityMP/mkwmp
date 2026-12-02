// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// mbedTLS's configuration for the built-in (PS5) build (build_builtin.py: MBEDTLS_CONFIG_FILE): the library's default
// set, with what the console does not have taken out and its entropy taken from the console's generator.
#ifndef MKWMP_MBEDTLS_CONFIG_H
#define MKWMP_MBEDTLS_CONFIG_H

#include "mbedtls/mbedtls_config.h"   // the default set, as mbedTLS ships it

// Entropy: no /dev/urandom or getrandom asked; mbedtls_hardware_poll (plat_tls_mbedtls.c) gives plat_random's bytes,
// the system's generator (arc4random_buf).
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT

// Keys are wiped by the mod's own mbedtls_platform_zeroize (plat_tls_mbedtls.c), not explicit_bzero
#define MBEDTLS_PLATFORM_ZEROIZE_ALT

// Several threads make TLS connections at once (the seat client, the friends' poll, the sign-in, the ghost transfers),
// and TLS 1.3 keeps its keys in PSA's global key store: it must be locked.
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_PTHREAD

// Not used, and each reaches the file system or the system's own facilities: sockets are the mod's (plat_net.h), the
// trust roots are compiled in, no key is stored.
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_FS_IO
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C

#endif
