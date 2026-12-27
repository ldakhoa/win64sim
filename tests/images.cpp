// SPDX-License-Identifier: GPL-3.0-or-later
#include "loader.h"
#include "macho.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace a64;
#define CHECK(test) do { if (!(test)) { \
    std::fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #test); \
    std::exit(1); } } while (false)

namespace {
u64 word(const Loader& l, u64 address) {
    auto p = l.readable(address, 8);
    CHECK(p);
    u64 value;
    std::memcpy(&value, p, sizeof value);
    return value;
}

// Stage the dyld-owned public array just as the ARM64 guest linker does.
u64 stage_library(Loader& l, const PublishedImage& library) {
    u64 address = l.mmap(0, kPageSize, 3, 0x1002, -1, 0);
    CHECK(address != ~0ull);
    auto* payload = l.writable(address, kPageSize);
    CHECK(payload && !l.executable(address));
    const ImageInfo entry{library.address, address + sizeof(ImageInfo), 0};
    std::memcpy(payload, &entry, sizeof entry);
    std::memcpy(payload + sizeof entry, library.path.data(), library.path.size());
    AllImageInfos info;
    info.self = ProcessInfo::live_address;
    info.linker = dyld_base;
    info.initial_count = info.count = 1;
    info.array = address;
    info.timestamp = mach_ticks();
    auto* out = l.writable(info.self, sizeof info);
    CHECK(out && info.timestamp);
    std::memcpy(out, &info, sizeof info);
    return address;
}

void test_loader(const std::filesystem::path& dir) {
    Loader l(dir / "linked.macho");
    CHECK(l.preparing() && l.dyld.slide != 0 && l.executable(l.dyld.entry));
    CHECK(!l.executable(l.main.entry) && !l.writable(l.dyld.code, 4));
    CHECK(!l.finish(l.main.entry + 4));
    const auto argv = l.arguments()[1];
    CHECK(word(l, argv - 16) == main_base && word(l, argv - 8) == 1);
    CHECK(word(l, argv + 8) == 0 && word(l, argv + 16) == 0);
    CHECK(word(l, helper_table + 8) == helper_stubs && !l.writable(helper_table, 1));
    CHECK(l.open("/app/../libleaf.dylib") < 0 && l.open("/app/leaf.dll") < 0);
    CHECK(l.open("/app/a\\b.dylib") < 0 && l.open("libleaf.dylib") < 0);
    const int fd = l.open("/app/libleaf.dylib");
    CHECK(fd >= 0 && l.open("/app/libcalc.dylib") < 0 && !l.finish(l.main.entry));
    CHECK(!l.readable(library_base, 1) && l.close(fd) == -1 && !l.finish(l.main.entry));
    std::array<u8, 4096> header{};
    CHECK(!l.pread(-1, header, 0) && !l.pread(fd, header, 1) && l.pread(fd, header, 0));
    CHECK(!l.readable(library_base, 1) && l.close(fd + 1) == -1);
    auto lib = map_macho(dir / "libleaf.dylib", Kind::library, library_base);
    CHECK(lib.slide == library_base && !lib.segments.empty());
    for (const auto& s : lib.segments) {
        const auto address = s.offset ? library_base + s.offset : 0;
        const auto flags = s.offset ? 0x12u : 2u;
        CHECK(!l.readable(library_base + s.offset, 1));
        CHECK(l.mmap(address + 1, s.size, s.protection, flags, fd, s.offset) == ~0ull);
        CHECK(l.mmap(address, s.size + 1, s.protection, flags, fd, s.offset) == ~0ull);
        CHECK(l.mmap(address, s.size, 7, flags, fd, s.offset) == ~0ull);
        CHECK(l.mmap(address, s.size, s.protection, flags, fd, s.offset) == library_base + s.offset);
        CHECK(l.mmap(address, s.size, s.protection, flags, fd, s.offset) == ~0ull);
        CHECK(l.readable(library_base + s.offset, s.size));
        CHECK(!l.readable(library_base + s.offset + s.size - 1, 2));
    }
    CHECK(!std::memcmp(header.data(), l.readable(library_base, header.size()), header.size()));
    CHECK(!l.close(fd) && l.close(fd) == -1 && !l.pread(fd, header, 0));
    CHECK(!l.executable(lib.code) && l.library_count() == 1 && l.segment_count() == lib.segments.size());
    CHECK(!l.writable(l.main.entry, 1) && !l.writable(lib.code, 1));
    u64 got = 0;
    for (const auto& s : l.main.segments)
        if (s.constant) got = l.main.base + s.offset;
    CHECK(got && l.writable(got, 8));
    const PublishedImage list[]{{main_base, "/app/linked.macho"}, {library_base, "/app/libleaf.dylib"}};
    CHECK(!l.publish(list));
    const u64 live = stage_library(l, list[1]);
    CHECK(!l.finish(l.main.entry) && l.publish(list));
    CHECK(!l.writable(ProcessInfo::live_address, 1));
    CHECK(!l.munmap(live, kPageSize));
    const u64 snapshot = ProcessInfo::snapshot_address;
    CHECK(word(l, snapshot) == (2ull << 32 | 17));
    CHECK(!l.writable(snapshot, 1) && word(l, snapshot + 104) == snapshot);
    const u64 entries = word(l, snapshot + 8);
    CHECK(word(l, entries) == main_base && word(l, entries + 24) == library_base);
    CHECK(!l.writable(entries, 1) && !l.readable(live, 1));
    const auto path = word(l, entries + 32);
    const char expected[] = "/app/libleaf.dylib";
    const auto* stored = l.readable(path, sizeof expected);
    CHECK(!l.writable(path, 1) && stored && !std::memcmp(stored, expected, sizeof expected));
    CHECK(l.before_initializers() && l.main_called());
    CHECK(l.finish(l.main.entry) && !l.preparing());
    CHECK(!l.finish(l.main.entry) && !l.executable(l.dyld.entry));
    CHECK(l.executable(l.main.entry) && l.executable(lib.code) && l.executable(l.main.stubs));
    CHECK(!l.executable(got) && !l.executable(l.main.entry + 1) && !l.executable(main_base));
    CHECK(!l.writable(got, 1) && l.readable(got, 8));
    CHECK(l.open("/app/libcalc.dylib") < 0);
}

void test_startup(const std::filesystem::path& dir) {
    Loader l(dir / "startup.macho");
    CHECK(l.main.has_initializers && word(l, helper_table) == 18);
    for (u32 i = 1; i <= 67; ++i) {
        const bool present = i <= 9 || (i >= 12 && i <= 16) || (i >= 22 && i <= 29) ||
                             i == 37 || i == 48 || i == 54 || i == 55 ||
                             (i >= 59 && i <= 61) || i == 66 || i == 67;
        CHECK(word(l, helper_table + 8 * i) == (present ? helper_stubs + 8 * (i - 1) : 0));
        CHECK(l.helper_enabled(i) == present);
    }
    CHECK(!l.helper_enabled(0) && !l.helper_enabled(68));
    CHECK(l.writable(guest_errno, 4) && !l.writable(guest_errno, 5));
    CHECK(!l.before_initializers() && !l.main_called() && !l.finish(l.main.entry));
    DarwinStat by_path, by_fd;
    const auto error = [&] { return *l.readable(guest_errno, 1); };
    CHECK(l.stat("/app/Missing/libtop.dylib", by_path) == -1 && error() == 2);
    for (auto path : {"/app/../top.dylib", "/app//libtop.dylib", "/app/Modules/../libtop.dylib",
                      "/app/Modules/./libtop.dylib", "/app/Modules/libtop.dylib:stream",
                      "C:/Modules/libtop.dylib", "/app/Modules/libtop.dll"})
        CHECK(l.stat(path, by_path) == -1 && error() == 13);
    const auto file = dir / "Modules/libtop.dylib";
    const char name[] = "/app/Modules/libtop.dylib";
    CHECK(!l.stat(name, by_path) && by_path.mode == 0100444 && by_path.links == 1);
    CHECK(by_path.size == std::filesystem::file_size(file) && !l.library_count());
    const int fd = l.open(name);
    CHECK(fd >= 0 && l.fstat(-1, by_fd) == -1 && error() == 9);
    CHECK(!l.fstat(fd, by_fd) && by_fd.size == by_path.size);
    std::array<u8, max_path_bytes> path{};
    CHECK(l.getpath(fd, {path.data(), sizeof(name) - 1}) == -1 && error() == 14);
    CHECK(!l.getpath(fd, path) && !std::memcmp(path.data(), name, sizeof name));
    PublishedImage list[]{{main_base, "/app/startup.macho"}, {library_base, name}};
    CHECK(!l.publish(list));
    const auto lib = map_macho(file, Kind::library, library_base);
    CHECK(lib.has_initializers);
    u64 got = 0, bss = 0;
    for (const auto& s : lib.segments) {
        const auto address = library_base + s.offset;
        if (s.constant) got = address;
        if (!s.file_size) {
            CHECK(s.offset && s.protection == 3);
            bss = address;
            CHECK(l.mmap(address, s.size, s.protection, 0x12, fd, s.file_offset) == ~0ull);
            CHECK(l.mmap(address, s.size, s.protection, 0x1012, fd, 0) == ~0ull);
            CHECK(l.mmap(address, s.size, s.protection, 0x1012, -1, 0) == address);
            const auto p = l.readable(address, s.size);
            CHECK(p && std::all_of(p, p + s.size, [](u8 v) { return v == 0; }));
        } else {
            if (bss) {
                CHECK(s.offset != s.file_offset);
                CHECK(l.mmap(address, s.size, s.protection, 0x12, fd, s.offset) == ~0ull);
            }
            CHECK(l.mmap(s.offset ? address : 0, s.size, s.protection, s.offset ? 0x12 : 2,
                         fd, s.file_offset) == address);
        }
    }
    CHECK(got && bss && lib.segments.back().offset > lib.segments.back().file_offset);
    CHECK(!l.close(fd) && l.getpath(fd, path) == -1 && l.fstat(fd, by_fd) == -1);
    const u64 live = stage_library(l, list[1]);
    auto* payload = l.writable(live, sizeof(ImageInfo) + 1);
    CHECK(payload);
    payload[0] ^= 4;
    CHECK(!l.publish(list));
    payload[0] ^= 4;
    payload[sizeof(ImageInfo)] ^= 1;
    CHECK(!l.publish(list));
    payload[sizeof(ImageInfo)] ^= 1;
    CHECK(!l.publish({list, 1}));
    list[1].path = "/app/libtop.dylib";
    CHECK(!l.publish(list));
    list[1].path = name;
    list[1].address += 4;
    CHECK(!l.publish(list));
    list[1].address = library_base;
    CHECK(l.writable(got, 8) && l.publish(list) && !l.publish(list));
    CHECK(!l.writable(got, 8) && l.writable(bss, 4) && !l.executable(lib.code));
    CHECK(l.open(name) == -1 && !l.main_called() && !l.finish(l.main.entry));
    CHECK(l.before_initializers() && l.initializing() && !l.before_initializers());
    CHECK(l.executable(l.dyld.entry) && l.executable(lib.code) && l.executable(l.main.code));
    CHECK(!l.writable(got, 8) && l.writable(bss, 4) && !l.finish(l.main.entry));
    CHECK(l.main_called() && !l.main_called() && !l.initializing());
    CHECK(!l.executable(lib.code) && !l.finish(l.main.entry + 4) && l.finish(l.main.entry));
    CHECK(!l.helper_enabled(h_open) && !l.executable(l.dyld.entry) && l.executable(lib.code));
}

void test_self_rebase(const std::filesystem::path& dir) {
    Loader l(dir / "Runtime/full/console.macho");
    CHECK(l.dyld.dynamic && l.dyld.slide != 0 && l.dyld.segments.size() == 4);
    CHECK(!l.writable(l.dyld.entry, 4) && !l.writable(l.dyld.base + 3 * kPageSize, 1));
    const auto constant = l.dyld.base + kPageSize, data = constant + kPageSize;
    CHECK(l.writable(constant, 8) && l.writable(data, 8) && !l.executable(data));
    CHECK(word(l, constant) == word(l, data));
    const auto encoded = word(l, constant);
    const auto pointer = encoded + (encoded < max_image ? l.dyld.base : l.dyld.slide);
    CHECK(l.readable(pointer, 1) && !l.writable(pointer, 1));
    const int fd = l.open("/app/libleaf.dylib");
    CHECK(fd >= 0 && l.mmap(0, kPageSize, 5, 2, fd, 0) == library_base);
    const auto lib = map_macho(dir / "libleaf.dylib", Kind::library, library_base);
    for (const auto& seg : lib.segments)
        if (seg.offset) {
            const auto at = library_base + seg.offset;
            CHECK(l.mmap(at, seg.size, seg.protection, 0x12, fd, seg.file_offset) == at);
        }
    CHECK(!l.close(fd));
    const PublishedImage list[]{{main_base, "/app/console.macho"}, {library_base, "/app/libleaf.dylib"}};
    stage_library(l, list[1]);
    CHECK(l.publish(list));
    CHECK(!l.writable(constant, 8) && !l.writable(data, 8));
    CHECK(l.before_initializers() && l.main_called() && l.finish(l.main.entry));
    CHECK(!l.executable(l.dyld.entry) && !l.helper_enabled(h_sysctlbyname));
}

void test_bundle_runtime(const std::filesystem::path& dir) {
    const auto root = std::filesystem::canonical(dir / "Runtime/full").string();
    for (auto name : {"1", "2"}) {
        const auto file = dir / "Bundles" / name / "Counter.app/Counter";
        Loader app(file, root.c_str());
        CHECK(app.main.dynamic && app.dyld.dynamic && app.preparing());
        // libleaf exists only beside the system linker. App imports must
        // continue to resolve relative to the installed bundle.
        CHECK(app.open("/app/libleaf.dylib") == -1 && app.primary.error == 2);
        CHECK(app.open("/app/../escape.dylib") == -1 && app.primary.error == 13);
        const auto fd = app.open("/usr/lib/system/libsystem_kernel.dylib");
        CHECK(fd >= 0 && app.close(fd) == -1 && app.primary.error == 22);
        const auto kernel = map_macho(dir / "Runtime/full/usr/lib/system/libsystem_kernel.dylib",
                                      Kind::library, library_base);
        CHECK(app.mmap(0, kPageSize, 5, 2, fd, 0) == library_base);
        for (const auto& seg : kernel.segments) {
            if (!seg.offset) continue;
            const auto at = library_base + seg.offset;
            CHECK(app.mmap(at, seg.size, seg.protection, 0x12, fd, seg.file_offset) == at);
        }
        CHECK(!app.close(fd));
    }
}

void test_direct(const std::filesystem::path& dir) {
    Loader l(dir / "hello.macho");
    CHECK(!l.preparing() && l.executable(l.main.entry));
    CHECK(!l.readable(launch_data, 1) && !l.executable(dyld_base));
    CHECK(!l.writable(l.main.code, 4) && l.open("/app/libleaf.dylib") < 0);
}
} // namespace

int main(int argc, char** argv) {
    CHECK(argc == 2);
    test_direct(argv[1]);
    test_loader(argv[1]);
    test_startup(argv[1]);
    test_self_rebase(argv[1]);
    test_bundle_runtime(argv[1]);
    std::puts("Image mapping, helper descriptors, slide, entry and data protections passed");
}
