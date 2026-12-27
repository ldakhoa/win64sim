// SPDX-License-Identifier: GPL-3.0-or-later
#include "mach.h"

int main(void) {
    word task = port(-28, 0, 0, 0, 0), name = 0, type = 0;
    CHECK(task && task == port(-28, 0, 0, 0, 0), 101);
    CHECK(port(-16, 0, 1, (address)&name, 0) == 16 && !name, 102);
    const address edge = (address)PAGE + 16382;
    CHECK(port(-16, task, 1, edge, 0) == 1, 103);
    CHECK(port(-16, task, 1, (address)&name, 0) == 0 && name != INBOX, 104);
    CHECK(port(-76, task, name, (address)&type, 0) == 0 && type == 0x20000, 105);
    CHECK(port(-18, task, name, 0, 0) == 17, 106);
    CHECK(port(-21, task, name, name, 20) == 0, 107);
    CHECK(port(-76, task, name, (address)&type, 0) == 0 && type == 0x30000, 108);
    word msg[12], result[12];
    CHECK(message((word*)edge, 1, 28, 0, 0, 0) == 0x10000002, 109);
    CHECK(message((word*)edge, 2, 0, 36, name, 0) == 0x10004008, 110);
    CHECK(message(msg, 0x102, 0, 36, name, 0) == 0x10004003, 111);
    for (word i = 0; i < 5; ++i) {
        header(msg, 19, name, 0, i, 60 + i);
        CHECK(message(msg, 1, 28, 0, 0, 0) == 0, 112);
    }
    CHECK(message(msg, 0x11, 28, 0, 0, 0) == 0x10000004, 113);
    msg[1] = 0;
    CHECK(message(msg, 6, 0, 24, name, 0) == 0x10004004 && msg[1] == 28, 114);
    for (word i = 0; i < 5; ++i) {
        CHECK(message(msg, 0x1000002, 0, 40, name, 0) == 0, 115);
        CHECK(msg[0] == 0x1100 && msg[1] == 28 && !msg[2] && msg[3] == name, 116);
        CHECK(msg[5] == i && msg[6] == 60 + i, 117);
        CHECK(msg[7] == 0 && msg[8] == 12 && msg[9] == i, 118);
    }
    // Overwrite must leave the send buffer intact and copy only the reply.
    header(msg, 19, name, 0, 200, PAGE[0]);
    result[9] = 0x1234;
    CHECK(trap(-32, (address)msg, 3, 28, 36, name, 0, 0, (address)result) == 0, 119);
    CHECK(msg[0] == 19 && result[0] == 0x1100 && result[6] == PAGE[0], 120);
    CHECK(result[7] == 0 && result[8] == 8 && result[9] == 0x1234, 121);
    CHECK(message(msg, 0x102, 0, 36, name, 5) == 0x10004003, 122);
    CHECK(port(-19, task, name, 1, (word)-1) == 0, 123);
    CHECK(port(-76, task, name, (address)&type, 0) == 0 && type == 0x100000, 124);
    CHECK(message(msg, 1, 28, 0, 0, 0) == 0x10000003, 125);
    CHECK(port(-18, task, name, 0, 0) == 0, 126);
    CHECK(port(-76, task, name, (address)&type, 0) == 15, 127);
    PAGE[1] = name;
    return 0;
}
