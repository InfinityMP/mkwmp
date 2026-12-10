// What the game's NAT check got (natcheck.c), without sockets: the clock and the datagrams are the test's.
//
//   $zig = "C:\Users\alcmo\tools\zig-x86_64-windows-0.15.2\zig.exe"; $s = "native\probe\src"; $n = "npln\mod-core\src"
//   & $zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra -Werror -I$n -o scratch\test_natcheck.exe `
//       native\probe\tests\test_natcheck.c $s\natcheck.c
//   scratch\test_natcheck.exe
#undef NDEBUG   // -O2 defines it: the checks are asserts
#include "../src/natcheck.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void probe(unsigned kind, unsigned local, uint64_t now) {
    uint8_t b[16] = {0, 0, 0, (uint8_t)kind};
    natcheck_sent(b, local, 1, now);
}
// The server's answer (rust/gateway/src/nat.rs): the kind, the public port and the public address.
static void reply(unsigned kind, unsigned local, unsigned port, unsigned host, uint64_t now) {
    uint8_t b[16] = {0, 0, 0, (uint8_t)kind, 0, 0, (uint8_t)(port >> 8), (uint8_t)port, 203, 0, 113, (uint8_t)host};
    natcheck_received(b, local, now);
}
// One join as issue #46 shows it: four sockets 4 s apart, the four kinds on each.
static uint64_t join(uint64_t t, int answered) {
    for (unsigned s = 0; s < 4; s++, t += 4000) {
        for (unsigned k = 100; k < 104; k++) probe(k == 100 ? 0 : k, 50000 + s, t);
        if (answered)
            for (unsigned k = 101; k < 104; k++) reply(k, 50000 + s, s ? 61000 + s : 50000, 7, t + 30);
    }
    return t;   // 4 s after the last probe
}

int main(void) {
    NatRun r;
    char line[480];
    assert(!natcheck_take(1000, &r));

    // no reply at all: the error ends the check, and the network is to blame
    uint64_t t = join(10000, 0);
    assert(!natcheck_take(t, &r));                     // 4 s between sockets do not end it
    natcheck_error(t + 1000);
    natcheck_error(t + 1001);                          // the event again: the same failure
    assert(natcheck_take(t + 1200, &r) && r.failed && r.nsock == 4 && natcheck_unanswered(&r));
    assert(!natcheck_take(t + 60000, &r));             // taken once
    natcheck_text(&r, line, sizeof line);
    puts(line);
    assert(!strcmp(line, "failed (2318-0201): 16 probes (kind 0 x4, kind 101 x4, kind 102 x4, kind 103 x4) from 4 ports in 12.0 s; "
                         "no reply at all"));

    // answered and failed all the same: never the network's fault
    t = join(100000, 1);
    natcheck_error(t);
    assert(natcheck_take(t, &r) && r.failed && !natcheck_unanswered(&r));
    natcheck_text(&r, line, sizeof line);
    puts(line);
    assert(strstr(line, "; 12 replies (kind 101 x4, kind 102 x4, kind 103 x4) on 4 of 4 ports; public address steady; "
                        "public port same as the local one on 1, changed between replies on 0"));
    assert(!strstr(line, "203.0.113") && !strstr(line, "61001"));   // the player's public address stays out

    // a join that works: over when the probes stop, nothing to blame
    t = join(200000, 1);
    assert(!natcheck_take(t, &r) && natcheck_take(t + NATCHECK_QUIET_MS, &r) && !r.failed && !natcheck_unanswered(&r));
    // unanswered but the game went on: logged, not blamed; the error that comes late still belongs to it, once
    t = join(300000, 0);
    assert(natcheck_take(t + NATCHECK_QUIET_MS, &r) && !r.failed && !natcheck_unanswered(&r));
    natcheck_error(t + 10000);
    assert(natcheck_take(t + 10001, &r) && natcheck_unanswered(&r));
    natcheck_error(t + 10002);
    assert(!natcheck_take(t + 10003, &r));
    // an error long after the last check, or without any, is not a check's
    t = join(400000, 0);
    assert(natcheck_take(t + NATCHECK_QUIET_MS, &r));
    natcheck_error(t + NATCHECK_LATE_MS + 1);
    assert(!natcheck_take(t + 60000, &r));

    // the public address and port changing between replies; a refused send; what is no probe or reply
    probe(101, 50000, 500000);
    uint8_t b[16] = {0, 0, 0, 102};
    natcheck_sent(b, 50000, 0, 500010);
    reply(101, 50000, 61000, 7, 500020);
    reply(102, 50000, 61001, 8, 500030);
    reply(104, 50000, 1, 1, 500040);
    b[0] = 1;
    natcheck_sent(b, 50001, 1, 500050);
    natcheck_received(b, 50001, 500050);
    natcheck_error(500100);
    assert(natcheck_take(500100, &r) && r.nsock == 1 && r.send_failed == 1 && r.got[1] == 1 && r.got[2] == 1);
    natcheck_text(&r, line, sizeof line);
    puts(line);
    assert(strstr(line, "1 more not sent") && strstr(line, "address CHANGED") && strstr(line, "between replies on 1"));

    // a kind 0 alone (no server has to answer it) and a reply with no check going on start nothing
    probe(0, 50000, 600000);
    reply(101, 50000, 61000, 7, 600001);
    natcheck_error(600002);
    assert(!natcheck_take(700000, &r));
    // more sockets than it tells apart, and a line that does not fit
    for (unsigned s = 0; s < 20; s++) probe(101, 40000 + s, 800000 + s);
    natcheck_error(800100);
    assert(natcheck_take(800100, &r) && r.nsock == NATCHECK_SOCKETS && r.sent[1] == 20);
    char tiny[12];
    natcheck_text(&r, tiny, sizeof tiny);
    assert(strlen(tiny) == sizeof tiny - 1);
    puts("natcheck: ok");
    return 0;
}
