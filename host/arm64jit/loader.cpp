// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2025-2026 the x86Sim authors
// Modified 2026-12-26 for the independent Win64Sim fixture port.
// Adapted from x86Sim's linux/arm64jit/host.cpp. The guest loader chooses
// dependencies and performs all symbol binding under the ARM64 JIT.
#include "loader.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

namespace a64 {
namespace {
constexpr u32 kernel_slots[] = {
#define KERNEL(name, slot) slot,
#include "kernel.def"
#undef KERNEL
};

constexpr u32 platform_calls[] = {
#define PLATFORM(name, number) number,
#define PTHREAD(name, number)
#include "system.def"
#undef PLATFORM
#undef PTHREAD
};
constexpr u32 pthread_calls[] = {
#define PLATFORM(name, number)
#define PTHREAD(name, number) number,
#include "system.def"
#undef PLATFORM
#undef PTHREAD
};
struct SystemLibrary {
    std::string_view path;
    std::span<const u32> calls;
    u32 bias;
    bool guest_tail;
    const char* invalid;

    bool matches(const Image& image) const {
        const size_t bytes = calls.size() * 8;
        if (image.has_initializers ||
            (guest_tail ? image.code_size <= bytes : image.code_size != bytes)) return false;
        const auto* code = image.bytes.data() + (image.code - image.base);
        for (size_t i = 0; i < calls.size(); ++i) {
            const u32 pair[]{0xd4000001u | ((bias + calls[i]) << 5), 0xd65f03c0u};
            if (std::memcmp(code + 8 * i, pair, sizeof pair)) return false;
        }
        return true;
    }
};

constexpr SystemLibrary system_libraries[]{
    {kernel_path, kernel_slots, kernel_svc, false, "invalid libsystem_kernel thunks"},
    {"/usr/lib/system/libsystem_platform.dylib", platform_calls, 0, false,
     "invalid libsystem_platform thunks"},
    {"/usr/lib/system/libsystem_pthread.dylib", pthread_calls, 0, true,
     "invalid libsystem_pthread thunks"},
};

bool system_name(std::string_view path) {
    for (const auto& lib : system_libraries)
        if (path == lib.path) return true;
    return false;
}
} // namespace

bool Loader::system_call(u32 svc, u64 pc) const {
    if (preparing() && !initializing()) return false;
    for (size_t i = 0; i < system_code.size(); ++i) {
        const auto& lib = system_libraries[i];
        if (!system_code[i] || pc < system_code[i]) continue;
        const auto offset = pc - system_code[i];
        if (!(offset % 8) && offset / 8 < lib.calls.size())
            return svc == lib.bias + lib.calls[offset / 8];
    }
    return false;
}

Loader::Loader(const std::filesystem::path& path, const char* runtime) : main(map_macho(path)) {
    if (!main.dynamic) return;
    root = std::filesystem::canonical(path).parent_path();
    system_root = runtime ? std::filesystem::path(runtime) : root;
    if (!system_root.is_absolute() || std::filesystem::canonical(system_root) != system_root)
        throw std::runtime_error("invalid runtime directory");
    const auto linker = system_root / "usr/lib/dyld_sim";
    std::error_code ec;
    if (std::filesystem::canonical(linker, ec) != linker || ec)
        throw std::runtime_error("cannot open dyld_sim");
    dyld = map_macho(linker, Kind::linker, dyld_base);
    cache.load(system_root);
    phase = Phase::mapping;

    // KernelArgs immediately precede argv. The fixture receives a virtual
    // executable path, empty environment and one apple string.
    paths[0] = "/app/" + path.filename().string();
    const auto& name = paths[0];
    const auto apple = "executable_path=" + name;
    constexpr size_t strings = 80 * sizeof(u64);
    static_assert(strings >= (9 + helper_count) * 8);
    if (name.size() >= max_path_bytes || strings + name.size() + apple.size() + 2 > sizeof args)
        throw std::runtime_error("guest executable name too long");
    process.start({main.base, name});
    auto* data = reinterpret_cast<char*>(args.data()) + strings;
    std::memcpy(data, name.c_str(), name.size() + 1);
    std::memcpy(data + name.size() + 1, apple.c_str(), apple.size() + 1);
    args[0] = main.base;
    args[1] = 1;
    args[2] = launch_data + strings;
    args[5] = args[2] + name.size() + 1;
    // Keep the v18 slot numbers. No thunk is exposed for an absent helper.
    args[8] = 18;
    for (const auto& spec : helpers)
        if (spec.available) args[8 + spec.slot] = helper_stubs + (spec.slot - 1) * 8;
}

std::array<u64, 4> Loader::arguments() const {
    return {1, launch_data + 16, launch_data + 32, launch_data + 40};
}

const u8* Loader::readable(u64 a, size_t size) const {
    if (auto p = main.readable(a, size)) return p;
    if (!main.dynamic) return nullptr;
    if (contains(launch_data, sizeof args, a, size))
        return reinterpret_cast<const u8*>(args.data()) + (a - launch_data);
    if (auto p = primary.readable(keys, a, size)) return p;
    if (auto p = process.readable(a, size)) return p;
    if (auto p = memory.readable(a, size)) return p;
    if (auto p = dyld.readable(a, size)) return p;
    for (size_t i = 0; i < count; ++i)
        if (auto p = libraries[i].readable(a, size)) return p;
    return nullptr;
}

u8* Loader::writable(u64 a, size_t size) {
    if (main.dynamic) {
        if (auto p = primary.writable(a, size)) return p;
        if (auto p = process.writable(a, size)) return p;
        if (auto p = memory.writable(a, size)) return p;
    }
    const bool binding = phase == Phase::mapping;
    // A position-independent linker may rebase its own data during
    // prepare. No segment is writable through this path after publishing.
    if (binding)
        if (auto p = dyld.writable(a, size, true)) return p;
    if (auto p = main.writable(a, size, binding)) return p;
    for (size_t i = 0; i < count; ++i)
        if (auto p = libraries[i].writable(a, size, binding)) return p;
    return nullptr;
}

bool Loader::executable(u64 a) const {
    if (preparing() && dyld.executable(a)) return true;
    if (preparing() && !initializing()) return false;
    if (main.executable(a)) return true;
    for (size_t i = 0; i < count; ++i)
        if (libraries[i].executable(a)) return true;
    return false;
}

bool Loader::publish(std::span<const PublishedImage> images) {
    if (phase != Phase::mapping || active != -1 || images.size() != count + 1) return false;
    for (size_t i = 0; i < images.size(); ++i) {
        const auto& image = i ? libraries[i - 1] : main;
        if (images[i].address != image.base || images[i].path != paths[i]) return false;
    }
    if (!process.publish(images, memory)) return false;
    phase = Phase::published; // seal every __DATA_CONST before the first initializer
    return true;
}

bool Loader::before_initializers() {
    if (phase != Phase::published) return false;
    phase = Phase::initializing;
    return true;
}

bool Loader::main_called() {
    if (!initializing()) return false;
    phase = Phase::initialized;
    return true;
}

bool Loader::finish(u64 entry) {
    if (phase != Phase::initialized || entry != main.entry) return false;
    phase = Phase::running;
    return true;
}

// Keep /app dependencies in the bundle. Only system paths may use the runtime root.
// A missing component may advance an rpath search. Invalid paths and other
// errors must never silently turn a present library into an absent weak one.
int Loader::locate(std::string_view path, std::filesystem::path& file) {
    const bool system = system_name(path);
    if (phase != Phase::mapping || (!system && !path.starts_with("/app/")) ||
        !path.ends_with(".dylib") || path.size() >= max_path_bytes) return reject(13);
    // A cache member shadows the on-disk image. Match the entire validated
    // virtual path before doing any native file I/O.
    if (cache.size(path)) { file.clear(); return 0; }
    file = system ? system_root : root;
    path.remove_prefix(system ? 1 : 5);
    std::error_code ec;
    for (;;) {
        const auto slash = path.find('/');
        const auto part = path.substr(0, slash);
        const bool last = slash == path.npos;
        constexpr auto chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-";
        if (part.empty() || part.front() == '.' || part.back() == '.' ||
            part.find_first_not_of(chars) != path.npos) return reject(13);
        file /= std::string(part);
        const auto status = std::filesystem::symlink_status(file, ec);
        if (ec == std::errc::no_such_file_or_directory ||
            status.type() == std::filesystem::file_type::not_found) return reject(2);
        if (ec || !(last ? std::filesystem::is_regular_file(status)
                        : std::filesystem::is_directory(status)) ||
            std::filesystem::canonical(file, ec) != file || ec) return reject(13);
        if (last) return 0;
        path.remove_prefix(slash + 1);
    }
}

int Loader::stat(std::string_view path, DarwinStat& result) {
    std::filesystem::path file;
    if (locate(path, file)) return -1;
    std::error_code ec;
    result.size = file.empty() ? cache.size(path) : std::filesystem::file_size(file, ec);
    return ec ? reject(5) : 0;
}

int Loader::fstat(int fd, DarwinStat& result) {
    if (fd < 0 || active != fd) return reject(9);
    result.size = libraries[count - 1].file_size;
    return 0;
}

int Loader::getpath(int fd, std::span<u8> dest) {
    if (fd < 0 || active != fd) return reject(9);
    const auto& path = paths[count];
    if (dest.size() <= path.size()) return reject(14);
    std::memcpy(dest.data(), path.c_str(), path.size() + 1);
    return 0;
}

int Loader::open(std::string_view path) {
    if (active != -1 || count == libraries.size()) return reject(24);
    std::filesystem::path file;
    if (locate(path, file)) return -1;
    const u64 base = library_base + count * max_image;
    libraries[count] = file.empty() ? cache.take(path) : map_macho(file, Kind::library, base);
    for (size_t i = 0; i < system_code.size(); ++i) {
        const auto& lib = system_libraries[i];
        if (path != lib.path) continue;
        if (system_code[i] || !lib.matches(libraries[count])) throw std::runtime_error(lib.invalid);
        system_code[i] = libraries[count].code;
    }
    paths[++count] = path;
    active = static_cast<int>(count) + 2; // guest-local descriptor, never a native handle
    return active;
}

int Loader::close(int fd) {
    if (fd < 0 || active != fd) return reject(9);
    for (const auto& seg : libraries[count - 1].segments)
        if (!seg.mapped) return reject(22);
    active = -1;
    return 0;
}

bool Loader::pread(int fd, std::span<u8> dest, u64 offset) {
    if (fd < 0 || active != fd || !contains(0, 4096, offset, dest.size())) {
        reject(active != fd || fd < 0 ? 9 : 22);
        return false;
    }
    std::copy_n(libraries[count - 1].bytes.data() + offset, dest.size(), dest.data());
    return true;
}

int Loader::munmap(u64 address, u64 size, ThreadData* caller) {
    if (address % kPageSize || memory.release(address, size)) return reject(22, caller);
    return 0;
}

u64 Loader::mmap(u64 address, u64 size, u32 prot, u32 flags, int fd, u64 offset,
                 ThreadData* caller) {
    if (flags == 0x1002) { // MAP_ANON | MAP_PRIVATE, no fixed placement
        if (fd != -1 || offset || address || !size) return reject(22, caller);
        const auto status = memory.allocate(size, prot, address);
        if (status) return reject(status == no_space ? 12 : 13, caller);
        return address;
    }
    if (active == -1 || (fd != active && fd != -1)) return reject(9, caller);
    auto& lib = libraries[count - 1];
    for (auto& s : lib.segments) {
        if (s.mapped || size != s.size || prot != s.protection) continue;
        if (!s.offset) {
            if (address || flags != 2 || fd != active || offset) continue;
        } else {
            if (!lib.segments.front().mapped || address != lib.base + s.offset) continue;
            if (s.file_size) {
                if (flags != 0x12 || fd != active || offset != s.file_offset) continue;
            } else if (flags != 0x1012 || fd != -1 || offset) continue;
        }
        s.mapped = true;
        ++mappings;
        return lib.base + s.offset;
    }
    return reject(22, caller);
}
} // namespace a64
