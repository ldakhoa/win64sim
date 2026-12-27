// SPDX-License-Identifier: GPL-3.0-or-later
#include "darling/session.h"
#include <cstdio>
#include <stdexcept>

using namespace darling;
namespace {
void expect(bool value) {
    if (!value) throw std::logic_error("unexpected RPC outcome");
}

struct Channel {
    Lane lane{};
    Child c{{&lane, nullptr, 0, 0}, 100, 101};
    Session session;
    Cursor cursor;
    Ports ports{1};

    template<class Call>
    void transact(const Call& call, int fd = -1, bool reject = false,
                  Word length = sizeof(Call), bool worker = false) {
        lane.descriptor = fd;
        lane.ring.completion = DSERVER_RPC_RING_RUNNING;
        expect(dserver_rpc_ring_push(&lane.ring.requests, &cursor.requests, &call, length) ==
               DSERVER_RPC_RING_OK);
        try {
            session.dispatch(ports, 0, c, worker);
        } catch (const std::runtime_error&) {
            expect(reject && lane.ring.completion == DSERVER_RPC_RING_RUNNING);
            return;
        }
        expect(!reject && lane.ring.completion == DSERVER_RPC_RING_READY);
        dserver_rpc_replyhdr_t reply{};
        Word length_out = 0;
        expect(dserver_rpc_ring_pop(&lane.ring.replies, &cursor.replies, &reply, sizeof reply,
                                    &length_out) == DSERVER_RPC_RING_OK);
        expect(length_out == sizeof reply && reply.number == call.header.number && !reply.code);
    }

    dserver_rpc_callhdr_t header(dserver_callnum_t number) const {
        return {number, c.pid, c.tid, dserver_rpc_architecture_x86_64};
    }
};
} // namespace

int main() {
    Channel x;
    dserver_rpc_call_checkin_t hello{x.header(dserver_callnum_checkin), {false, 0, 0, -1}};
    dserver_rpc_call_register_shared_memory_t page{
        x.header(dserver_callnum_register_shared_memory), {0, kSharedAddress, kPageSize}};
    auto wrong = hello;
    ++wrong.header.pid;
    x.transact(wrong, -1, true);
    wrong = hello;
    ++wrong.header.tid;
    x.transact(wrong, -1, true);
    wrong = hello;
    wrong.header.architecture = dserver_rpc_architecture_arm64;
    x.transact(wrong, -1, true);
    x.transact(page, 0, true);
    x.transact(hello, 0, true);
    x.transact(hello, -1, true, sizeof hello - 1);
    x.transact(hello);
    x.transact(hello, -1, true);
    x.transact(page, -1, true);
    page.body.size++;
    x.transact(page, 0, true);
    page.body.size--;
    x.transact(page, 0);
    dserver_rpc_call_mach_msg_overwrite_t msg{x.header(dserver_callnum_mach_msg_overwrite),
        {in_address, 3, DSQ_MSG_MAX + 1, 32, inbox, 0, 0, out_address}};
    x.transact(msg, -1, true);
    msg.body.send_size = 24;
    msg.body.rcv_msg++;
    x.transact(msg, -1, true);
    msg.body.rcv_msg = out_address;
    x.lane.ool_size = max_ool + 1;
    x.transact(msg, -1, true);
    x.lane.ool_size = 4;
    msg.body.option = 2;
    x.transact(msg, -1, true);
    x.lane.ool_size = 0;
    dserver_rpc_call_mach_vm_allocate_t vm{x.header(dserver_callnum_mach_vm_allocate),
        {x.ports.self(0), out_address + 4, kPageSize, 1}};
    x.transact(vm, -1, true);
    expect(!x.ports.counts().mappings && !x.ports.counts().backings);
    dserver_rpc_call_mach_port_request_notification_t watch{
        x.header(dserver_callnum_mach_port_request_notification),
        {x.ports.self(0), inbox, 72, 0, inbox, 21, out_address + 4}};
    x.transact(watch, -1, true);
    expect(!x.ports.counts().reservations);
    dserver_rpc_call_mach_port_allocate_t make{x.header(dserver_callnum_mach_port_allocate),
        {x.ports.self(0), 1, out_address + 4}};
    x.transact(make, -1, true);
    expect(x.ports.counts().ports == 1);
    make.body.name = out_address;
    for (int i = 0; i < 40; ++i) {
        x.transact(make);
        expect(x.lane.result_size == 4);
    }
    expect(x.ports.counts().ports == 41);
    dserver_rpc_call_checkout_t end{x.header(dserver_callnum_checkout), {-1, false}};
    x.transact(end);
    x.transact(make, -1, true);
    expect(x.session.clean() && x.ports.counts().ports == 41);
    x.ports.terminate(0);
    expect(!x.ports.counts().ports);
    Channel worker;
    auto on_worker = [&](auto& call, int fd, bool reject) {
        worker.transact(call, fd, reject, sizeof call, true);
    };
    on_worker(hello, -1, true); // an auxiliary lane cannot claim the main TID
    hello.header.tid = 200;
    on_worker(hello, -1, false);
    on_worker(page, 0, true);
    page.header.tid = 200;
    on_worker(page, 0, false);
    end.header.tid = 201;
    on_worker(end, -1, true);
    end.header.tid = 200;
    on_worker(end, -1, false);
    // The second native thread can be replaced without losing the ring cursor.
    for (int tid = 201; tid != 225; ++tid) {
        hello.header.tid = page.header.tid = end.header.tid = tid;
        on_worker(hello, -1, false);
        on_worker(page, 0, false);
        on_worker(end, -1, false);
    }
    expect(worker.session.clean());
    std::puts("RPC identity, mapping, bounds, ring reuse and phase validation passed");
}
