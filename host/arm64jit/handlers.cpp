// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2025-2026 the x86Sim authors
// Modified 2026-12-26 for the independent Win64Sim fixture port.
// Port of linux/arm64jit/handlers.cpp's h_xnu_syscall. Keep Darwin's
// register and carry convention. No generic passthrough to host syscalls.
#include "a64.h"
#include <cstdio>

namespace a64 {
void h_xnu_syscall(GuestThread& t) {
    const auto n = t.x(16);
    const u32 nzcv = t.jit->GetPstate();
    u64 r0 = 0;
    int error = 0;
    switch (n) {
    case 1: // exit
        t.status = static_cast<int>(t.x(0) & 255);
        t.done = true;
        t.jit->HaltExecution();
        return;
    case 4: { // write
        std::lock_guard guard(t.process.memory);
        const auto count = t.x(2);
        auto* bytes = t.readable(t.x(1), count);
        if (t.api || t.x(0) != 1) error = 9;            // Darwin EBADF
        else if (!bytes) error = 14;           // Darwin EFAULT
        else if (count > 4096) error = 22;     // limit fixture output
        else {
            r0 = std::fwrite(bytes, 1, count, stdout);
            if (r0 != count) error = 5;        // Darwin EIO
        }
        break;
    }
    case static_cast<u64>(-10): // mach_vm_allocate
    case static_cast<u64>(-12): // mach_vm_deallocate
    case static_cast<u64>(-16): // mach_port_allocate
    case static_cast<u64>(-18): // mach_port_deallocate
    case static_cast<u64>(-19): // mach_port_mod_refs
    case static_cast<u64>(-21): // mach_port_insert_right
    case static_cast<u64>(-26): // mach_reply_port
    case static_cast<u64>(-28): // task_self_trap
    case static_cast<u64>(-31): // mach_msg_trap
    case static_cast<u64>(-32): // mach_msg_overwrite_trap
    case static_cast<u64>(-76): // mach_port_type
    case static_cast<u64>(-77): { // mach_port_request_notification
        if (!t.api) {
            t.fail("missing Mach endpoint");
            return;
        }
        MachCall call{};
        call.trap = static_cast<int>(n);
        for (int i = 0; i < 8; ++i) call.args[i] = static_cast<u32>(t.x(i));
        call.thread = &t;
        call.read = [](void* thread, u64 address, u32 size) {
            return static_cast<GuestThread*>(thread)->readable(address, size);
        };
        call.write = [](void* thread, u64 address, u32 size) {
            return static_cast<GuestThread*>(thread)->writable(address, size);
        };
        std::unique_lock guard(t.process.memory);
        if (call.trap == -10 || call.trap == -12) {
            call.vm_size = t.x(2);
            if (call.trap == -10) {
                call.capacity = sizeof(u64);
                call.output = t.x(1);
            } else {
                call.vm_address = t.x(1);
            }
        } else if (call.trap == -16 || call.trap == -76 || call.trap == -77) {
            call.capacity = sizeof(u32);
            call.output = t.x(call.trap == -77 ? 6 : 2);
        } else if (call.trap == -31 || call.trap == -32) {
            if (call.args[1] & 1) {
                call.input = t.x(0);
                if (!t.readable(call.input, call.args[2])) {
                    t.set_x(0, 0x10000002); // MACH_SEND_INVALID_DATA
                    return;
                }
            }
            if (call.args[1] & 2) {
                call.capacity = call.args[3];
                const u64 dest = call.trap == -32 && t.x(7) ? t.x(7) : t.x(0);
                call.output = dest;
            }
        }
        if (call.capacity && !t.writable(call.output, call.capacity)) {
            t.set_x(0, call.trap == -31 || call.trap == -32 ? 0x10004008 : 1);
            return;
        }
        guard.unlock(); // client revalidates ranges at copy-in and copy-out
        // Mach traps return only x0. Preserve x1 and NZCV.
        t.set_x(0, t.mach_call(call));
        return;
    }
    default:
        if (static_cast<std::int64_t>(n) < 0) {
            t.set_x(0, 4); // KERN_INVALID_ARGUMENT, preserve x1 and carry on Mach traps
            return;
        }
        error = 78; // Darwin ENOSYS
    }
    t.set_x(0, error ? static_cast<u64>(error) : r0);
    t.set_x(1, 0);
    t.jit->SetPstate(error ? nzcv | 0x20000000u : nzcv & ~0x20000000u);
}
} // namespace a64
