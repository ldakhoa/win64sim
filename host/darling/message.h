// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "lane.h"
#include <cstring>
#include <span>

namespace darling::mach {
// LP64 Darwin descriptors are 4-byte packed, including the 64-bit address
// at byte 28. Access the wire data with memcpy, never aligned casts.
constexpr Word complex = 0x80000000, invalid_header = 0x10000010;
constexpr Word invalid_memory = 0x1000000c, invalid_type = 0x1000000f;
constexpr Word port_size = 12, ool_size = 16, descriptors_at = 28;
constexpr Word max_descriptors = (DSQ_MSG_MAX - descriptors_at) / port_size;
constexpr Word move_receive = 16, move_send = 17, move_once = 18, copy_send = 19, make_send = 20, make_once = 21;
struct Header {
    Word bits, size, remote, local, voucher, id;
};
static_assert(sizeof(Header) == DSQ_MSG_MIN);

template<typename T = Word> T get(const uint8_t* bytes, Word at) {
    T value;
    std::memcpy(&value, bytes + at, sizeof value);
    return value;
}

template<typename T> void put(uint8_t* bytes, Word at, T value) {
    std::memcpy(bytes + at, &value, sizeof value);
}

struct PortDescriptor {
    Word at, name, disposition;
};

struct Descriptors {
    std::array<PortDescriptor, max_descriptors> ports{};
    Word count = 0;
    Word ool_at = 0, ool_length = 0;
    uint64_t ool_address = 0;
};

// Both endpoints validate the shape. The host then resolves an optional
// guest span. Only the server can resolve names and change user references.
inline Word decode(std::span<const uint8_t> data, Descriptors& out) {
    out = {};
    const auto* bytes = data.data();
    if (data.size() < DSQ_MSG_MIN || data.size() > DSQ_MSG_MAX || data.size() % 4) return invalid_header;
    if (!(get(bytes, 0) & complex)) return 0;
    if (data.size() < descriptors_at) return invalid_header;
    const Word count = get(bytes, 24);
    if (count > max_descriptors) return invalid_header;
    Word at = descriptors_at;
    for (Word i = 0; i < count; ++i) {
        if (at + port_size > data.size()) return invalid_header;
        const Word flags = get(bytes, at + 8);
        switch (flags >> 24) {
        case 0: // mach_msg_port_descriptor_t
            if (get(bytes, at + 4) || (flags & 0xffff)) return invalid_header;
            out.ports[out.count++] = {at, get(bytes, at), (flags >> 16) & 0xff};
            at += port_size;
            break;
        case 1: // mach_msg_ool_descriptor64_t
            if (at + ool_size > data.size()) return invalid_header;
            // One non-destructive PHYSICAL_COPY or VIRTUAL_COPY per message.
            if (out.ool_at || (flags & 0x00fffeff)) return invalid_type;
            out.ool_at = at;
            out.ool_address = get<uint64_t>(bytes, at);
            out.ool_length = get(bytes, at + 12);
            if (out.ool_length > max_ool || (out.ool_length &&
                (!out.ool_address || out.ool_address > UINT64_MAX - out.ool_length))) return invalid_memory;
            at += ool_size;
            break;
        default: return invalid_type;
        }
    }
    return 0;
}
} // namespace darling::mach
