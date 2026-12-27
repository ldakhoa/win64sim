// SPDX-License-Identifier: GPL-3.0-or-later
#include "session.h"
#include <cstring>
#include <stdexcept>

namespace darling {
namespace {
void check(bool ok) {
    if (!ok) throw std::runtime_error("invalid Darling RPC");
}

struct Request {
    Word size = 0;
    uint8_t bytes[DSERVER_RPC_RING_BYTES]{};

    template<class Call> Call decode() const {
        static_assert(sizeof(Call) <= sizeof bytes);
        check(size == sizeof(Call));
        Call call;
        std::memcpy(&call, bytes, sizeof call);
        return call;
    }
};

template<class Reply> void publish(const Child& c, Cursor& cursor, const Reply& message) {
    auto& ring = c.ep.lane->ring;
    check(dserver_rpc_ring_push(&ring.replies, &cursor.replies, &message, sizeof message) ==
          DSERVER_RPC_RING_OK);
    if (dserver_rpc_ring_complete(&ring) && !notify(c.ep.reply))
        throw std::runtime_error("reply doorbell failed");
}
} // namespace

void Session::reply(const Child& c, Word status, const Output& data) {
    auto& lane = *c.ep.lane;
    check(data.size <= lane.output.size());
    if (data.size) std::memcpy(lane.output.data(), data.bytes.data(), data.size);
    lane.result_size = data.size;
    check(prepare_grants(c.process, changes));
    lane.updates = changes.wire;
    publish(c, cursor, dserver_rpc_replyhdr_t{number, static_cast<int>(status)});
    // On POSIX the normal wake byte, when armed, must precede SCM_RIGHTS.
    check(send_grants(c.ep.reply, changes));
    changes = {};
}

void Session::return_name(const Child& c, Word value) {
    c.ep.lane->result_size = 0;
    c.ep.lane->updates = {};
    if (number == dserver_callnum_task_self_trap)
        publish(c, cursor, dserver_rpc_reply_task_self_trap_t{{number, 0}, {value}});
    else
        publish(c, cursor, dserver_rpc_reply_mach_reply_port_t{{number, 0}, {value}});
}

void Session::dispatch(Ports& ports, Word id, const Child& c, bool worker) {
    auto& lane = *c.ep.lane;
    Request request;
    check(!pending && dserver_rpc_ring_pop(&lane.ring.requests, &cursor.requests,
          request.bytes, sizeof request.bytes, &request.size) == DSERVER_RPC_RING_OK);
    dserver_rpc_callhdr_t header;
    check(request.size >= sizeof header);
    std::memcpy(&header, request.bytes, sizeof header);
    check(c.pid && header.pid == c.pid && header.architecture == dserver_rpc_architecture_x86_64);
    const bool binding = worker && (phase == Phase::new_task || phase == Phase::checked_out);
    if (binding) check(header.tid && header.tid != c.tid);
    else check(header.tid == (worker ? worker_tid : c.tid));
    number = header.number;
    check(lane.descriptor == (number == dserver_callnum_register_shared_memory ? 0 : -1));
    if (phase == Phase::new_task || binding) {
        check(number == dserver_callnum_checkin);
        const auto b = request.decode<dserver_rpc_call_checkin_t>().body;
        check(!b.is_fork && !b.stack_hint && b.lifetime_listener_pipe == -1 && !b.parent_pid);
        if (binding) worker_tid = header.tid;
        phase = Phase::checked_in;
        return reply(c, 0);
    }
    if (phase == Phase::checked_in) {
        check(number == dserver_callnum_register_shared_memory);
        const auto b = request.decode<dserver_rpc_call_register_shared_memory_t>().body;
        check(b.memory == 0 && b.address == kSharedAddress && b.size == kPageSize);
        phase = Phase::registered;
        return reply(c, 0);
    }
    check(phase == Phase::registered);
    switch (number) {
    case dserver_callnum_checkout: {
        const auto b = request.decode<dserver_rpc_call_checkout_t>().body;
        check(b.exec_listener_pipe == -1 && !b.executing_macho);
        phase = Phase::checked_out;
        return reply(c, 0);
    }
    case dserver_callnum_task_self_trap:
        request.decode<dserver_rpc_call_task_self_trap_t>();
        return return_name(c, ports.self(id));
    case dserver_callnum_mach_reply_port:
        request.decode<dserver_rpc_call_mach_reply_port_t>();
        return return_name(c, ports.reply_port(id));
    case dserver_callnum_mach_vm_allocate: {
        const auto b = request.decode<dserver_rpc_call_mach_vm_allocate_t>().body;
        check(b.addr == out_address);
        uint64_t address = 0;
        const auto status = ports.vm_allocate(id, b.target, b.size, b.flags, address, changes);
        Output out{};
        if (!status) {
            out.size = sizeof address;
            std::memcpy(out.bytes.data(), &address, sizeof address);
        }
        return reply(c, status, out);
    }
    case dserver_callnum_mach_vm_deallocate: {
        const auto b = request.decode<dserver_rpc_call_mach_vm_deallocate_t>().body;
        return reply(c, ports.vm_deallocate(id, b.target, b.address, b.size, changes));
    }
    case dserver_callnum_mach_port_allocate:
    case dserver_callnum_mach_port_type:
    case dserver_callnum_mach_port_request_notification: {
        Word value = 0, status;
        if (number == dserver_callnum_mach_port_allocate) {
            const auto b = request.decode<dserver_rpc_call_mach_port_allocate_t>().body;
            check(b.name == out_address);
            status = ports.allocate(id, b.target, b.right, value);
        } else if (number == dserver_callnum_mach_port_request_notification) {
            const auto b = request.decode<dserver_rpc_call_mach_port_request_notification_t>().body;
            check(b.previous == out_address);
            status = ports.request_notification(id, b.target, b.name, b.msgid, b.sync, b.notify,
                                                b.notifyPoly, value);
        } else {
            const auto b = request.decode<dserver_rpc_call_mach_port_type_t>().body;
            check(b.ptype == out_address);
            status = ports.type(id, b.target, b.name, value);
        }
        Output out{};
        if (!status) {
            out.size = sizeof value;
            std::memcpy(out.bytes.data(), &value, sizeof value);
        }
        return reply(c, status, out);
    }
    case dserver_callnum_mach_port_insert_right: {
        const auto b = request.decode<dserver_rpc_call_mach_port_insert_right_t>().body;
        return reply(c, ports.insert(id, b.target, b.name, b.poly, b.polyPoly));
    }
    case dserver_callnum_mach_port_deallocate: {
        const auto b = request.decode<dserver_rpc_call_mach_port_deallocate_t>().body;
        return reply(c, ports.deallocate(id, b.target, b.name));
    }
    case dserver_callnum_mach_port_mod_refs: {
        const auto b = request.decode<dserver_rpc_call_mach_port_mod_refs_t>().body;
        return reply(c, ports.mod_refs(id, b.target, b.name, b.right, b.delta));
    }
    case dserver_callnum_mach_msg_overwrite: {
        const auto b = request.decode<dserver_rpc_call_mach_msg_overwrite_t>().body;
        check(b.msg == in_address && b.rcv_msg == out_address && b.send_size <= lane.input.size());
        constexpr Word options = 1 | 2 | 4 | 0x10 | 0x100;
        const Word trailer = b.option & 0x0f000000;
        if (!(b.option & 3) || (b.option & ~(options | 0x03000000)) || b.priority ||
            (trailer && trailer != 0x01000000 && trailer != 0x03000000)) return reply(c, invalid_data);
        const Word ool_size = lane.ool_size;
        check(ool_size <= lane.ool.size() && (!ool_size || (b.send_size && (b.option & 1))));
        pending = Pending{b, {}, {}, bool(b.option & 1), Clock::now()};
        // Copy exactly once. Never use client-controlled bytes again when
        // resuming a blocked send or the receive half of a combined call.
        if (b.send_size) std::memcpy(pending->input.data(), lane.input.data(), b.send_size);
        if (ool_size) pending->ool.assign(lane.ool.begin(), lane.ool.begin() + ool_size);
        return;
    }
    default:
        throw std::runtime_error("unsupported Darling RPC");
    }
}

Clock::time_point Session::deadline() const {
    if (pending && (pending->call.option & (pending->sending ? 0x10 : 0x100)))
        return pending->started + std::chrono::milliseconds(pending->call.timeout);
    return Clock::time_point::max();
}

// A blocked Mach call suspends this session only. A resumed combined call
// must never enqueue its request twice.
bool Session::progress(Ports& ports, Word id, const Child& c) {
    if (!pending) return false;
    auto& p = *pending;
    Word status = 0;
    bool sent = false;
    Output out{};
    if (p.sending) {
        status = ports.send(id, {p.input.data(), p.call.send_size}, p.ool, &changes);
        if (status == send_timeout && Clock::now() < deadline()) return false;
        sent = !status;
        p.sending = false;
        p.started = Clock::now();
    }
    if (!status && (p.call.option & 2)) {
        status = ports.receive(id, p.call.rcv_name, p.call.option, p.call.rcv_size, out, &changes);
        if (status == receive_timeout && Clock::now() < deadline()) return sent;
    }
    pending.reset();
    reply(c, status, out);
    return true;
}

void Session::interrupt(const Child& c) {
    check(pending.has_value());
    const Word status = pending->sending ? 0x10000007 : receive_interrupted;
    pending.reset();
    reply(c, status);
}
} // namespace darling
