// SPDX-License-Identifier: GPL-3.0-or-later
#include "vm.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace a64;
#define CHECK(test) do { if (!(test)) { \
    std::fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #test); \
    std::exit(1); } } while (false)

namespace {
void permissions() {
    PrivateMemory vm;
    u64 first = 0;
    CHECK(vm.allocate(2 * kPageSize + 1, 3, first) == success);
    const auto middle = first + kPageSize, last = middle + kPageSize;
    CHECK(first == PrivateMemory::base && vm.writable(first, 3 * kPageSize));
    CHECK(!vm.readable(first - 1, 2) && !vm.readable(first, 3 * kPageSize + 1));
    CHECK(!vm.readable(~0ull, 1) && !vm.writable(first, ~0ull));
    CHECK(vm.protect(middle + 5, 1, false, 1) == success);
    CHECK(vm.readable(first, 3 * kPageSize) && !vm.writable(middle - 1, 2));
    CHECK(vm.writable(first, kPageSize) && vm.writable(last, kPageSize));
    CHECK(vm.protect(middle, 1, false, 3) == success);
    CHECK(vm.protect(last, 1, true, 1) == success);
    CHECK(vm.protect(first, kPageSize * 3, false, 1) == success);
    CHECK(vm.protect(first, kPageSize * 3, false, 3) == protection_failure);
    CHECK(!vm.writable(first, 1) && !vm.writable(middle, 1));
    CHECK(vm.protect(last, 1, true, 3) == protection_failure);
    CHECK(vm.protect(first, 1, false, 5) == protection_failure);
    CHECK(vm.protect(middle, kPageSize, false, 0) == success);
    CHECK(!vm.readable(middle, 1) && !vm.writable(middle, 1));
    CHECK(vm.release(middle, kPageSize) == success);
    CHECK(vm.release(first, kPageSize * 3) == invalid_address);
    CHECK(vm.readable(first, 1) && vm.readable(last, 1));
    CHECK(vm.protect(first, ~0ull, false, 0) == invalid_address);
    CHECK(vm.release(0, ~0ull) == invalid_address);
}

void copy_and_reuse() {
    PrivateMemory vm;
    u64 address = 0;
    CHECK(vm.allocate(3 * kPageSize, 3, address) == success);
    auto* data = vm.writable(address, 3 * kPageSize);
    CHECK(data);
    for (size_t i = 0; i < kPageSize; ++i) data[i] = static_cast<u8>(i);
    CHECK(vm.copy(address, kPageSize, address + 7) == success);
    for (size_t i = 0; i < kPageSize; ++i) CHECK(data[7 + i] == static_cast<u8>(i));
    const auto last = address + 2 * kPageSize;
    CHECK(vm.protect(last, 1, false, 1) == success);
    CHECK(vm.copy(address + 7, kPageSize, last - 32) == protection_failure);
    CHECK(std::all_of(data + 2 * kPageSize - 32, data + 2 * kPageSize, [](u8 x) { return !x; }));
    CHECK(vm.copy(address, ~0ull, last) == invalid_address);
    CHECK(vm.release(address + kPageSize - 1, 2) == success);
    CHECK(!vm.readable(address, 1) && !vm.readable(last - 1, 1) && vm.readable(last, 1));
    u64 reuse = 0;
    CHECK(vm.allocate(2 * kPageSize, 3, reuse) == success && reuse == address);
    CHECK(std::all_of(data, data + 2 * kPageSize, [](u8 x) { return !x; }));
}

void exhaustion_and_isolation() {
    PrivateMemory a, b;
    u64 p = 42, q = 42;
    CHECK(a.allocate(0, 3, p) == invalid_argument && p == 42);
    CHECK(a.allocate(~0ull, 3, p) == no_space && p == 42);
    CHECK(a.allocate(1, 7, p) == protection_failure && p == 42);
    CHECK(a.allocate(PrivateMemory::capacity, 3, p) == success);
    CHECK(a.allocate(1, 3, q) == no_space && q == 42);
    CHECK(b.allocate(128 * 1024, 3, q) == success && q == p);
    *a.writable(p, 1) = 123;
    CHECK(!*b.readable(q, 1));
    CHECK(a.release(p, PrivateMemory::capacity) == success);
    CHECK(!a.readable(p, 1) && b.readable(p, 1));
}
} // namespace

int main() {
    permissions();
    copy_and_reuse();
    exhaustion_and_isolation();
    std::puts("Private Mach memory, page protection, overlap, release and isolation passed");
}
