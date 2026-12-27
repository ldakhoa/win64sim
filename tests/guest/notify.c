// SPDX-License-Identifier: GPL-3.0-or-later
#include "bootstrap.h"

int main(void) {
    const word task = port(-28, 0, 0, 0, 0);
    const word name = new_receive(task), observer = new_receive(task);
    word previous, type, m[24];
    CHECK(name && observer, 111);
    // An invalid previous-right pointer must fail before the registration
    // is made. A later cancellation returns an actual send-once name.
    CHECK(trap(-77, task, name, 72, 0, observer, 21, (address)PAGE + VM_PAGE - 2, 0) == 1, 112);
    CHECK(trap(-77, task, name, 69, 1, observer, 21, (address)&previous, 0) == 18, 113);
    CHECK(!watch_port(task, name, 72, observer), 114);
    CHECK(!trap(-77, task, name, 72, 0, 0, 18, (address)&previous, 0) && previous, 115);
    CHECK(!port(-76, task, previous, (address)&type, 0) && type == 0x40000, 116);
    CHECK(!port(-18, task, previous, 0, 0), 117);
    CHECK(!message(m, AUDIT | 2, 0, sizeof m, observer, 0) && m[5] == 71 && !audit_pid(m), 118);
    PAGE[1] = m[5];
    CHECK(!port(-21, task, name, name, 20), 119);
    CHECK(!watch_port(task, name, 72, observer), 120);
    CHECK(!port(-19, task, name, 1, ~0u), 121);
    CHECK(!message(m, AUDIT | 2, 0, sizeof m, observer, 0) && m[5] == 72 && m[8] == name, 122);
    PAGE[2] = m[5];
    CHECK(watch_port(task, name, 72, observer) == 4, 123);
    CHECK(!trap(-77, task, name, 72, 1, observer, 21, (address)&previous, 0) && !previous, 124);
    CHECK(!message(m, AUDIT | 2, 0, sizeof m, observer, 0) && m[5] == 72 && m[8] == name, 125);
    for (word i = 0; i < 3; ++i) CHECK(!port(-18, task, name, 0, 0), 126);
    CHECK(port(-76, task, name, (address)&type, 0) == 15, 127);
    const word deleted = new_receive(task);
    CHECK(!watch_port(task, deleted, 72, observer), 128);
    CHECK(!port(-19, task, deleted, 1, ~0u), 129);
    CHECK(!message(m, AUDIT | 2, 0, sizeof m, observer, 0) && m[5] == 65 && m[8] == deleted, 130);
    PAGE[3] = m[5];
    CHECK(message(m, 0x102, 0, sizeof m, observer, 0) == 0x10004003, 131);
    return 0;
}
