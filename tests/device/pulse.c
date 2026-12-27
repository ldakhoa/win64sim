// SPDX-License-Identifier: GPL-3.0-or-later
// A long-lived checked-in service. The home process must round-trip a
// new challenge through both jobs before it can present another frame.
#include "../guest/bootstrap.h"
#include "../runtime/kernel.h"

#ifdef SCALE_SERVICE
#define OWN SCALE
#define OTHER ECHO
static word answer(word n) { return n * 3; }
#else
#define OWN ECHO
#define OTHER SCALE
static word answer(word n) { return n + 13; }
#endif

int main(void) {
    const word task = task_self_trap(), reply = port(-26, 0, 0, 0, 0);
    word bp, service, unused, packet[72];
    CHECK(!get_bootstrap(task, reply, &bp) && bp, 41);
    CHECK(bootstrap_call(bp, reply, CHECK_IN, OTHER, &unused) == NOT_PRIVILEGED, 42);
    CHECK(!bootstrap_call(bp, reply, CHECK_IN, OWN, &service) && service, 43);
    for (;;) {
        CHECK(!message(packet, AUDIT | 2, 0, sizeof packet, service, 0), 44);
        CHECK(packet[0] == 0x1112 && packet[1] == 28 && packet[2] && packet[3] == service &&
              audit_pid(packet) == 2, 45);
        const word op = packet[5], once = packet[2], arg = packet[6];
        CHECK(op == 920 || op == 929, 46);
        header(packet, 18, once, 0, op + 100, answer(arg));
        CHECK(!message(packet, 1, 28, 0, 0, 0), 47);
        if (op == 929) return 0;
    }
}
