// SPDX-License-Identifier: GPL-3.0-or-later
// Darwin calls reached through the guest linker vtable and through the
// ARM64 libsystem_kernel thunks. See x86Sim linux/arm64jit/handlers.cpp.
#include "a64.h"
#include <cstring>

namespace a64 {
u32 GuestThread::mach_call(const MachCall& call) {
    // A supervised task owns real self send rights in its Darling namespace.
    // Reflect successful changes from both the trap and dylib entry points.
    u32 result = invalid_task;
    if (api) result = api->mach_trap(call);
    // A complete return to the fixture event loop grants one more bounded
    // draw. An ordinary syscall or a spinning guest cannot reset the budget.
    if (api && api->pixels && call.trap == -31 && call.args[1] == 2 && result == 0x10004005) {
        frame_boundary = true;
        jit->HaltExecution();
    }
    std::lock_guard guard(process.memory);
    auto& self_refs = process.self_refs;
    if (!api && call.trap == -28) result = kTaskSelfName;
    else if (!api && call.trap == -18 && call.args[0] == kTaskSelfName && self_refs)
        result = call.args[1] == kTaskSelfName ? success : invalid_name;
    if (call.trap == -28 && result == kTaskSelfName && self_refs < 65535) ++self_refs;
    if (call.trap == -18 && result == success && call.args[1] == kTaskSelfName && self_refs)
        --self_refs;
    return result;
}

u64 GuestThread::kernel_helper(u32 index) {
    if (index == h_absolute_time) return mach_ticks();
    if (index == h_timebase) {
        const u32 ratio[]{125, 3};
        auto* out = writable(x(0), sizeof ratio);
        if (!out) return invalid_address;
        std::memcpy(out, ratio, sizeof ratio);
        return success;
    }
    if (index == h_task_self || index == h_port_deallocate) {
        MachCall call{};
        call.trap = index == h_task_self ? -28 : -18;
        call.args[0] = static_cast<u32>(x(0));
        call.args[1] = static_cast<u32>(x(1));
        return mach_call(call);
    }

    if (static_cast<u32>(x(0)) != kTaskSelfName || !process.self_refs) return invalid_task;
    switch (index) {
    case h_vm_allocate: {
        // Only VM_FLAGS_ANYWHERE, optionally with a Darwin allocation tag.
        if ((static_cast<u32>(x(3)) & 0x00ffffff) != 1) return invalid_argument;
        auto* out = writable(x(1), sizeof(u64));
        if (!out) return invalid_address;
        u64 address;
        const u32 status = loader.memory.allocate(x(2), 3, address);
        if (status == success) std::memcpy(out, &address, sizeof address);
        return status;
    }
    case h_vm_deallocate:
        return loader.memory.release(x(1), x(2));
    case h_vm_protect:
        return loader.memory.protect(x(1), x(2), static_cast<u32>(x(3)) != 0,
                                     static_cast<u32>(x(4)));
    case h_vm_copy:
        return loader.memory.copy(x(1), x(2), x(3));
    case h_task_info: {
        // TASK_DYLD_INFO_COUNT is five 32-bit words. Do not write the
        // trailing padding of a normally aligned C++ struct.
        constexpr u32 words = 5;
        if (static_cast<u32>(x(1)) != 17) return invalid_argument;
        const auto* count = readable(x(3), sizeof words);
        u32 available;
        if (!count) return invalid_address;
        std::memcpy(&available, count, sizeof available);
        if (available < words) return invalid_argument;
        auto* dest = writable(x(2), 4 * words);
        auto* length = writable(x(3), sizeof words);
        if (!dest || !length) return invalid_address;
        const u64 info[]{ProcessInfo::snapshot_address, sizeof(AllImageInfos)};
        const u32 format = 1; // TASK_DYLD_ALL_IMAGE_INFO_64
        std::memcpy(dest, info, sizeof info);
        std::memcpy(dest + sizeof info, &format, sizeof format);
        std::memcpy(length, &words, sizeof words);
        return success;
    }
    default:
        fail("unsupported helper");
        return invalid_argument;
    }
}
} // namespace a64
