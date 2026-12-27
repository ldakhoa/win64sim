// SPDX-License-Identifier: GPL-3.0-or-later
#include "mach.h"

int main(void) {
    word msg[12], type;
    CHECK(message(msg, 2, 0, 36, INBOX, 0) == 0, 61);
    CHECK(msg[0] == 0x1112 && msg[1] == 28 && msg[3] == INBOX && msg[5] == 500, 62);
    CHECK(msg[6] == PAGE[0] + 9 && msg[6] == PAGE[1], 63);
    word once = msg[2], task = port(-28, 0, 0, 0, 0);
    CHECK(once && once != INBOX && once != PEER, 64);
    CHECK(port(-76, task, once, (address)&type, 0) == 0 && type == 0x40000, 65);
    // Hold the translated reply right while the supervisor either cancels
    // this receive or terminates this process. The sender stays blocked.
    CHECK(message(msg, 2, 0, 36, INBOX, 0) == 0x10004005, 66);
    PAGE[2] = PAGE[1] + 13;
    header(msg, 18, once, 0, 501, PAGE[2]);
    CHECK(message(msg, 1, 28, 0, 0, 0) == 0, 67);
    CHECK(message(msg, 1, 28, 0, 0, 0) == 0x10000003, 68);
    CHECK(port(-76, task, once, (address)&type, 0) == 15, 69);
    return 0;
}
