// SPDX-License-Identifier: GPL-3.0-or-later
// Win64Sim's bounded version of x86Sim linux/arm64jit/{jit,handlers}.cpp.
// Each simultaneous guest thread runs on a distinct native thread.
#include "a64.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <system_error>

namespace a64 {
u32 GuestThread::create_thread() {
    std::lock_guard guard(process.memory);
    auto* dest = writable(x(0), sizeof(u64));
    if (!dest || (x(2) & 3) || !loader.executable(x(2))) return 22;
    if (x(1) || loader.preparing()) return 45; // default attributes after prepare
    if (index || process.worker.joinable() || process.serial == 64) return 35;
    // Use a fresh TSD identity on slot reuse. Publish the handle before
    // the worker can read guest memory. No lock survives this callback.
    process.secondary = std::make_unique<ThreadData>(++process.serial);
    std::fill(process.stacks[1].begin(), process.stacks[1].end(), 0);
    try {
        process.worker = std::thread(&GuestProcess::worker_start, &process, x(2), x(3));
    } catch (const std::system_error&) {
        process.secondary.reset();
        return 35;
    }
    std::memcpy(dest, &process.secondary->tsd[0], sizeof(u64));
    return 0;
}

u32 GuestThread::join_thread() {
    const u64 result = x(1);
    {
        std::lock_guard guard(process.memory);
        if (x(0) == local.tsd[0]) return 11; // EDEADLK
        if (index || !process.worker.joinable() || x(0) != process.secondary->tsd[0]) return 3;
        if (result && !writable(result, sizeof(u64))) return 22;
    }
    process.worker.join();
    std::lock_guard guard(process.memory);
    process.secondary.reset();
    if (process.error[0]) { fail(process.error); return 22; }
    if (result) wr<u64>(result, process.result);
    return 0;
}

void GuestThread::destruct_keys() {
    // Clear the value before calling back. A destructor can delete a key,
    // create another one or re-establish its value. Recheck on every pass.
    for (unsigned pass = 0; pass != 4; ++pass) {
        bool ran = false;
        for (u32 i = 0; i < ThreadKeys::count; ++i) {
            u64 fn, value;
            {
                std::lock_guard guard(process.memory);
                fn = loader.keys.destructors[i];
                const u32 generation = loader.keys.generation[i];
                auto& slot = local.tsd[ThreadKeys::first + i];
                if (!fn || !(generation & 1) || !slot || local.generations[i] != generation)
                    continue;
                value = slot;
                slot = 0;
            }
            if (process.stopping) return;
            invoke(fn, {&value, 1});
            if (failure || !done) return;
            ran = true;
        }
        if (!ran) break;
    }
}

void GuestProcess::worker_start(u64 entry, u64 argument) noexcept {
    if (api && !api->enter_worker()) {
        std::snprintf(error, sizeof error, "worker checkin failed");
        return;
    }
    try {
        GuestThread t(*this, 1);
        t.invoke(entry, {&argument, 1});
        if (t.done && !t.failure && !stopping) {
            result = t.x(0);
            t.destruct_keys();
        }
        worker_calls += t.syscalls;
        if (t.failure || (!t.done && !stopping))
            std::snprintf(error, sizeof error, "worker: %s", t.failure ? t.failure : "guest tick limit");
    } catch (const std::exception&) {
        std::snprintf(error, sizeof error, "worker execution failed");
    }
    if (api && !api->leave_thread()) std::snprintf(error, sizeof error, "worker checkout failed");
}

void GuestProcess::shutdown() {
    if (!worker.joinable()) return;
    {
        std::lock_guard guard(memory);
        stopping = true;
        changed.notify_all();
    }
    // Main checkout interrupts an outstanding second-lane receive. The
    // supervisor retains the task rights until both native threads are gone.
    const bool ok = !api || api->leave_thread();
    worker.join();
    if (!ok) std::snprintf(error, sizeof error, "task checkout failed");
    secondary.reset();
}

u32 GuestThread::mutex_call(u32 svc) {
    std::unique_lock guard(process.memory);
    const u64 addr = x(0) & kTbi;
    if ((addr & 7) || !writable(addr, 64)) return 22;
    auto* empty = static_cast<GuestProcess::Mutex*>(nullptr);
    const u64 self = local.tsd[0];
    for (auto& m : process.mutexes) {
        if (!m.address && !empty) empty = &m;
        if (addr != m.address) continue;
        if (svc == svc_pthread_mutex_init) return 16;
        if (svc == svc_pthread_mutex_destroy) {
            if (m.owner || m.waiters) return 16;
            m = {};
            return 0;
        }
        if (svc == svc_pthread_mutex_unlock) {
            if (m.owner != self) return 1;
            m.owner = 0;
            process.changed.notify_all();
            return 0;
        }
        if (m.owner) {
            if (svc == svc_pthread_mutex_trylock) return 16;
            if (m.owner == self) return 11;
            ++m.waiters;
            const bool ready = process.changed.wait_for(guard, std::chrono::seconds(3),
                [&] { return !m.owner || process.stopping; });
            --m.waiters;
            if (!ready) { fail("guest mutex wait limit"); return 11; }
            if (process.stopping) { jit->HaltExecution(); return 4; }
        }
        m.owner = self;
        return 0;
    }
    if (svc != svc_pthread_mutex_init) return 22;
    if (x(1)) return 45;
    if (!empty) return 35;
    empty->address = addr;
    return 0;
}
} // namespace a64
