// SPDX-License-Identifier: GPL-3.0-or-later
#include "entry.h"

int main(void) {
    const word task = port(-28, 0, 0, 0, 0), reply = port(-26, 0, 0, 0, 0);
    word m[32], bootstrap, type, name, entry;
    address base, length;
    CHECK(port(-76, task, PEER, (address)&type, 0) == 15, 161);
    CHECK(!get_bootstrap(task, reply, &bootstrap) && bootstrap && bootstrap != PEER, 162);
    CHECK(!set_bootstrap(task, reply, 0), 163);
    CHECK(!get_bootstrap(task, reply, &name) && !name, 164);
    CHECK(!set_bootstrap(task, reply, bootstrap) && !port(-18, task, bootstrap, 0, 0), 165);
    CHECK(!get_bootstrap(task, reply, &name) && name && name != bootstrap, 166);
    header(m, 0x1513, name, reply, 700, SERVICE_NAME);
    CHECK(!message(m, 3, 28, 128, reply, 0), 167);
    CHECK(m[0] == 0x80001200 && m[1] == 40 && !m[2] && m[3] == reply && m[5] == 701, 168);
    const word service = m[7];
    CHECK(m[6] == 1 && service && service != name && m[9] == (17 << 16), 169);
    CHECK(!port(-76, task, service, (address)&type, 0) && type == 0x10000, 170);
    CHECK(!allocate_vm(task, VM_PAGE * 2, &base), 171);
    volatile word* data = data_at(base);
    data[0] = PAGE[0];
    data[4095] = PAGE[0] + 1;
    data[4096] = PAGE[0] + 2;
    data[8191] = PAGE[0] + 3;
    CHECK(!make_entry(task, reply, 0, base, VM_PAGE * 2, 3, &entry, &length), 172);
    CHECK(length == VM_PAGE * 2, 173);
    // One message carries a moved named entry, a two-page snapshot, and
    // a send-once acknowledgement. All three have different lifetimes.
    header(m, 0x80000013, service, 0, 702, 3);
    m[1] = 68;
    descriptor(m + 7, entry, 17);
    put64(m + 10, base);
    m[12] = 0x01000100;
    m[13] = (word)length;
    descriptor(m + 14, reply, 21);
    CHECK(!message(m, 1, 68, 0, 0, 0), 174);
    CHECK(port(-76, task, entry, (address)&type, 0) == 15, 175);
    data[0] += 10;
    // The service reads the shared view only after this second message.
    header(m, 19, service, 0, 703, 0);
    CHECK(!message(m, 1, 28, 0, 0, 0), 176);
    CHECK(!message(m, 2, 0, 128, reply, 0), 177);
    CHECK(m[0] == 0x1200 && m[5] == 704 && m[6] == PAGE[0] + 23, 178);
    CHECK(data[4096] == m[6] && data[8191] == PAGE[0] + 3, 179);
    PAGE[3] = data[4096];
    CHECK(!release_vm(task, base, length), 180);
    return 0;
}
