// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vm.h"
#include <array>
#include <cstddef>
#include <string_view>

namespace a64 {
constexpr u32 max_libraries = 10, max_path_bytes = 192;
constexpr u32 counter_hz = 24000000;
u64 mach_ticks();

struct PublishedImage {
    u64 address;
    std::string_view path;
};

struct ImageInfo {
    u64 header, path, modified;
};

// The populated arm64 fields of dyld_all_image_infos v17. The other
// fields, including the shared cache and notification ports, stay zero.
struct alignas(16) AllImageInfos {
    u32 version = 17, count = 0;
    u64 array = 0;
    u64 reserved1[2]{};
    u64 linker = 0;
    u64 reserved2[8]{};
    u64 self = 0, initial_count = 0;
    u64 reserved3[8]{};
    u64 timestamp = 0, linker_path = 0;
    u64 reserved4[21]{};
};
static_assert(sizeof(ImageInfo) == 24 && sizeof(AllImageInfos) == 368);
static_assert(offsetof(AllImageInfos, linker) == 32 && offsetof(AllImageInfos, self) == 104);
static_assert(offsetof(AllImageInfos, timestamp) == 184 && offsetof(AllImageInfos, linker_path) == 192);

// The simulator linker owns the first view. task_info gets a stable,
// read-only copy with the executable first, as in x86Sim a64_all_image_infos.
class ProcessInfo {
    struct Snapshot {
        AllImageInfos info;
        ImageInfo entries[1 + max_libraries]{};
        char names[1 + max_libraries][max_path_bytes]{};
        char linker_path[16] = "/usr/lib/dyld";
    } snapshot;
    AllImageInfos live;
    bool sealed = false;
    void save(std::span<const PublishedImage> images, u64 timestamp);
public:
    static constexpr u64 live_address = 0x20000c000, snapshot_address = 0x200010000;
    void start(const PublishedImage& main);
    bool publish(std::span<const PublishedImage> images, const PrivateMemory& memory);
    const u8* readable(u64 address, u64 size) const;
    u8* writable(u64 address, u64 size);
};
} // namespace a64
