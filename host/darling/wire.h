// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

// MinGW's pid_t may be 64 bits. Darwin and Linux PIDs in the wire header
// are 32 bits. Keep this local to the upstream declarations.
#ifdef _WIN32
#define pid_t int32_t
#endif
#include <darlingserver/rpc.h>
#ifdef _WIN32
#undef pid_t
#endif

#ifdef __cplusplus
static_assert(sizeof(dserver_rpc_callhdr_t) == 16);
static_assert(sizeof(dserver_rpc_replyhdr_t) == 8);
static_assert(sizeof(dserver_rpc_call_mach_msg_overwrite_t) == 56);
extern "C" {
#endif

// Each native thread selects its own RPC channel from the inherited pair.
// The guest cannot provide an OS descriptor.
int32_t lane_pid(void);
int32_t lane_tid(void);
long lane_send(const void* request, size_t size, int attachment);
long lane_receive(void* reply, size_t capacity);

#ifdef __cplusplus
}
#endif
