// SPDX-License-Identifier: GPL-3.0-or-later
#include "entry.h"

int main(void) {
    const word task = port(-28, 0, 0, 0, 0), reply = port(-26, 0, 0, 0, 0);
    word m[32], entry;
    address base, length;
    CHECK(!allocate_vm(task, VM_PAGE, &base), 211);
    CHECK(!make_entry(task, reply, 0, base, VM_PAGE, 3, &entry, &length), 212);
    volatile word* p = data_at(base);
    p[4095] = PAGE[0];
    header(m, 0x80000014, INBOX, 0, 811, 1);
    m[1] = 44;
    put64(m + 7, base + VM_PAGE - 4);
    m[9] = 0x01000000; // PHYSICAL_COPY
    m[10] = 4;
    CHECK(!message(m, 1, 44, 0, 0, 0), 213);
    p[4095] += 7;

    // Sending to the task and receiving from a different port in the
    // same Mach call installs the shared view and the physical copy.
    map_request(m, task, reply, entry, 0, length, 1, 0, 3);
    CHECK(!message(m, 3, 100, 128, INBOX, 0), 214);
    CHECK(m[0] == 0x80001100 && m[5] == 811 && m[6] == 1, 215);
    CHECK(m[9] == 0x01000000 && m[10] == 4, 216);
    const address physical = get64(m + 7);
    CHECK(!message(m, 2, 0, 128, reply, 0), 217);
    CHECK(m[0] == 0x1200 && m[1] == 44 && m[5] == 4911 && !m[8], 218);
    const address alias = get64(m + 9);
    CHECK(alias && physical && alias != physical && alias != base && physical != base, 219);
    CHECK(data_at(physical)[0] == PAGE[0] && data_at(alias)[4095] == PAGE[0] + 7, 220);
    data_at(physical)[0] += 9;
    data_at(alias)[4095] += 6;
    CHECK(p[4095] == PAGE[0] + 13, 221);
    PAGE[1] = data_at(physical)[0];
    PAGE[2] = p[4095];
    CHECK(!release_vm(task, physical, 4) && !release_vm(task, alias, length), 222);
    CHECK(!release_vm(task, base, length) && !port(-18, task, entry, 0, 0), 223);

    // An empty OOL region must copy out a null pointer, with no new map.
    header(m, 0x80000014, INBOX, 0, 812, 1);
    m[1] = 44;
    put64(m + 7, base);
    m[9] = 0x01000100;
    m[10] = 0;
    CHECK(!message(m, 3, 44, 128, INBOX, 0), 224);
    CHECK(!get64(m + 7) && m[9] == 0x01000101 && !m[10], 225);
    return 0;
}
