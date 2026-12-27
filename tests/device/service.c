// SPDX-License-Identifier: GPL-3.0-or-later
#include "../guest/bootstrap.h"

#ifdef SCALE_SERVICE
#define OWN SCALE
#define OTHER ECHO
static word answer(word n) { return 3 * n; }
#else
#define OWN ECHO
#define OTHER SCALE
static word answer(word n) { return n + 13; }
#endif

int main(void) {
    const word task = port(-28, 0, 0, 0, 0), reply = port(-26, 0, 0, 0, 0);
    word bp, service, unused, packet[72];
    CHECK(!get_bootstrap(task, reply, &bp) && bp, 41);
    CHECK(bootstrap_call(bp, reply, CHECK_IN, OTHER, &unused) == NOT_PRIVILEGED, 42);
    CHECK(!bootstrap_call(bp, reply, CHECK_IN, OWN, &service) && service, 43);
    CHECK(!message(packet, AUDIT | 2, 0, sizeof packet, service, 0), 44);
    CHECK(packet[0] == 0x1112 && packet[1] == 28 && packet[2] && packet[3] == service &&
          audit_pid(packet) == 2 && packet[9] == 0, 45);
    const word op = packet[5], once = packet[2], arg = packet[6];
    CHECK(op == 901 || op == 902 || op == 903, 46);
    // Give the client a one-shot release right. It can now queue the next
    // request before the old job returns its backed receive right.
    header(packet, op == 901 ? 0x1512 : 18, once, op == 901 ? reply : 0,
           op + 100, answer(arg));
    CHECK(!message(packet, 1, 28, 0, 0, 0), 47);
    if (op == 901) {
        CHECK(!message(packet, AUDIT | 2, 0, sizeof packet, reply, 0), 48);
        CHECK(packet[5] == 910 && packet[6] == arg && audit_pid(packet) == 2, 49);
    }
    return 0;
}
