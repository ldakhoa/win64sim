// SPDX-License-Identifier: GPL-3.0-or-later
#include "memory.h"
#include "../launcher/native.h"
#include "../simfb/protocol.h"
#include <optional>
#include "message.h"
#include <charconv>
#include <cstring>
#include <limits>
#include <mutex>

using namespace darling;
namespace {
thread_local Endpoint channel{};
thread_local Cursor* cursor = nullptr;
thread_local bool checked_in = false, parked = false;
Endpoint second{};
Cursor primary_cursor{}, worker_cursor{};
LocalViews views;
std::recursive_mutex memory;

void protect(bool lock) {
    if (lock) memory.lock();
    else memory.unlock();
}

bool checkin() {
    checked_in = dserver_rpc_checkin(false, 0, nullptr, -1) == 0 &&
                 dserver_rpc_register_shared_memory(0, kSharedAddress, kPageSize) == 0;
    return checked_in;
}

bool enter_worker() {
    channel = second;
    // The ring survives a pthread_join. Continue from the last consumed
    // sequence rather than resetting it when a native thread ID is reused.
    cursor = &worker_cursor;
    return checkin();
}

bool leave_thread() {
    if (!checked_in) return true;
    if (dserver_rpc_checkout(-1, false)) return false;
    checked_in = false;
    return true;
}

// The generated wrappers accept pointers, serialized as 64-bit integers.
// These are offsets in the client's bounded copy window, never host pointers.
Word trap(const MachCall& call) {
    auto& lane = *channel.lane;
    const auto* a = call.args;
    auto* out = reinterpret_cast<Word*>(out_address);
    Word name = 0;
    int status;
    lane.ool_size = 0;
    switch (call.trap) {
    case -10:
        status = dserver_rpc_mach_vm_allocate(a[0], reinterpret_cast<uint64_t*>(out_address),
                                              call.vm_size, a[3]);
        break;
    case -12: status = dserver_rpc_mach_vm_deallocate(a[0], call.vm_address, call.vm_size); break;
    case -16: status = dserver_rpc_mach_port_allocate(a[0], a[1], out); break;
    case -18: status = dserver_rpc_mach_port_deallocate(a[0], a[1]); break;
    case -19: status = dserver_rpc_mach_port_mod_refs(a[0], a[1], a[2], a[3]); break;
    case -21: status = dserver_rpc_mach_port_insert_right(a[0], a[1], a[2], a[3]); break;
    case -26: return dserver_rpc_mach_reply_port(&name) == 0 ? name : 0;
    case -28: return dserver_rpc_task_self_trap(&name) == 0 ? name : 0;
    case -76: status = dserver_rpc_mach_port_type(a[0], a[1], out); break;
    case -77:
        status = dserver_rpc_mach_port_request_notification(a[0], a[1], a[2], a[3], a[4], a[5], out);
        break;
    case -31:
    case -32: {
        const Word send = (a[1] & 1) ? a[2] : 0;
        if (send > lane.input.size()) return 0x1000000e; // MACH_SEND_TOO_LARGE
        if (send) {
            std::lock_guard guard(memory);
            const auto* bytes = call.read(call.thread, call.input, send);
            if (!bytes) return 0x10000002;
            std::memcpy(lane.input.data(), bytes, send);
            mach::Descriptors descriptors;
            if (const Word error = mach::decode({lane.input.data(), send}, descriptors)) return error;
            if (descriptors.ool_length) {
                const auto* p = call.read(call.thread, descriptors.ool_address, descriptors.ool_length);
                if (!p) return mach::invalid_memory;
                lane.ool_size = descriptors.ool_length;
                std::memcpy(lane.ool.data(), p, lane.ool_size);
            }
        }
        // A receive without MACH_RCV_TIMEOUT may be parked for the
        // lifetime of a viewer. Supervisor loss closes the Unix socket or
        // the Windows job. Keep the transport bound on nonblocking RPCs.
        parked = (a[1] & 0x102) == 2;
        status = dserver_rpc_mach_msg_overwrite(
            reinterpret_cast<void*>(in_address), a[1], send, call.capacity,
            a[4], a[5], a[6], out);
        parked = false;
        break;
    }
    default: return 4;
    }
    if (status < 0 || lane.result_size > call.capacity || lane.result_size > lane.output.size())
        return 0x10004005;
    if (lane.result_size) {
        std::lock_guard guard(memory);
        auto* dest = call.write(call.thread, call.output, lane.result_size);
        if (!dest) return call.trap == -31 || call.trap == -32 ? 0x10004008 : 1;
        std::memcpy(dest, lane.output.data(), lane.result_size);
    }
    return static_cast<Word>(status);
}
} // namespace

long lane_send(const void* request, size_t size, int attachment) {
    if (size > DSERVER_RPC_RING_BYTES) return -74;
    auto& lane = *channel.lane;
    lane.descriptor = attachment;
    lane.result_size = 0;
    lane.updates = {};
    __atomic_store_n(&lane.ring.completion, DSERVER_RPC_RING_RUNNING, __ATOMIC_RELEASE);
    if (dserver_rpc_ring_push(&lane.ring.requests, &cursor->requests, request, size) != DSERVER_RPC_RING_OK ||
        !notify(channel.request)) return -32;
    return static_cast<long>(size);
}

long lane_receive(void* reply, size_t capacity) {
    auto& ring = channel.lane->ring;
    if (dserver_rpc_ring_arm_wait(&ring) && !await_reply(channel.reply, parked)) return -32;
    Word size = 0;
    if (dserver_rpc_ring_pop(&ring.replies, &cursor->replies, reply, capacity, &size) != DSERVER_RPC_RING_OK)
        return -74;
    const auto updates = channel.lane->updates;
    std::lock_guard guard(memory);
    if (!views.apply(channel.reply, updates)) return -74;
    return size;
}

int run_darling(char** argv) {
    std::optional<launcher::Mapping> ring;
    if (argv[9]) {
        try { ring.emplace(argv[9], SFB_SIZE); }
        catch (const std::exception&) { return 74; }
    }
    Handle inherited[6]{};
    for (int i = 0; i < 6; ++i) {
        auto* start = argv[i + 2];
        auto* end = start + std::strlen(start);
        const auto parsed = std::from_chars(start, end, inherited[i]);
        if (parsed.ec != std::errc{} || parsed.ptr != end || inherited[i] <= 2) return 64;
#ifndef _WIN32
        if (inherited[i] > std::numeric_limits<int>::max()) return 64;
#endif
    }
    channel.request = inherited[2];
    channel.reply = inherited[3];
    if (!attach(channel, inherited[0], inherited[1])) return 74;
    cursor = &primary_cursor;
    second = {channel.lane + 1, channel.page, inherited[4], inherited[5]};
    int status = 74;
    if (checkin()) {
        const DarwinApi api{trap, channel.page, &channel.lane->diagnostic, views.regions.data(),
                            enter_worker, leave_thread, protect,
                            ring ? static_cast<uint8_t*>(ring->data()) + SFB_HEADER : nullptr,
                            ring ? argv[10] : nullptr};
        char* args[]{argv[0], argv[8], nullptr};
        status = a64_host_main(2, args, nullptr, nullptr, &api);
        if (!leave_thread()) status = 74;
    }
    views.clear();
    detach(channel);
    return status;
}
