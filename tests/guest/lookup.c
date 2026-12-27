// SPDX-License-Identifier: GPL-3.0-or-later
#include "bootstrap.h"

int main(void) {
    const word seed = PAGE[0], task = port(-28, 0, 0, 0, 0), reply = port(-26, 0, 0, 0, 0);
    word bp, service, again, temp, type, m[72];
    CHECK(port(-76, task, PEER, (address)&type, 0) == 15, 61);
    CHECK(!get_bootstrap(task, reply, &bp) && bp, 62);
    CHECK(bootstrap_call(bp, reply, LOOK_UP, "org.win64sim.absent", &again) == UNKNOWN_SERVICE, 63);
    CHECK(bootstrap_call(bp, reply, LOOK_UP, "", &again) == (word)-304, 64);
    CHECK(bootstrap_call(bp, reply, CHECK_IN, ECHO, &again) == NOT_PRIVILEGED, 65);
    word own = new_receive(task);
    CHECK(own && !port(-21, task, own, own, 20), 66);
    CHECK(!bootstrap_call(bp, reply, REGISTER, CLIENT, &own), 67);
    CHECK(bootstrap_call(bp, reply, REGISTER, CLIENT, &own) == NAME_IN_USE, 68);
    CHECK(!bootstrap_call(bp, reply, LOOK_UP, CLIENT, &again) && again == own, 69);
    CHECK(!port(-18, task, again, 0, 0), 70);
    CHECK(!bootstrap_call(bp, reply, LOOK_UP, ECHO, &service) && service != bp, 71);
    CHECK(!port(-76, task, service, (address)&type, 0) && type == 0x10000, 72);
    if (seed & 0x20000) return 0; // a lookup by itself must not start the job
    header(m, 0x1513, service, reply, 901, seed);
    CHECK(!message(m, AUDIT | 3, 28, sizeof m, reply, 0), 73);
    CHECK(m[0] == 0x1200 && m[5] == 1001 && m[6] == seed + 13 && audit_pid(m) == 3, 74);
    PAGE[2] = m[6];

    CHECK(!bootstrap_call(bp, reply, LOOK_UP, TEMPORARY, &temp), 75);
    const word death = new_receive(task);
    CHECK(death && !watch_port(task, temp, 72, death), 76);
    // Enqueue a second request BEFORE the owner exits. Its replacement
    // must receive that very request, including the reply right.
    address base, length;
    word entry;
    CHECK(!allocate_vm(task, VM_PAGE, &base), 89);
    volatile word* data = data_at(base);
    data[0] = seed + 13;
    data[4095] = seed + 17;
    CHECK(!make_entry(task, reply, 0, base, VM_PAGE, 3, &entry, &length), 90);
    header(m, 0x80001513, service, reply, 902, 2);
    m[1] = 56;
    descriptor(m + 7, entry, 17);
    put64(m + 10, base + VM_PAGE - 4);
    m[12] = 0x01000000;
    m[13] = 4;
    CHECK(!message(m, 1, 56, 0, 0, 0), 77);
    CHECK(port(-76, task, entry, (address)&type, 0) == 15, 91);
    data[4095] += 1;
    if (!(seed & 0x10000)) {
        header(m, 19, temp, 0, 903, seed);
        CHECK(!message(m, 1, 28, 0, 0, 0), 78);
    }
    CHECK(!message(m, AUDIT | 2, 0, sizeof m, death, 0), 79);
    CHECK(m[5] == 72 && m[1] == 36 && m[8] == temp && !audit_pid(m), 80);
    CHECK(!port(-76, task, temp, (address)&type, 0) && type == 0x100000, 81);
    header(m, 19, temp, 0, 904, seed);
    CHECK(message(m, 1, 28, 0, 0, 0) == 0x10000003, 82);
    CHECK(!port(-18, task, temp, 0, 0) && !port(-18, task, temp, 0, 0), 83);
    CHECK(!message(m, AUDIT | 2, 0, sizeof m, reply, 0), 84);
    CHECK(m[5] == 1002 && m[6] == seed + 42 && audit_pid(m) == 4, 85);
    CHECK(data[0] == m[6] && data[4095] == seed + 18, 92);
    PAGE[3] = data[0];
    CHECK(!release_vm(task, base, length), 93);
    CHECK(bootstrap_call(bp, reply, LOOK_UP, TEMPORARY, &again) == UNKNOWN_SERVICE, 86);
    CHECK(!bootstrap_call(bp, reply, LOOK_UP, ECHO, &again) && again == service, 87);
    CHECK(!port(-76, task, service, (address)&type, 0) && type == 0x10000, 88);
    return 0;
}
