// SPDX-License-Identifier: GPL-3.0-or-later
// The named entry and map rules follow x86Sim's pinned Darling
// duct-tape/src/memory.c, constrained to the guest's data-only mappings.
#include "memory.h"
#include <algorithm>
#include <cstring>

namespace darling {
namespace {
constexpr Word invalid_address = 1, protection_failure = 2, no_space = 3;
constexpr Word invalid_argument = 4, shortage = 6;
constexpr Word anywhere = 1, named_create = 0x020000, data_address = 0x100000;
constexpr uint64_t mask = kPageSize - 1;

Word rounded(uint64_t size) {
    if (!size || size > kMaxRegionSize) return 0;
    return static_cast<Word>((size + mask) & ~mask);
}
} // namespace

Word AddressSpace::live() const {
    return static_cast<Word>(std::count_if(stores.begin(), stores.end(),
                             [](const auto& s) { return !s.expired(); }));
}

std::shared_ptr<Backing> AddressSpace::create(Word size) {
    std::erase_if(stores, [](const auto& s) { return s.expired(); });
    // Entries in transit can outlive both their original name and view.
    if (!size || size > kMaxRegionSize || stores.size() >= 2 * kMaxRegions) return {};
    auto store = std::make_shared<Backing>(size);
    if (!store->bytes) return {};
    stores.emplace_back(store);
    return store;
}

Word AddressSpace::install(Entry view, uint64_t& address, Changes& changes) {
    if (mappings.size() >= kMaxRegions || changes.count >= changes.stores.size() ||
        next > UINT64_MAX - kMaxRegionSize - kPageSize) return no_space;
    const auto slot = changes.count++;
    address = next;
    next += view.length + kPageSize;
    changes.stores[slot] = view.backing;
    changes.wire.add[slot] = {address, view.length, view.offset, view.backing->extent, view.protection, 0};
    mappings.emplace(address, std::move(view));
    return 0;
}

Word AddressSpace::allocate(uint64_t size, Word flags, uint64_t& address, Changes& changes) {
    const Word length = rounded(size);
    if (!length || flags != anywhere) return invalid_argument;
    auto store = create(length);
    if (!store) return shortage;
    return install(Entry{store, 0, length, 3}, address, changes);
}

Word AddressSpace::deallocate(uint64_t address, uint64_t size, Changes& changes) {
    const auto base = address & ~mask;
    const auto it = mappings.find(base);
    if (it == mappings.end()) return invalid_address;
    if (!size || size > kMaxRegionSize || rounded((address - base) + size) != it->second.length)
        return invalid_argument; // only entire rounded views can be removed
    mappings.erase(it);
    changes.wire.remove = base;
    return 0;
}

Word AddressSpace::make_entry(uint64_t offset, uint64_t size, Word permission,
                              const Entry* parent, Entry& out) {
    const Word requested = permission & 3;
    if (!(requested & 1) || (permission & ~(3 | named_create | data_address)) || !rounded(size))
        return invalid_argument;
    if (permission & named_create) {
        if (parent || offset || (permission & data_address)) return invalid_argument;
        const auto length = rounded(size);
        auto store = create(length);
        if (!store) return shortage;
        out = {store, 0, length, requested};
        return 0;
    }
    const Entry* source = parent;
    if (parent) {
        if (offset >= parent->length) return invalid_argument;
        if (permission & data_address) offset += parent->data_offset;
    } else {
        auto it = mappings.upper_bound(offset);
        if (it == mappings.begin()) return invalid_address;
        --it;
        source = &it->second;
        offset -= it->first;
    }
    if (offset >= source->length || size > source->length - offset)
        return parent ? invalid_argument : invalid_address;
    const Word start = static_cast<Word>(offset & ~mask);
    const Word adjust = static_cast<Word>(offset & mask);
    out = {source->backing, source->offset + start, rounded(size + adjust),
           requested & source->protection, (permission & data_address) ? adjust : 0};
    return 0;
}

Word AddressSpace::map(const Entry& entry, uint64_t size, uint64_t offset, Word flags, bool copy,
                       Word protection, Word maximum, uint64_t& address, Changes& changes) {
    if ((flags & ~data_address) != anywhere || !rounded(size) || offset >= entry.length)
        return invalid_argument;
    if (!(protection & 1) || (protection & ~maximum) || (maximum & ~entry.protection))
        return protection_failure;
    if (flags & data_address) offset += entry.data_offset;
    if (offset >= entry.length || size > entry.length - offset) return invalid_argument;
    const auto adjust = static_cast<Word>(offset & mask);
    const auto length = rounded(size + adjust);
    Entry view{entry.backing, entry.offset + static_cast<Word>(offset & ~mask), length, protection};
    if (copy) {
        auto store = create(length);
        if (!store) return shortage;
        std::memcpy(store->bytes, view.backing->bytes + view.offset, length);
        view.backing = std::move(store);
        view.offset = 0;
    }
    const auto result = install(std::move(view), address, changes);
    if (!result && (flags & data_address)) address += adjust;
    return result;
}

Word AddressSpace::copyout(std::span<const uint8_t> bytes, uint64_t& address, Changes& changes) {
    if (bytes.empty() || bytes.size() > max_ool) return invalid_argument;
    const auto length = rounded(bytes.size());
    auto store = create(length);
    if (!store) return shortage;
    std::memcpy(store->bytes, bytes.data(), bytes.size());
    return install(Entry{store, 0, length, 3}, address, changes);
}
} // namespace darling
