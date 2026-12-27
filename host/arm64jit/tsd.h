// SPDX-License-Identifier: GPL-3.0-or-later
// Private guest TSD like x86Sim linux/arm64jit/jit.cpp. Never publish a
// pointer into native TLS. Only the current thread owns its key values.
#pragma once
#include "image.h"
#include <array>
#include <cstddef>

namespace a64 {
struct ThreadKeys {
    static constexpr u32 first = 256, count = 32;
    // Odd values are live. Keep the generation on deletion so a reused
    // key cannot return an earlier thread-specific value.
    std::array<u32, count> generation{};
    std::array<u64, count> destructors{};

    u32 create(u64& key, u64 destructor = 0) {
        for (u32 i = 0; i < count; ++i) {
            // Retire a slot before its generation could wrap and match an old value.
            if ((generation[i] & 1) || generation[i] == 0xfffffffeu) continue;
            ++generation[i];
            destructors[i] = destructor;
            key = first + i;
            return 0;
        }
        return 35; // Darwin EAGAIN
    }
    u32 erase(u64 key) {
        const u64 i = key - first;
        if (i >= count || !(generation[i] & 1)) return 22;
        ++generation[i];
        destructors[i] = 0;
        return 0;
    }
};

struct ThreadData {
    static constexpr u64 base = 0x220000000;
    static constexpr u64 identity_offset = 8192, error_offset = 8200;
    static constexpr u64 keys_offset = 6144, local_offset = 6272;
    u64 address;
    std::array<u64, 768> tsd{};
    std::array<u32, ThreadKeys::count> generations{};
    u32 error = 0;

    explicit ThreadData(u32 index = 0) : address(base + index * kPageSize) {
        tsd[0] = address + identity_offset;
        tsd[1] = address + error_offset;
        tsd[766] = index ? 2 : 1;
    }

    const u8* readable(const ThreadKeys& keys, u64 a, u64 size) const {
        const u64 offset = a - address;
        if (contains(0, sizeof tsd, offset, size))
            return reinterpret_cast<const u8*>(tsd.data()) + offset;
        if (contains(keys_offset, sizeof keys.generation, offset, size))
            return reinterpret_cast<const u8*>(keys.generation.data()) + (offset - keys_offset);
        if (contains(local_offset, sizeof generations, offset, size))
            return reinterpret_cast<const u8*>(generations.data()) + (offset - local_offset);
        if (contains(identity_offset, sizeof(u64), offset, size))
            return reinterpret_cast<const u8*>(tsd.data()) + (offset - identity_offset);
        if (contains(error_offset, sizeof error, offset, size))
            return reinterpret_cast<const u8*>(&error) + (offset - error_offset);
        return nullptr;
    }

    u8* writable(u64 a, u64 size) {
        const u64 offset = a - address;
        if (contains(ThreadKeys::first * 8, ThreadKeys::count * 8, offset, size))
            return reinterpret_cast<u8*>(tsd.data()) + offset;
        if (contains(local_offset, sizeof generations, offset, size))
            return reinterpret_cast<u8*>(generations.data()) + (offset - local_offset);
        if (contains(error_offset, sizeof error, offset, size))
            return reinterpret_cast<u8*>(&error) + (offset - error_offset);
        return nullptr;
    }
};
static_assert(sizeof(ThreadData::tsd) == ThreadData::keys_offset);
static_assert(ThreadData::keys_offset + sizeof(ThreadKeys::generation) == ThreadData::local_offset);
constexpr u64 guest_errno = ThreadData::base + ThreadData::error_offset;
} // namespace a64
