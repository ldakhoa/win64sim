// SPDX-License-Identifier: GPL-3.0-or-later
#include "bootstrap.h"

// Both generations execute the very same Mach-O. The first queued
// request determines the operation, without a generation argument.
int main(void) {
    word m[72], bp, service, unused, type;
    const word task = port(-28, 0, 0, 0, 0), reply = port(-26, 0, 0, 0, 0);
    CHECK(port(-76, task, PEER, (address)&type, 0) == 15, 41);
    CHECK(!get_bootstrap(task, reply, &bp) && bp, 42);
    CHECK(!bootstrap_call(bp, reply, CHECK_IN, ECHO, &service), 43);
    CHECK(!port(-76, task, service, (address)&type, 0) && type == 0x20000, 44);
    CHECK(bootstrap_call(bp, reply, CHECK_IN, ECHO, &unused) == SERVICE_ACTIVE, 45);
    CHECK(!message(m, AUDIT | 2, 0, sizeof m, service, 0), 46);
    CHECK(m[3] == service && audit_pid(m) == 2, 47);
    const word first = m[5] == 901, once = m[2];
    word value = m[6];
    CHECK((first || m[5] == 902) && once && !m[m[1]/4 + 2], 48); // first sequence after handoff
    word temp = 0;
    if (first) {
        CHECK(m[0] == 0x1112 && m[1] == 28, 56);
        temp = new_receive(task);
        CHECK(temp && !port(-21, task, temp, temp, 20), 49);
        CHECK(!bootstrap_call(bp, reply, REGISTER, TEMPORARY, &temp), 50);
        CHECK(bootstrap_call(bp, reply, REGISTER, CLIENT, &temp) == NAME_IN_USE, 51);
    } else {
        CHECK(m[0] == 0x80001112 && m[1] == 56 && m[6] == 2 && m[9] == (17 << 16), 57);
        CHECK(m[12] == 0x01000000 && m[13] == 4, 58);
        const word entry = m[7];
        const address snapshot = get64(m + 10);
        address shared;
        CHECK(!map_entry(task, reply, entry, 0, VM_PAGE, 1, 0, 3, &shared), 59);
        CHECK(!port(-18, task, entry, 0, 0), 60);
        volatile word* data = data_at(shared);
        value = data[0];
        CHECK(data_at(snapshot)[0] == value + 4 && data[4095] == value + 5, 94);
        data[0] += 29;
        data_at(snapshot)[0] = 0;
        CHECK(!release_vm(task, shared, VM_PAGE) && !release_vm(task, snapshot, 4), 95);
        CHECK(bootstrap_call(bp, reply, LOOK_UP, TEMPORARY, &unused) == UNKNOWN_SERVICE, 52);
    }
    header(m, 18, once, 0, first ? 1001 : 1002, value + (first ? 13 : 29));
    CHECK(!message(m, 1, 28, 0, 0, 0), 53);
    if (first) {
        // A normal exit follows the client's release. The forced-loss test
        // kills this job while it is parked here and work is still queued.
        CHECK(!message(m, AUDIT | 2, 0, sizeof m, temp, 0), 54);
        CHECK(m[5] == 903 && audit_pid(m) == 2 && m[6] == value, 55);
    }
    return 0;
}
