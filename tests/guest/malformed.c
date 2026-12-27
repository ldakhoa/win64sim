// SPDX-License-Identifier: GPL-3.0-or-later
#include "entry.h"

int main(void) {
    word m[32], type;
    const word task = port(-28, 0, 0, 0, 0);
    const word receiver = port(-26, 0, 0, 0, 0);
    CHECK(!port(-21, task, receiver, receiver, 20), 151);
    address base;
    CHECK(!allocate_vm(task, VM_PAGE, &base), 152);
    header(m, 0x80000014, INBOX, 0, 801, 2);
    m[1] = 56;
    descriptor(m + 7, receiver, 17);
    put64(m + 10, base + VM_PAGE - 4);
    m[12] = 0x01000100;
    m[13] = 8;
    CHECK(message(m, 1, 56, 0, 0, 0) == 0x1000000c, 153);
    m[13] = 4;
    m[12] |= 1;
    CHECK(message(m, 1, 56, 0, 0, 0) == 0x1000000f, 154);
    m[12] = 0x01000000;
    CHECK(message(m, 1, 52, 0, 0, 0) == 0x10000010, 155);
    m[1] = 52;
    descriptor(m + 10, receiver, 17);
    CHECK(message(m, 1, 52, 0, 0, 0) == 0x1000000a, 156);
    CHECK(!port(-76, task, receiver, (address)&type, 0) && type == 0x30000, 157);
    CHECK(message(m, 0x102, 0, 128, INBOX, 0) == 0x10004003, 158);
    CHECK(!release_vm(task, base, VM_PAGE), 159);
    CHECK(trap(-10, task, (address)PAGE + VM_PAGE - 4, 1, 1, 0, 0, 0, 0) == 1, 160);
    PAGE[1] = type;
    return 0;
}
