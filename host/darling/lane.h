// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "arm64jit/api.h"
#include "wire.h"
#include <darlingserver/mach-sq.h>
#include <darlingserver/rpc-ring.h>
#include <array>
#include <cstddef>
#include <cstdint>

namespace darling {
using Word = std::uint32_t;
using Handle = std::uintptr_t;
constexpr Word max_output = DSQ_MSG_MAX + DSQ_TRAILER_MAX;

// One combined call can install both a task MIG map and an OOL receive.
struct Grant {
    uint64_t address;
    Word length, offset, extent, protection;
    Handle handle; // Windows target-process handle. POSIX uses SCM_RIGHTS.
};
struct Updates {
    uint64_t remove;
    std::array<Grant, 2> add;
};
constexpr Word max_ool = 2 * kPageSize;

// Each guest thread has a distinct lane. Only this bounded copy window
// stands in for a task address space inside darlingserver. Neither endpoint
// follows an address from the other process.
struct Lane {
    dserver_rpc_ring_pair ring;
    std::int32_t descriptor;
    Word result_size;
    alignas(8) std::array<uint8_t, DSQ_MSG_MAX> input;
    alignas(8) std::array<uint8_t, max_output> output;
    GuestDiagnostic diagnostic;
    Updates updates;
    Word ool_size;
    alignas(8) std::array<uint8_t, max_ool> ool;
};
constexpr auto lane_bytes = 2 * sizeof(Lane);
constexpr auto in_address = offsetof(Lane, input);
constexpr auto out_address = offsetof(Lane, output);
static_assert(sizeof(Lane) <= 4096 + max_ool);

struct Endpoint {
    Lane* lane;
    uint8_t* page;
    Handle request;
    Handle reply;
};

struct Cursor {
    Word requests = 0;
    Word replies = 0;
};

// OS wakeups carry no RPC data. The channel words and cursors live in
// the same ring layout as x86Sim's libsystem_kernel and darlingserver.
bool notify(Handle handle);
bool await_reply(Handle handle, bool parked = false);
bool attach(Endpoint& ep, Handle page, Handle lane);
void detach(Endpoint& ep);
}  // namespace darling
