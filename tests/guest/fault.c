// SPDX-License-Identifier: GPL-3.0-or-later
#include "entry.h"

// Negative fixtures must terminate at the JIT boundary with status 70.
int main(void) {
    const word task = port(-28, 0, 0, 0, 0);
    address base, view, length;
    word entry;
    CHECK(!allocate_vm(task, VM_PAGE, &base), 141);
    if (PAGE[0] == 1) {
        CHECK(!release_vm(task, base, VM_PAGE), 142);
        PAGE[1] = data_at(base)[0];
    } else if (PAGE[0] == 2) {
        const word reply = port(-26, 0, 0, 0, 0);
        CHECK(!make_entry(task, reply, 0, base, VM_PAGE, 1, &entry, &length), 143);
        CHECK(!map_entry(task, reply, entry, 0, length, 1, 0, 1, &view), 144);
        data_at(view)[0] = 42;
    } else {
        data_at(base)[4096] = 42; // first word past the rounded view
    }
    return 145;
}
