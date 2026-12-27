// SPDX-License-Identifier: GPL-3.0-or-later
#include "mach.h"

int main(void) {
    word task = port(-28, 0, 0, 0, 0), reply = port(-26, 0, 0, 0, 0);
    word msg[12], count = 0;
    // Send ourselves a reply right, then fill the server's node pool on
    // unrelated ports. Each ordinary queue holds at most five messages.
    header(msg, 0x1514, INBOX, reply, 600, PAGE[0]);
    CHECK(message(msg, 3, 28, 36, INBOX, 0) == 0, 131);
    CHECK(msg[0] == 0x1112 && msg[2] && msg[6] == PAGE[0], 132);
    word once = msg[2];
    for (word n = 0; n < 51; ++n) {
        word name = port(-26, 0, 0, 0, 0);
        CHECK(name && name != reply, 133);
        for (word i = 0; i < 5; ++i) {
            header(msg, 20, name, 0, 601, count);
            CHECK(message(msg, 0x11, 28, 0, 0, 0) == 0, 134);
            ++count;
        }
    }
    PAGE[1] = count;
    header(msg, 20, INBOX, 0, 602, count);
    CHECK(message(msg, 0x11, 28, 0, 0, 0) == 0x10000004, 135);
    CHECK(port(-18, task, once, 0, 0) == 0, 136);
    CHECK(message(msg, 0x102, 0, 32, reply, 0) == 0, 137);
    CHECK(msg[0] == 0x1200 && msg[1] == 24 && msg[3] == reply && msg[5] == 71, 138);
    CHECK(!msg[6] && msg[7] == 8, 139);
    PAGE[2] = msg[5];
    header(msg, 20, INBOX, 0, 603, count);
    CHECK(message(msg, 0x11, 28, 0, 0, 0) == 0, 140);
    // Leave all 256 ordinary messages queued for process teardown.
    return 0;
}
