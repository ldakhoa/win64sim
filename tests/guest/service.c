// SPDX-License-Identifier: GPL-3.0-or-later
#include "entry.h"

int main(void) {
    const word task = port(-28, 0, 0, 0, 0), reply = port(-26, 0, 0, 0, 0);
    const word service = port(-26, 0, 0, 0, 0), seed = PAGE[0];
    const word orphan = seed & 0x10000;
    word m[32], type;
    CHECK(port(-76, task, PEER, (address)&type, 0) == 15, 181);
    CHECK(!message(m, 2, 0, 128, INBOX, 0), 182);
    CHECK(m[0] == 0x1112 && m[5] == 700 && m[6] == SERVICE_NAME, 183);
    const word once = m[2];
    header(m, 0x80000012, once, 0, 701, 1);
    m[1] = 40;
    descriptor(m + 7, service, 20);
    CHECK(!message(m, 1, 40, 0, 0, 0), 184);
    // The orphan fixture is resumed only after the sender has exited,
    // before the service has taken either queued message.
    if (orphan) CHECK(message(m, 2, 0, 128, INBOX, 0) == 0x10004005, 185);
    CHECK(message(m, 6, 0, 44, service, 0) == 0x10004004 && m[1] == 68, 186);
    CHECK(!message(m, 2, 0, 128, service, 0), 187);
    CHECK(m[0] == 0x80001100 && m[1] == 68 && m[5] == 702 && m[6] == 3, 188);
    const word entry = m[7], ack = m[14];
    const address snapshot = get64(m + 10);
    CHECK(entry && m[9] == (17 << 16) && m[12] == 0x01000101 && m[13] == VM_PAGE * 2, 189);
    CHECK(m[16] == (18 << 16) && (orphan ? ack == ~0u : (ack && ack != ~0u)), 190);
    CHECK(!port(-76, task, entry, (address)&type, 0) && type == 0x10000, 191);
    CHECK(!message(m, 2, 0, 128, service, 0) && m[5] == 703, 192);
    address shared;
    CHECK(!map_entry(task, reply, entry, 0, VM_PAGE * 2, 1, 0, 3, &shared), 193);
    CHECK(shared != snapshot && !port(-18, task, entry, 0, 0), 194);
    volatile word* data = data_at(shared);
    volatile word* copy = data_at(snapshot);
    CHECK(data[0] == seed + 10 && copy[0] == seed, 195);
    CHECK(data[4095] == seed + 1 && copy[4095] == seed + 1, 196);
    CHECK(data[4096] == seed + 2 && copy[4096] == seed + 2, 197);
    CHECK(data[8191] == seed + 3 && copy[8191] == seed + 3, 198);
    data[4096] += 21;
    copy[8191] += 42;
    CHECK(data[8191] == seed + 3 && copy[4096] == seed + 2, 199);
    PAGE[1] = data[0];
    PAGE[2] = copy[8191];
    if (!orphan) {
        header(m, 18, ack, 0, 704, data[4096]);
        CHECK(!message(m, 1, 28, 0, 0, 0), 200);
        CHECK(message(m, 1, 28, 0, 0, 0) == 0x10000003, 201);
    }
    CHECK(!release_vm(task, shared, VM_PAGE * 2), 202);
    CHECK(!release_vm(task, snapshot, VM_PAGE * 2), 203);
    return 0;
}
