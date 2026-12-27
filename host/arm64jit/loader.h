// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "dyld_info.h"
#include "helpers.h"
#include "cache.h"
#include "tsd.h"
#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace a64 {
// Guest-only addresses between the return stub and the stack.
constexpr u64 helper_stubs = 0x200004000, launch_data = 0x200008000;
constexpr u64 helper_table = launch_data + 64;
constexpr std::string_view kernel_path = "/usr/lib/system/libsystem_kernel.dylib";
constexpr u32 kernel_svc = 0x100;
enum SystemCall : u32 {
#define PLATFORM(name, number) svc##name = number,
#define PTHREAD(name, number) svc_##name = number,
#include "system.def"
#undef PLATFORM
#undef PTHREAD
};
// Darwin arm64 stat$INODE64. Only the fields used by the guest are populated.
struct DarwinStat {
    u32 device = 0;
    std::uint16_t mode = 0100444, links = 1;
    u8 reserved[88]{};
    u64 size = 0;
    u8 tail[40]{};
};
static_assert(sizeof(DarwinStat) == 144 && offsetof(DarwinStat, size) == 96);

class Loader {
    enum class Phase { running, mapping, published, initializing, initialized };
    Phase phase = Phase::running;
    std::filesystem::path root, system_root;
    FixtureCache cache;
    std::array<u64, 144> args{};
    std::array<Image, max_libraries> libraries;
    std::array<std::string, 1 + max_libraries> paths;
    size_t count = 0;
    std::array<u64, 3> system_code{};
    int active = -1;
    u32 mappings = 0;

    int locate(std::string_view path, std::filesystem::path& file);
    int reject(u32 code, ThreadData* caller = nullptr) {
        (caller ? *caller : primary).error = code;
        return -1;
    }
public:
    Image main, dyld;
    ThreadKeys keys;
    ThreadData primary;
    ProcessInfo process;
    PrivateMemory memory;
    explicit Loader(const std::filesystem::path& path, const char* runtime = nullptr);

    bool preparing() const { return phase != Phase::running; }
    bool initializing() const { return phase == Phase::initializing; }
    bool helper_enabled(u32 slot) const {
        return preparing() && slot && slot <= helper_count && args[8 + slot];
    }
    bool system_call(u32 svc, u64 pc) const;
    std::array<u64, 4> arguments() const;
    size_t library_count() const { return count; }
    u64 library_address(size_t index) const { return libraries.at(index).base; }
    u32 segment_count() const { return mappings; }
    const u8* readable(u64 a, size_t size) const;
    u8* writable(u64 a, size_t size);
    bool executable(u64 a) const;
    bool publish(std::span<const PublishedImage> images);
    bool before_initializers();
    bool main_called();
    bool finish(u64 entry);

    int stat(std::string_view path, DarwinStat& result);
    int fstat(int fd, DarwinStat& result);
    int getpath(int fd, std::span<u8> dest);
    int open(std::string_view path);
    int munmap(u64 address, u64 size, ThreadData* caller = nullptr);
    int close(int fd);
    bool pread(int fd, std::span<u8> dest, u64 offset);
    u64 mmap(u64 address, u64 size, u32 prot, u32 flags, int fd, u64 offset,
             ThreadData* caller = nullptr);
};

int run_guest(Loader& loader, const DarwinApi* api);
} // namespace a64
