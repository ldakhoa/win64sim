// SPDX-License-Identifier: GPL-3.0-or-later
#include "vm.h"
#include <algorithm>
#include <cstring>

namespace a64 {
namespace {
constexpr u32 read = 1, write = 2, rw = read | write;
constexpr u64 page(u64 address) { return (address - PrivateMemory::base) / kPageSize; }
} // namespace

u32 PrivateMemory::check(u64 address, u64 size, u32 access) const {
    if (!size || !contains(base, capacity, address, size)) return invalid_address;
    for (u64 i = page(address); i <= page(address + size - 1); ++i) {
        if (!pages[i].used) return invalid_address;
        if ((pages[i].protection & access) != access) return protection_failure;
    }
    return success;
}

const u8* PrivateMemory::readable(u64 address, u64 size) const {
    if (check(address, size, read)) return nullptr;
    return bytes.data() + (address - base);
}

u8* PrivateMemory::writable(u64 address, u64 size) {
    if (check(address, size, write)) return nullptr;
    return bytes.data() + (address - base);
}

u32 PrivateMemory::allocate(u64 size, u32 protection, u64& address) {
    if (!size) return invalid_argument;
    if (protection & ~rw) return protection_failure;
    if (size > capacity) return no_space;
    const u64 count = (size + kPageSize - 1) / kPageSize;
    u64 consecutive = 0;
    for (u64 i = 0; i < pages.size(); ++i) {
        consecutive = pages[i].used ? 0 : consecutive + 1;
        if (consecutive != count) continue;
        const u64 first = i + 1 - count;
        // Allocate storage only on demand. Never move it underneath a
        // callback holding a guest output pointer. Recycled pages start zero.
        if (bytes.empty()) bytes.resize(capacity);
        std::fill_n(bytes.data() + first * kPageSize, count * kPageSize, u8{});
        std::fill_n(pages.begin() + first, count, Page{true, protection, rw});
        address = base + first * kPageSize;
        return success;
    }
    return no_space;
}

u32 PrivateMemory::release(u64 address, u64 size) {
    if (const auto status = check(address, size, 0)) return status;
    // Mach ranges include all pages touched, even with an unaligned end.
    std::fill(pages.begin() + page(address), pages.begin() + page(address + size - 1) + 1, Page{});
    return success;
}

u32 PrivateMemory::protect(u64 address, u64 size, bool maximum, u32 protection) {
    if (const auto status = check(address, size, 0)) return status;
    const u64 first = page(address), last = page(address + size - 1);
    // Validate the full request before changing even its first page.
    for (u64 i = first; i <= last; ++i)
        if (protection & ~pages[i].maximum) return protection_failure;
    for (u64 i = first; i <= last; ++i) {
        auto& p = pages[i];
        if (maximum) {
            p.maximum = protection;
            p.protection &= protection;
        } else {
            p.protection = protection;
        }
    }
    return success;
}

u32 PrivateMemory::copy(u64 source, u64 size, u64 destination) {
    if (const auto status = check(source, size, read)) return status;
    if (const auto status = check(destination, size, write)) return status;
    std::memmove(bytes.data() + (destination - base), bytes.data() + (source - base), size);
    return success;
}
} // namespace a64
