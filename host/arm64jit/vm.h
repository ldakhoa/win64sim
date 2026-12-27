// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "image.h"
#include <array>

namespace a64 {
enum MachResult : u32 {
    success = 0, invalid_address = 1, protection_failure = 2, no_space = 3,
    invalid_argument = 4, invalid_name = 15, invalid_task = 16
};

// Private data pages for dyld and in-process kernel calls. These addresses
// never overlap the stack or the server's shareable memory entries.
class PrivateMemory {
public:
    static constexpr u64 base = 0x240000000, capacity = 64 * kPageSize;
    u32 allocate(u64 size, u32 protection, u64& address);
    u32 release(u64 address, u64 size);
    u32 protect(u64 address, u64 size, bool maximum, u32 protection);
    u32 copy(u64 source, u64 size, u64 destination);
    const u8* readable(u64 address, u64 size) const;
    u8* writable(u64 address, u64 size);
private:
    struct Page {
        bool used;
        u32 protection, maximum;
    };
    std::array<Page, capacity / kPageSize> pages{};
    std::vector<u8> bytes;
    u32 check(u64 address, u64 size, u32 access) const;
};
static_assert(PrivateMemory::base + PrivateMemory::capacity <= 0x300000000);
} // namespace a64
