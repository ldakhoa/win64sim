// SPDX-License-Identifier: GPL-3.0-or-later
// SDK-free cache and host boundary generation in the order used by
// x86Sim linux/arm64jit/host.cpp. Ordinary imports stay with guest dyld.
#include "cache.h"
#include "loader.h"
#include "macho.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace a64 {
namespace {
constexpr u64 limit = 16 * 1024 * 1024;
struct Export { std::string_view symbol; u32 svc; };
constexpr Export kernel[] = {
#define KERNEL(name, slot) {"_" #name, kernel_svc + slot},
#include "kernel.def"
#undef KERNEL
};
constexpr Export platform[] = {
#define PLATFORM(name, svc) {"_" #name, svc},
#define PTHREAD(name, svc)
#include "system.def"
#undef PLATFORM
#undef PTHREAD
};
constexpr Export pthread_calls[] = {
#define PLATFORM(name, svc)
#define PTHREAD(name, svc) {"_" #name, svc},
#include "system.def"
#undef PLATFORM
#undef PTHREAD
};
struct Surface { std::string_view path; std::span<const Export> calls; };
constexpr Surface surfaces[]{
    {kernel_path, kernel},
    {"/usr/lib/system/libsystem_platform.dylib", platform},
    {"/usr/lib/system/libsystem_pthread.dylib", pthread_calls},
};

using Bytes = std::span<const u8>;
void require(bool condition) {
    if (!condition) throw std::runtime_error("invalid fixture cache");
}
template<typename T> T read(Bytes data, u64 off) {
    require(contains(0, data.size(), off, sizeof(T)));
    T value;
    std::memcpy(&value, data.data() + off, sizeof value);
    return value;
}
std::string_view string_at(Bytes bytes, u64 offset) {
    require(offset < bytes.size());
    const auto* first = reinterpret_cast<const char*>(bytes.data() + offset);
    const auto* end = static_cast<const char*>(std::memchr(first, 0,
        std::min<u64>(max_path_bytes, bytes.size() - offset)));
    require(end && end != first);
    return {first, static_cast<size_t>(end - first)};
}

u32 uleb(Bytes trie, u64& pos) {
    u32 value = 0;
    for (u32 shift = 0; shift <= 28; shift += 7) {
        const u8 b = read<u8>(trie, pos++);
        require(shift < 28 || b < 16);
        value |= static_cast<u32>(b & 127) << shift;
        if (!(b & 128)) return value;
    }
    throw std::runtime_error("invalid fixture cache");
}

// The host reads only the placeholders' export tries. Require an exact,
// unambiguous match and a bounded, forward-consuming path through the trie.
u32 exported(Bytes trie, std::string_view name) {
    u64 pos = 0;
    for (;;) {
        const auto length = uleb(trie, pos);
        require(contains(0, trie.size(), pos, length));
        if (name.empty()) {
            const u64 end = pos + length;
            require(length && !uleb(trie, pos));
            const u32 offset = uleb(trie, pos);
            require(pos == end);
            return offset;
        }
        pos += length;
        const u8 count = read<u8>(trie, pos++);
        std::string_view edge;
        u32 child = 0;
        for (unsigned i = 0; i < count; ++i) {
            const auto label = string_at(trie, pos);
            pos += label.size() + 1;
            const u32 node = uleb(trie, pos);
            require(node < trie.size());
            if (name.starts_with(label)) {
                require(edge.empty());
                edge = label;
                child = node;
            }
        }
        require(!edge.empty());
        name.remove_prefix(edge.size());
        pos = child;
    }
}

void emit(Image& image, Bytes file, const Surface& surface) {
    require(!image.has_initializers && image.bytes.size() <= stub_size);
    // map_macho has already validated all load commands and file spans.
    Bytes trie;
    for (u64 pos = 32; pos < 32ull + read<u32>(file, 20); pos += read<u32>(file, pos + 4)) {
        if (read<u32>(file, pos) == LC_DYLD_EXPORTS_TRIE)
            trie = file.subspan(read<u32>(file, pos + 8), read<u32>(file, pos + 12));
    }
    require(!trie.empty() && image.code_size >= surface.calls.size() * 8);
    for (size_t i = 0; i < surface.calls.size(); ++i) {
        const auto& call = surface.calls[i];
        const u64 position = exported(trie, call.symbol);
        require(position == image.code - image.base + i * 8 &&
                read<u32>(image.bytes, position) == 0xd4200000 &&
                read<u32>(image.bytes, position + 4) == 0xd65f03c0);
        const u32 stub[]{0xd4000001u | (call.svc << 5), 0xd65f03c0u};
        std::memcpy(image.bytes.data() + position, stub, sizeof stub);
    }
}
} // namespace

void FixtureCache::load(const std::filesystem::path& root) {
    const auto path = root / "System/Library/Caches/com.apple.dyld/dyld_sim_shared_cache_arm64";
    std::error_code ec;
    const auto type = std::filesystem::symlink_status(path, ec);
    if (ec == std::errc::no_such_file_or_directory || type.type() == std::filesystem::file_type::not_found)
        return;
    require(!ec && std::filesystem::is_regular_file(type) &&
            std::filesystem::canonical(path, ec) == path && !ec);
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    require(file.good());
    const auto length = file.tellg();
    // Identify the unsupported family before allocating or walking an
    // image table. Unknown files still fail the normal fixture checks.
    if (length >= std::streamoff(8)) {
        char signature[8];
        require(bool(file.seekg(0).read(signature, sizeof signature)));
        if (!std::memcmp(signature, "dyld_v1 ", 8))
            throw std::runtime_error("unsupported dyld_v1 shared cache");
    }
    require(length >= static_cast<std::streamoff>(kPageSize) && static_cast<u64>(length) <= limit);
    std::vector<u8> data(static_cast<size_t>(length));
    require(bool(file.seekg(0).read(reinterpret_cast<char*>(data.data()), length)));
    const Bytes bytes(data);
    require(!std::memcmp(data.data(), "Win64SimCache001", 16));
    const u64 maps = read<u32>(bytes, 16), count = read<u32>(bytes, 20);
    const u64 images = read<u32>(bytes, 0x1c0);
    require(count >= 3 && count <= max_libraries && maps == 0x200 && images == maps + 32 * count &&
            read<u32>(bytes, 0x1c4) == count);
    u64 expected_offset = kPageSize, cursor = images + 32 * count;
    unsigned mask = 0;
    for (u64 i = 0; i < count; ++i) {
        const u64 map = maps + i * 32, info = images + i * 32;
        const u64 address = read<u64>(bytes, map), n = read<u64>(bytes, map + 8);
        const u64 off = read<u64>(bytes, map + 16);
        require(off == expected_offset && address == cache_base + off && n >= 4096 && n <= max_image &&
                contains(0, bytes.size(), off, n) && read<u32>(bytes, map + 24) == 1 &&
                read<u32>(bytes, map + 28) == 1 && read<u64>(bytes, info) == address &&
                !read<u64>(bytes, info + 8) && !read<u64>(bytes, info + 16) &&
                read<u32>(bytes, info + 24) == cursor && !read<u32>(bytes, info + 28));
        const auto name = string_at(bytes.first(kPageSize), cursor);
        cursor += name.size() + 1;
        require(!size(name));
        const auto slice = bytes.subspan(off, n);
        const auto slot = std::find_if(std::begin(surfaces), std::end(surfaces),
                                       [&](const Surface& s) { return name == s.path; });
        const bool system = slot != std::end(surfaces);
        if (!system) {
            require(name.starts_with("/app/") && name.ends_with(".dylib") && name[5] != '.' &&
                    name.substr(5).find_first_not_of(
                        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == name.npos);
        }
        const auto index = static_cast<unsigned>(slot - surfaces);
        const auto base = system ? stub_base + index * stub_size : address;
        auto image = map_macho_bytes(slice, Kind::library, base);
        expected_offset += (n + kPageSize - 1) & ~u64(kPageSize - 1);
        require(image.bytes.size() <= expected_offset - off);
        if (system) {
            emit(image, slice, *slot);
            mask |= 1u << index;
        }
        entries.push_back({std::string(name), std::move(image), n});
    }
    require(mask == 7 && expected_offset == bytes.size());
}

u64 FixtureCache::size(std::string_view name) const {
    for (const auto& entry : entries)
        if (entry.path == name) return entry.size;
    return 0;
}

Image FixtureCache::take(std::string_view name) {
    for (auto& entry : entries) {
        if (entry.path != name) continue;
        require(!entry.image.bytes.empty());
        return std::move(entry.image);
    }
    throw std::runtime_error("unknown fixture cache image");
}
} // namespace a64
