// SPDX-License-Identifier: GPL-3.0-or-later
// Task-port messages from the pinned XNU task.defs, vm_map.defs and
// mach_vm.defs. This is a narrow LP64 MIG server. All replies travel
// through the same send-once queue as a user-space service response.
#include "task.h"

namespace darling {
namespace {
using namespace mach;
constexpr Word get_special = 3409, set_special = 3410, bootstrap_port = 4;
constexpr Word make_entry_64 = 3825, make_entry = 4817, vm_map = 4811;
constexpr Word bad_id = Word(-303), bad_args = Word(-304);
constexpr Word invalid_object = 29, invalid_argument = 4;

bool ndr(const uint8_t* bytes, Word at) {
    return get(bytes, at) == 0 && get(bytes, at + 4) == 1;
}
} // namespace

Word Ports::Task::dispatch_mig(std::span<const uint8_t> bytes, const Descriptors& desc,
                               const Ref& reply, Changes* changes) {
    const auto* in = bytes.data();
    const auto request = get<Header>(in, 0);
    const bool is_complex = (request.bits & complex) != 0;
    if (desc.ool_at || desc.count > 1) return invalid_type;
    Ref object;
    if (desc.count) {
        const auto& d = desc.ports[0];
        if (d.disposition != copy_send) return invalid_type;
        if (d.name) {
            auto* right = lookup(d.name);
            if (!right || !right->sends || !right->port->alive) return 0x1000000a;
            object = right->port;
        }
    }
    // Reserve before changing the bootstrap reference or address space.
    // Even a full receive queue must be able to accept this reply.
    if (!reply->owner->reserve(*reply)) return send_timeout;
    Envelope msg{};
    msg.send_once = true;
    msg.message.flags = DSQ_NODE_INLINE;
    auto* out = msg.message.msg;
    auto finish = [&](Word length) -> Word {
        msg.message.size = static_cast<uint16_t>(length);
        put(out, 0, Header{move_once | (msg.complex_body ? complex : 0), length,
                           0, 0, 0, request.id + 100});
        require(reply->owner->publish(*reply, std::move(msg)) == 0);
        return 0;
    };
    auto result = [&](Word code) {
        put(out, 28, 1u); // little-endian NDR
        put(out, 32, code);
        return finish(36);
    };
    auto descriptor = [&](Ref port) {
        msg.complex_body = true;
        put(out, 24, 1u);
        msg.carried.push_back({28, std::move(port), false});
    };
    auto valid_object_request = [&](Word length) {
        return is_complex && desc.count == 1 && bytes.size() == length && ndr(in, 40);
    };

    switch (request.id) {
    case get_special:
        if (is_complex || bytes.size() != 36 || !ndr(in, 24)) return result(bad_args);
        if (get(in, 32) != bootstrap_port) return result(invalid_argument);
        descriptor(bootstrap);
        return finish(40);
    case set_special:
        if (!valid_object_request(52)) return result(bad_args);
        if (get(in, 48) != bootstrap_port) return result(invalid_argument);
        bootstrap = object;
        return result(0);
    case make_entry:
    case make_entry_64: {
        if (!valid_object_request(68)) return result(bad_args);
        if (object && !object->entry) return result(invalid_object);
        Entry entry;
        const Word error = space.make_entry(get<uint64_t>(in, 56), get<uint64_t>(in, 48),
                                            get(in, 64), object ? &*object->entry : nullptr, entry);
        if (error) return result(error);
        auto port = std::make_shared<Port>(Port{nullptr, 0, 0, 0});
        port->entry = entry;
        descriptor(std::move(port));
        put(out, 44, 1u);
        put(out, 48, uint64_t(entry.length - entry.data_offset));
        return finish(56);
    }
    case vm_map: {
        if (!valid_object_request(100)) return result(bad_args);
        if (!object || !object->entry) return result(invalid_object);
        if (!changes || get<uint64_t>(in, 48) || get<uint64_t>(in, 64) ||
            get(in, 84) > 1 || get(in, 96) != 1) return result(invalid_argument);
        uint64_t address = 0;
        const Word error = space.map(*object->entry, get<uint64_t>(in, 56), get<uint64_t>(in, 76),
                                     get(in, 72), get(in, 84) != 0, get(in, 88), get(in, 92),
                                     address, *changes);
        if (error) return result(error);
        put(out, 28, 1u);
        put(out, 36, address);
        return finish(44);
    }
    default: return result(bad_id);
    }
}
} // namespace darling
