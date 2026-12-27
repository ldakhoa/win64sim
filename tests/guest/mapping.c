// SPDX-License-Identifier: GPL-3.0-or-later
#include "entry.h"

int main(void) {
    const word task = port(-28, 0, 0, 0, 0), reply = port(-26, 0, 0, 0, 0);
    address source, view, snapshot, length;
    word entry, child, type;
    CHECK(task && reply, 101);
    CHECK(allocate_vm(task, 0, &source) == 4, 102);
    CHECK(allocate_vm(task, (1UL << 32) + VM_PAGE, &source) == 4, 103);
    CHECK(!allocate_vm(task, 2 * VM_PAGE, &source) && source > 0xffffffffUL, 104);
    CHECK(!(source & (VM_PAGE - 1)) && release_vm(task, source, VM_PAGE) == 4, 105);
    volatile word* p = data_at(source);
    CHECK(!p[0] && !p[8191], 106);
    p[0] = PAGE[0];
    p[4095] = PAGE[0] + 5;
    p[4096] = PAGE[0] + 6;
    // Like Darling's memory-entry-reshare test, drop and recreate the
    // named entry while the original range remains live.
    for (word i = 0; i < 3; ++i) {
        CHECK(!make_entry(task, reply, 0, source, VM_PAGE, 3, &entry, &length), 107);
        CHECK(length == VM_PAGE && !map_entry(task, reply, entry, 0, length, 1, 0, 3, &view), 108);
        CHECK(!port(-18, task, entry, 0, 0), 109);
        CHECK(port(-76, task, entry, (address)&type, 0) == 15, 110);
        volatile word* alias = data_at(view);
        CHECK(view != source && alias[0] == PAGE[0] + i, 111);
        alias[0] += 1;
        p[42] = i + 10;
        CHECK(p[0] == PAGE[0] + i + 1 && alias[42] == i + 10, 112);
        CHECK(!release_vm(task, view, length), 113);
    }
    PAGE[1] = p[0];
    CHECK(!make_entry(task, reply, 0, source + VM_PAGE - 4, 8, DATA_ADDR | 3, &entry, &length), 114);
    CHECK(length == VM_PAGE + 4, 115);
    CHECK(!make_entry(task, reply, entry, 4, 4, DATA_ADDR | 1, &child, &length), 116);
    CHECK(length == VM_PAGE && !port(-18, task, entry, 0, 0), 117);
    CHECK(map_entry(task, reply, child, 0, 4, 1, 0, 3, &view) == 2, 118);
    CHECK(map_entry(task, reply, child, ~0UL, 4, 1, 0, 1, &view) == 4, 119);
    CHECK(!map_entry(task, reply, child, 0, 4, DATA_ADDR | 1, 0, 1, &view), 120);
    CHECK(!map_entry(task, reply, child, 0, 4, 1, 1, 1, &snapshot), 121);
    CHECK(!port(-18, task, child, 0, 0), 122);
    p[4096] += 7;
    CHECK(data_at(view)[0] == p[4096] && data_at(snapshot)[0] == PAGE[0] + 6, 123);
    CHECK(!release_vm(task, source, 2 * VM_PAGE), 124);
    CHECK(release_vm(task, source, VM_PAGE) == 1, 125);
    PAGE[2] = data_at(view)[0];
    PAGE[3] = data_at(snapshot)[0];
    CHECK(!release_vm(task, view, 4) && !release_vm(task, snapshot, 4), 126);
    CHECK(!make_entry(task, reply, 0, 0, 13, NAMED_CREATE | 3, &entry, &length), 127);
    CHECK(length == VM_PAGE && !map_entry(task, reply, entry, 4, 4, DATA_ADDR | 1, 0, 3, &view), 128);
    CHECK((view & (VM_PAGE - 1)) == 4 && data_at(view)[0] == 0, 129);
    data_at(view)[0] = 0x7ead;
    CHECK(!port(-18, task, entry, 0, 0) && !release_vm(task, view, 4), 130);
    return 0;
}
