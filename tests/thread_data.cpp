// SPDX-License-Identifier: GPL-3.0-or-later
#include "tsd.h"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace a64;
void check(bool outcome) {
    if (!outcome) throw std::logic_error("unexpected thread data");
}

void test_tsd() {
    ThreadKeys keys;
    ThreadData a, b(1);
    check(a.address != b.address && a.tsd[0] != b.tsd[0] && a.tsd[1] != b.tsd[1]);
    check(a.tsd[766] == 1 && b.tsd[766] == 2);
    check(a.tsd[1] == guest_errno && a.writable(guest_errno, 4));
    check(!b.writable(guest_errno, 4) && !a.writable(guest_errno, 5));
    check(!a.writable(a.address, 8) && !a.writable(a.tsd[0], 8));
    check(!a.writable(a.address + 766 * 8, 1) && !a.writable(a.address + 6144, 4));
    check(a.readable(keys, a.address + 6144, 4) && a.writable(a.address + 6272, 4));
    check(!a.writable(a.address + 6271, 2) && !a.writable(a.address + 6272 + 127, 2));
    check(!a.writable(a.address + 255 * 8 + 7, 2));
    check(!a.writable(a.address + 288 * 8 - 1, 2));
    check(!a.readable(keys, ~0ull - 6, 9));
    for (u64 i = 0; i < 768; ++i) {
        const bool valid = i >= 256 && i < 288;
        auto* dest = a.writable(a.address + i * 8, 8);
        check(valid == (dest != nullptr));
        if (dest) {
            *dest = 123;
            check(a.tsd[i] == 123 && b.tsd[i] == 0);
        }
    }
    u64 key = 0;
    for (u32 i = 0; i < 32; ++i) check(!keys.create(key) && key == 256 + i);
    check(keys.create(key) == 35 && key == 287);
    check(keys.erase(0) == 22 && keys.erase(~0ull) == 22);
    for (u32 i = 0; i < 1000; ++i) {
        const u32 slot = i % 32;
        const auto generation = keys.generation[slot];
        check(!keys.erase(slot + 256) && keys.erase(slot + 256) == 22);
        check(!(keys.generation[slot] & 1));
        check(keys.destructors[slot] == 0);
        check(!keys.create(key, 0x100000004ull + i * 4) && key == 256 + slot);
        check(keys.destructors[slot] == 0x100000004ull + i * 4);
        check(keys.generation[slot] == generation + 2);
    }
}
}

int main() {
    test_tsd();
    std::puts("TSD address ranges, isolation and 1000 key lifetimes passed");
}
