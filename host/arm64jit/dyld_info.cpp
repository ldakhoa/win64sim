// SPDX-License-Identifier: GPL-3.0-or-later
// Follows x86Sim linux/arm64jit/{host,handlers,jit}.cpp. The simulator
// writes guest addresses only. Never expose a native pointer or path.
#include "dyld_info.h"
#include <chrono>
#include <cstring>
#include <stdexcept>

namespace a64 {
u64 mach_ticks() {
    using namespace std::chrono;
    using Ticks = duration<u64, std::ratio<1, counter_hz>>;
    return duration_cast<Ticks>(steady_clock::now().time_since_epoch()).count();
}

void ProcessInfo::start(const PublishedImage& main) {
    save({&main, 1}, mach_ticks());
}

void ProcessInfo::save(std::span<const PublishedImage> images, u64 timestamp) {
    for (const auto& image : images)
        if (image.path.empty() || image.path.size() >= max_path_bytes)
            throw std::runtime_error("invalid image path");
    auto& info = snapshot.info;
    info.count = static_cast<u32>(images.size());
    info.array = snapshot_address + offsetof(Snapshot, entries);
    info.linker = dyld_base;
    info.self = snapshot_address;
    info.initial_count = info.count;
    info.timestamp = timestamp;
    info.linker_path = snapshot_address + offsetof(Snapshot, linker_path);
    for (size_t i = 0; i < images.size(); ++i) {
        const u64 name = snapshot_address + offsetof(Snapshot, names) + i * max_path_bytes;
        std::memcpy(snapshot.names[i], images[i].path.data(), images[i].path.size());
        snapshot.names[i][images[i].path.size()] = 0;
        snapshot.entries[i] = {images[i].address, name, 0};
    }
}

bool ProcessInfo::publish(std::span<const PublishedImage> images, const PrivateMemory& memory) {
    if (sealed || images.empty() || images.size() > 1 + max_libraries ||
        live.version != 17 || live.count != images.size() - 1 || live.linker != dyld_base ||
        live.self != live_address || live.initial_count != live.count || !live.timestamp) return false;
    // The incoming array contains libraries only. Verify every record
    // against the mappings before replacing the visible task snapshot.
    const auto* array = memory.readable(live.array, live.count * sizeof(ImageInfo));
    if (live.count && !array) return false;
    for (u32 i = 0; i < live.count; ++i) {
        ImageInfo image;
        std::memcpy(&image, array + i * sizeof image, sizeof image);
        const auto& expected = images[i + 1];
        const auto* path = memory.readable(image.path, expected.path.size() + 1);
        if (image.header != expected.address || !path || path[expected.path.size()] ||
            std::memcmp(path, expected.path.data(), expected.path.size())) return false;
    }
    save(images, live.timestamp);
    sealed = true;
    return true;
}

const u8* ProcessInfo::readable(u64 a, u64 size) const {
    if (contains(live_address, sizeof live, a, size))
        return reinterpret_cast<const u8*>(&live) + (a - live_address);
    if (contains(snapshot_address, sizeof snapshot, a, size))
        return reinterpret_cast<const u8*>(&snapshot) + (a - snapshot_address);
    return nullptr;
}

u8* ProcessInfo::writable(u64 a, u64 size) {
    if (!sealed && contains(live_address, sizeof live, a, size))
        return reinterpret_cast<u8*>(&live) + (a - live_address);
    return nullptr;
}
} // namespace a64
