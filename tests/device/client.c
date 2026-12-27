// SPDX-License-Identifier: GPL-3.0-or-later
#include "../guest/bootstrap.h"

static word expected(word job, word n) {
    return job ? n * 3 : n + 13;
}

int main(void) {
    const word seed = PAGE[0], task = port(-28, 0, 0, 0, 0), reply = port(-26, 0, 0, 0, 0);
    word bp, service[2], unused, m[72];
    CHECK(!get_bootstrap(task, reply, &bp) && bp, 61);
    word own = new_receive(task);
    CHECK(own && !port(-21, task, own, own, 20), 62);
    CHECK(!bootstrap_call(bp, reply, REGISTER, CLIENT, &own), 63);
    CHECK(bootstrap_call(bp, reply, CHECK_IN, ECHO, &unused) == NOT_PRIVILEGED, 64);
    CHECK(bootstrap_call(bp, reply, CHECK_IN, SCALE, &unused) == NOT_PRIVILEGED, 65);
    CHECK(!bootstrap_call(bp, reply, LOOK_UP, ECHO, &service[0]), 66);
    CHECK(!bootstrap_call(bp, reply, LOOK_UP, SCALE, &service[1]), 67);
    CHECK(service[0] && service[1] && service[0] != service[1], 68);
    if (seed & 0x20000) return 0; // neither lookup should start a job
    const word first = (seed >> 18) & 1, second = 1 - first;
    header(m, 0x1513, service[first], reply, 901, seed);
    CHECK(!message(m, AUDIT | 3, 28, sizeof m, reply, 0), 69);
    CHECK(m[5] == 1001 && m[2] && m[6] == expected(first, seed) && audit_pid(m) == 3 + first, 70);
    const word release = m[2];
    PAGE[2] = m[6];
    header(m, 0x1513, service[second], reply, 902, PAGE[2]);
    CHECK(!message(m, AUDIT | 3, 28, sizeof m, reply, 0), 71);
    CHECK(m[5] == 1002 && m[6] == expected(second, PAGE[2]) && audit_pid(m) == 3 + second, 72);
    PAGE[4] = m[6];
    header(m, 0x1513, service[first], reply, 903, PAGE[4]);
    CHECK(!message(m, 1, 28, 0, 0, 0), 73);
    if (!(seed & 0x10000)) {
        header(m, 18, release, 0, 910, seed);
        CHECK(!message(m, 1, 28, 0, 0, 0), 74);
    }
    CHECK(!message(m, AUDIT | 2, 0, sizeof m, reply, 0), 75);
    CHECK(m[5] == 1003 && m[6] == expected(first, PAGE[4]) && audit_pid(m) == 5 + first, 76);
    PAGE[3] = m[6];
    return 0;
}
