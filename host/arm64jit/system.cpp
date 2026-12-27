// SPDX-License-Identifier: GPL-3.0-or-later
// Native side of the libsystem_platform and libsystem_pthread boundaries.
// Key reads and writes are guest instructions in tests/threads/system.S.
#include "a64.h"
#include <cstring>

namespace a64 {
u64 GuestThread::system_call(u32 svc) {
    if (svc == svc_pthread_create) return create_thread();
    if (svc == svc_pthread_join) return join_thread();
    if (svc == svc_pthread_exit) {
        if (!index) fail("pthread_exit on initial thread");
        else {
            done = true;
            jit->HaltExecution();
        }
        return x(0);
    }
    if (svc >= svc_pthread_mutex_init && svc <= svc_pthread_mutex_unlock)
        return mutex_call(svc);
    std::lock_guard guard(process.memory);
    const u64 n = x(2);
    switch (svc) {
    case svc_platform_memmove:
    case svc_platform_memset: {
        if (!n) return x(0);
        auto* dest = writable(x(0), n);
        const auto* src = svc == svc_platform_memmove ? readable(x(1), n) : nullptr;
        if (!dest || (svc == svc_platform_memmove && !src)) {
            fail("invalid platform memory range");
            return 0;
        }
        if (src) std::memmove(dest, src, n);
        else std::memset(dest, static_cast<u8>(x(1)), n);
        return x(0);
    }
    case svc_platform_memcmp: {
        if (!n) return 0;
        const auto* a = readable(x(0), n);
        const auto* b = readable(x(1), n);
        if (!a || !b) {
            fail("invalid platform memory range");
            return 0;
        }
        return static_cast<u32>(std::memcmp(a, b, n));
    }
    case svc_pthread_key_create: {
        auto* out = writable(x(0), sizeof(u64));
        if (!out) return 22;
        if (x(1) && ((x(1) & 3) || !loader.executable(x(1)))) return 22;
        u64 key;
        const auto status = loader.keys.create(key, x(1));
        if (!status) std::memcpy(out, &key, sizeof key);
        return status;
    }
    case svc_pthread_key_delete:
        return loader.keys.erase(x(0));
    case svc_pthread_get_stackaddr_np:
        return x(0) == local.tsd[0] ? stack_base + stack.size() : 0;
    case svc_pthread_get_stacksize_np:
        return x(0) == local.tsd[0] ? stack.size() : 0;
    default:
        fail("unsupported system call");
        return 0;
    }
}
} // namespace a64
