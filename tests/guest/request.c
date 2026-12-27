// SPDX-License-Identifier: GPL-3.0-or-later
#include "mach.h"

int main(void) {
    word reply = port(-26, 0, 0, 0, 0);
    CHECK(reply && reply != INBOX && reply != PEER, 81);
    word msg[12], seed = PAGE[0];
    PAGE[1] = seed + 9;
    header(msg, 0x1513, PEER, reply, 500, seed + 9); // COPY_SEND + MAKE_SEND_ONCE
    CHECK(message(msg, 3, 28, 36, reply, 0) == 0, 82);
    CHECK(msg[0] == 0x1200 && msg[2] == 0 && msg[3] == reply && !msg[4], 83);
    PAGE[3] = msg[5];
    if (msg[5] == 71) { // MACH_NOTIFY_SEND_ONCE
        CHECK(msg[1] == 24 && !msg[6] && msg[7] == 8 && !PAGE[2], 84);
        word task = port(-28, 0, 0, 0, 0), type;
        CHECK(port(-76, task, PEER, (address)&type, 0) == 0 && type == 0x100000, 85);
        header(msg, 19, PEER, 0, 502, seed);
        CHECK(message(msg, 1, 28, 0, 0, 0) == 0x10000003, 86);
        CHECK(port(-18, task, PEER, 0, 0) == 0, 87);
    } else {
        CHECK(msg[5] == 501 && msg[1] == 28 && !msg[7] && msg[8] == 8, 88);
        CHECK(msg[6] == seed + 22 && PAGE[2] == msg[6], 89);
    }
    return 0;
}
