// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "api.h"
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace a64 {
using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

inline bool contains(u64 base, u64 size, u64 addr, u64 len) {
    return addr >= base && len <= size && addr - base <= size - len;
}

constexpr u64 main_base = 0x100000000, dyld_base = 0x180000000;
constexpr u64 library_base = 0x190000000, max_image = 4 * 1024 * 1024;
enum class Kind { executable, linker, library };

struct Segment {
    u64 offset, size, file_offset, file_size;
    u32 protection;
    bool constant, mapped;
};

struct Image {
    std::vector<u8> bytes;
    std::vector<Segment> segments;
    u64 base = 0, slide = 0, entry = 0, file_size = 0;
    u64 code = 0, code_size = 0, stubs = 0, stub_size = 0;
    bool dynamic = false, has_initializers = false;

    const u8* readable(u64 a, size_t size) const;
    u8* writable(u64 a, size_t size, bool binding);
    bool executable(u64 a) const;
};

Image map_macho_bytes(std::span<const u8> bytes, Kind kind, u64 base);
Image map_macho(const std::filesystem::path& path, Kind kind = Kind::executable,
                u64 base = main_base);
void report(const DarwinApi* api, const char* format, ...) __attribute__((format(printf, 2, 3)));
} // namespace a64
