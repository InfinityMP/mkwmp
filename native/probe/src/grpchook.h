// The game's online calls in the mod's log (grpctrace.h): the plaintext of its gRPC's TLS, read at the SSL frame
// protector's protect / unprotect (gRPC 1.38's tsi, game 1.8.0: research/docs/GRPC-CALLS-1.8.0.md). Those two are
// reached through the protector's vtable, so an address override sees every call (SSL_write / SSL_read themselves
// are direct calls the plugin API cannot see). Read only: nothing of the game's is changed.
#pragma once
#include "gameaddrs.h"

// Hook protect / unprotect of the build (1 installed; logged either way). Failed calls are logged for every player;
// in Debug mode (MKWMP_TRACE_EDGES=1) every call. Call once the game's code is loaded, while hooks can still go in.
int grpc_install(const struct game_addrs *a);
