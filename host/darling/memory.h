// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "lane.h"
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace darling {
// The server owns a kernel mapping for each backing. A task receives a
// reference only when vm_allocate, vm_map or OOL copyout actually succeeds.
struct Backing {
    Handle handle = static_cast<Handle>(-1);
    uint8_t* bytes = nullptr;
    Word extent;
    explicit Backing(Word size);
    ~Backing();
    Backing(const Backing&) = delete;
    Backing& operator=(const Backing&) = delete;
};

struct Entry {
    std::shared_ptr<Backing> backing;
    Word offset = 0, length = 0, protection = 0, data_offset = 0;
};

struct Changes {
    Updates wire{};
    std::array<std::shared_ptr<Backing>, 2> stores{};
    Word count = 0;
};

class AddressSpace {
    std::vector<std::weak_ptr<Backing>> stores;
    std::map<uint64_t, Entry> mappings;
    uint64_t next = kVmBase;
    std::shared_ptr<Backing> create(Word size);
    Word install(Entry view, uint64_t& address, Changes& changes);
public:
    Word allocate(uint64_t size, Word flags, uint64_t& address, Changes& changes);
    Word deallocate(uint64_t address, uint64_t size, Changes& changes);
    Word make_entry(uint64_t offset, uint64_t size, Word permission, const Entry* parent, Entry& out);
    Word map(const Entry& entry, uint64_t size, uint64_t offset, Word flags, bool copy,
             Word protection, Word maximum, uint64_t& address, Changes& changes);
    Word copyout(std::span<const uint8_t> bytes, uint64_t& address, Changes& changes);
    void clear() { mappings.clear(); }
    Word mapped() const { return static_cast<Word>(mappings.size()); }
    Word live() const;
};

// Only server code can grant a section. The host installs it in a private
// table, applies protection and bounds on every guest load/store, and closes
// the native handle immediately after mapping it.
bool prepare_grants(Handle process, Changes& changes);
bool send_grants(Handle channel, const Changes& changes);
class LocalViews {
    struct NativeView {
        uint8_t* base = nullptr;
        Word extent = 0;
    };
    std::array<NativeView, kMaxRegions> native{};
    void release(Word i);
public:
    std::array<GuestRegion, kMaxRegions> regions{};
    bool apply(Handle channel, const Updates& updates);
    void clear();
};
} // namespace darling
