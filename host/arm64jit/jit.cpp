// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2025-2026 the x86Sim authors
// Modified 2026-12-27 for the independent Win64Sim fixture port.
// Adapted from linux/arm64jit/{jit,boundary}.cpp. Callback memory lets
// the same guest addresses work without reserving a Darwin address space.
#include "a64.h"
#include "../simfb/protocol.h"
#include <atomic>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif
#include <cstdio>
#include <exception>

namespace a64 {
thread_local GuestThread* Forward::active = nullptr;
std::optional<u32> Forward::MemoryReadCode(u64 a) { return active->MemoryReadCode(a); }
void Forward::CallSVC(u32 svc) { active->CallSVC(svc); }
void Forward::ExceptionRaised(u64, Dynarmic::A64::Exception) { active->fail("guest exception"); }
void Forward::InterpreterFallback(u64, size_t) { active->fail("unexpected interpreter fallback"); }
void Forward::AddTicks(u64 n) {
    auto& ticks = active->ticks;
    ticks = n >= ticks ? 0 : ticks - n;
}
u64 Forward::GetTicksRemaining() {
    return active->process.stopping ? 0 : active->ticks;
}
#define DATA_CALLBACKS(bits, T) \
    T Forward::MemoryRead##bits(u64 a) { return active->rd<T>(a); } \
    void Forward::MemoryWrite##bits(u64 a, T v) { active->wr(a, v); } \
    bool Forward::MemoryWriteExclusive##bits(u64 a, T v, T expected) { \
        return active->exclusive(a, v, expected); \
    }
DATA_CALLBACKS(8, uint8_t)
DATA_CALLBACKS(16, uint16_t)
DATA_CALLBACKS(32, uint32_t)
DATA_CALLBACKS(64, u64)
DATA_CALLBACKS(128, Dynarmic::A64::Vector)
#undef DATA_CALLBACKS

constexpr u64 stack_stride = 0x20000; // leave an unmapped guard between stacks
u8* GuestProcess::stack_at(u64 a, size_t n) {
    if (a < kStack || a >= kStack + 2 * stack_stride) return nullptr;
    const u64 i = (a - kStack) / stack_stride;
    const u64 offset = (a - kStack) % stack_stride;
    if ((i && !secondary) || !contains(0, stacks[i].size(), offset, n)) return nullptr;
    return stacks[i].data() + offset;
}

GuestThread::GuestThread(GuestProcess& task, u32 slot)
    : process(task), index(slot), loader(task.loader),
      local(slot ? *task.secondary : loader.primary), api(task.api),
      stack(task.stacks[slot]), stack_base(kStack + slot * stack_stride) {
    if (api && api->pixels) ticks = frame_ticks;
    Dynarmic::A64::UserConfig c{};
    tpidrro = local.address;
    c.callbacks = &task.callbacks;
    c.processor_id = slot;
    c.global_monitor = &task.monitor;
    c.tpidr_el0 = &tpidr;
    c.tpidrro_el0 = &tpidrro;
    c.shared_translations = true;
    c.interpret_threshold = 0; // require real x64 emission, even for a cold block
    c.check_halt_on_memory_access = true;
    // Bound a misbehaving fixture without changing the shared JIT cache.
    c.enable_cycle_counting = true;
    c.wall_clock_cntpct = true;
    c.cntfrq_el0 = counter_hz;
    c.code_cache_size = 32 << 20;
    if (!slot) task.shared = Jit::MakeSharedCode(c);
    jit = std::make_unique<Jit>(c, task.shared);
    st = jit->GetStatePointers();
}

static u8* region(const DarwinApi* api, u64 a, size_t size, u32 access) {
    if (!api || a < kVmBase) return nullptr;
    for (u32 i = 0; i < kMaxRegions; ++i) {
        const auto& m = api->regions[i];
        if ((m.protection & access) && contains(m.address, m.length, a, size))
            return m.bytes + (a - m.address);
    }
    return nullptr;
}

const u8* GuestThread::readable(u64 a, size_t size) const {
    a &= kTbi;
    if (auto p = loader.readable(a, size)) return p;
    if (process.secondary)
        if (auto p = process.secondary->readable(loader.keys, a, size)) return p;
    if (auto p = process.stack_at(a, size)) return p;
    if (api && contains(kShared, kPageSize, a, size)) return api->shared_page + (a - kShared);
    if (api && api->pixels && contains(SFB_ADDRESS, SFB_PLANE * SFB_SLOTS, a, size))
        return api->pixels + (a - SFB_ADDRESS);
    return region(api, a, size, 1);
}

u8* GuestThread::writable(u64 a, size_t size) {
    a &= kTbi;
    if (auto p = process.stack_at(a, size)) return p;
    if (api && contains(kShared, kPageSize, a, size)) return api->shared_page + (a - kShared);
    if (api && api->pixels && contains(SFB_ADDRESS, SFB_PLANE * SFB_SLOTS, a, size))
        return api->pixels + (a - SFB_ADDRESS);
    if (auto p = loader.writable(a, size)) return p;
    if (process.secondary)
        if (auto p = process.secondary->writable(a, size)) return p;
    return region(api, a, size, 2);
}

std::optional<u32> GuestThread::MemoryReadCode(u64 a) {
    // Same synthetic link-register return stub as x86Sim's emit_stub.
    if (a == kExitStub) return 0xd4000001u | (kExitSvc << 5);
    // x86Sim boundary.cpp emits a two-instruction thunk for each helper.
    if (loader.preparing() && !(a & 3) && contains(helper_stubs, helper_count * 8, a, 4)) {
        const auto slot = 1 + static_cast<u32>((a - helper_stubs) / 8);
        if (!loader.helper_enabled(slot)) return std::nullopt;
        if (a & 4) return 0xd65f03c0u; // ret
        return 0xd4000001u | (slot << 5);
    }
    if (!loader.executable(a)) return std::nullopt;
    return rd<u32>(a);
}

void GuestThread::fail(const char* why) {
    if (!failure) failure = why;
    jit->HaltExecution();
}

void GuestThread::CallSVC(u32 swi) {
    if (process.stopping) { jit->HaltExecution(); return; }
    if (swi == kExitSvc && *st.pc == kExitStub + 4) {
        status = static_cast<int>(x(0) & 255);
        done = true;
        jit->HaltExecution();
    } else if ((loader.helper_enabled(swi) && *st.pc == helper_stubs + (swi - 1) * 8 + 4) ||
               loader.system_call(swi, *st.pc - 4)) {
        try {
            if (swi >= 0x200) set_x(0, system_call(swi));
            else helper(swi >= kernel_svc ? swi - kernel_svc : swi);
        } catch (const std::exception& e) {
            // Keep native exceptions on this side of the JIT callback.
            std::snprintf(loader_error, sizeof loader_error, "dyld_sim: %s", e.what());
            fail(loader_error);
        }
    } else if ((!loader.preparing() || loader.initializing()) && swi == kXnuSvc) {
        ++syscalls;
        h_xnu_syscall(*this);
    } else {
        fail("unsupported SVC");
    }
}

std::string_view GuestThread::path_at(u64 address) const {
    for (size_t i = 0; i < max_path_bytes; ++i) {
        const auto p = readable(address, i + 1);
        if (!p) break;
        if (!p[i]) return {reinterpret_cast<const char*>(p), i};
    }
    return {};
}

bool GuestThread::publish_images() {
    std::array<PublishedImage, 1 + max_libraries> images;
    const u32 count = x(1);
    if (x(0) || !count || count > images.size()) return false;
    for (u32 i = 0; i < count; ++i) {
        images[i].address = rd<u64>(x(2) + i * 8);
        images[i].path = path_at(rd<u64>(x(3) + i * 8));
        if (failure || images[i].path.empty()) return false;
    }
    return loader.publish({images.data(), count});
}

void GuestThread::helper(u32 index) {
    // The RPC variants may sleep. Keep the memory lock out of their wait.
    if (index == h_task_self || index == h_port_deallocate) {
        set_x(0, kernel_helper(index));
        return;
    }
    std::lock_guard guard(process.memory);
    // Descriptors, paths and addresses refer solely to this execution.
    u64 result = ~0ull;
    const int fd = static_cast<int>(x(0));
    switch (index) {
    case h_open:
        if (!x(1)) result = loader.open(path_at(x(0)));
        break;
    case h_close:
        result = loader.close(fd);
        break;
    case h_pread: {
        auto dest = writable(x(1), x(2));
        if (dest && loader.pread(fd, {dest, x(2)}, x(3))) result = x(2);
        break;
    }
    case h_write: {
        // Only a short diagnostic from prepare is allowed. No forwarding
        // to arbitrary host file descriptors.
        auto data = readable(x(1), x(2));
        if (x(0) != 2 || !data || !x(2) || x(2) > 96) break;
        std::snprintf(loader_error, sizeof loader_error, "dyld_sim: %.*s",
                      static_cast<int>(x(2)), reinterpret_cast<const char*>(data));
        result = x(2);
        break;
    }
    case h_mmap:
        result = loader.mmap(x(0), x(1), x(2), x(3), static_cast<int>(x(4)), x(5), &local);
        break;
    case h_stat:
    case h_fstat: {
        DarwinStat info;
        result = index == h_stat ? loader.stat(path_at(x(0)), info) : loader.fstat(fd, info);
        if (!result) wr<DarwinStat>(x(1), info);
        break;
    }
    case h_fcntl:
        if (x(1) == 50) { // F_GETPATH. Darwin arm64 puts variadic arguments at SP.
            auto dest = writable(rd<u64>(x(31)), max_path_bytes);
            if (dest) result = loader.getpath(fd, {dest, max_path_bytes});
        }
        break;
    case h_madvise: {
        // The supported private mappings are resident. Advice never
        // changes access bits or discards their contents.
        if (x(0) % kPageSize || !x(1) || x(2) > 3) local.error = 22;
        else if (!loader.memory.readable(x(0), x(1))) local.error = 12;
        else result = 0;
        break;
    }
    case h_getcwd: {
        constexpr char path[] = "/app";
        result = 0;
        if (x(1) < sizeof path) local.error = 34;
        else if (auto* out = writable(x(0), sizeof path)) {
            std::memcpy(out, path, sizeof path);
            result = x(0);
        } else local.error = 14;
        break;
    }
    case h_realpath: {
        result = 0;
        const auto path = path_at(x(0));
        DarwinStat info;
        if (loader.stat(path, info)) break;
        // locate() admits only canonical virtual paths, so a successful
        // result contains no host path, dot component, or symlink.
        if (auto* out = writable(x(1), path.size() + 1)) {
            std::memmove(out, path.data(), path.size() + 1);
            result = x(1);
        } else local.error = 14;
        break;
    }
    case h_compare_swap: {
        result = 0;
        if (x(2) & 7) break;
        auto* ptr = writable(x(2), sizeof(u64));
        if (!ptr || !readable(x(2), sizeof(u64))) break;
        std::atomic_thread_fence(std::memory_order_seq_cst);
        u64 current;
        std::memcpy(&current, ptr, sizeof current);
        // process.memory serializes the guest read-modify-write with all
        // other translated memory callbacks in this process.
        if (current == x(0)) {
            const u64 next = x(1);
            std::memcpy(ptr, &next, sizeof next);
            result = 1;
        }
        std::atomic_thread_fence(std::memory_order_seq_cst);
        break;
    }
    case h_barrier:
        std::atomic_thread_fence(std::memory_order_seq_cst);
        return;
    case h_getpid:
#ifdef _WIN32
        result = _getpid();
#else
        result = getpid();
#endif
        break;
    case h_notify_get: {
        // No external process monitors subscribe in the fixture namespace.
        if (auto* count = writable(x(1), sizeof(u32))) {
            std::memset(count, 0, sizeof(u32));
            result = success;
        } else result = invalid_address;
        break;
    }
    case h_sysctlbyname: {
        const auto key = path_at(x(0));
        u32 value;
        if (x(3) || x(4)) { local.error = 1; break; }
        if (key == "hw.cputype") value = 0x0100000c;
        else if (key == "hw.cpusubtype") value = 0;
        else if (key == "hw.optional.arm64") value = 1;
        else { local.error = 2; break; }
        auto* length = writable(x(2), sizeof(u64));
        if (!length || !readable(x(2), sizeof(u64))) { local.error = 14; break; }
        const u64 size = sizeof value;
        if (x(1)) {
            u64 capacity;
            std::memcpy(&capacity, length, sizeof capacity);
            if (capacity < size) { local.error = 12; break; }
            auto* out = writable(x(1), size);
            if (!out) { local.error = 14; break; }
            std::memcpy(out, &value, size);
        }
        std::memcpy(length, &size, sizeof size);
        result = 0;
        break;
    }
    case h_munmap:
        result = loader.munmap(x(0), x(1), &local);
        break;
    case h_process_info:
        result = ProcessInfo::live_address;
        break;
    case h_error:
        result = local.tsd[1];
        break;
    case h_images:
        if (!publish_images()) fail("dyld_sim: invalid image notification");
        return;
    case h_before_initializers:
        if (!loader.before_initializers()) fail("dyld_sim: invalid initializer notification");
        return;
    case h_main:
        if (!loader.main_called()) fail("dyld_sim: invalid main notification");
        return;
    default:
        result = kernel_helper(index);
        break;
    }
    set_x(0, result);
}

void GuestThread::invoke(u64 entry, std::span<const u64> args) {
    done = false;
    jit->ClearHalt();
    jit->SetRegister(30, kExitStub);
    jit->SetSP((stack_base + stack.size() - 64) & ~15ull);
    for (size_t i = 0; i < args.size(); ++i) {
        if (i < 8) jit->SetRegister(i, args[i]);
        else wr<u64>(jit->GetSP() + 8 * (i - 8), args[i]);
    }
    jit->SetPC(entry);
    struct Scope {
        Scope(GuestThread* cpu) { Forward::active = cpu; }
        ~Scope() { Forward::active = nullptr; }
    } scope(this);
    while (!done && !failure && ticks && !process.stopping) {
        jit->Run();
        // Dynarmic caches the tick allowance on entry and accounts for
        // spent cycles on return. Renew only after the old run is charged.
        if (frame_boundary && !done && !failure && !process.stopping) {
            frame_boundary = false;
            ticks = frame_ticks;
            jit->ClearHalt();
        }
    }
}

int GuestThread::call() {
    if (!loader.preparing()) {
        invoke(loader.main.entry, {});
    } else {
        // Just as in x86Sim, prepare and main share a guest thread, stack,
        // JIT cache and (here) a single instruction budget.
        const auto args = loader.arguments();
        const u64 glue = kStack + stack.size() - 48;
        const u64 prepare[]{args[0], args[1], args[2], args[3], loader.main.base,
                            loader.dyld.base, loader.dyld.slide, helper_table, glue};
        invoke(loader.dyld.entry, prepare);
        if (done && !failure) {
            const u64 entry = x(0); // the full 64-bit return, not an exit status
            if (loader_error[0]) failure = loader_error;
            else if (!loader.finish(entry)) failure = "dyld_sim: invalid main entry";
            else {
                if (!api) {
                    const auto stats = Jit::GetSharedStats(*process.shared);
                    report(api, "arm64jit: dyld_sim blocks=%llu libraries=%u segments=%u\n",
                           static_cast<unsigned long long>(stats.blocks),
                           static_cast<unsigned>(loader.library_count()), loader.segment_count());
                }
                invoke(entry, args);
            }
        }
    }
    process.shutdown();
    syscalls += process.worker_calls;
    if (process.error[0] && !failure) failure = process.error;
    if (!done && !failure) {
        report(api, "arm64jit: guest tick limit at pc=0x%llx syscalls=%u\n",
               static_cast<unsigned long long>(*st.pc), syscalls);
        return 70;
    }
    if (failure) {
        report(api, "arm64jit: %s\n", failure);
        return 70;
    }
    const auto stats = Jit::GetSharedStats(*process.shared);
    report(api, "arm64jit: blocks=%llu code_bytes=%llu interpreted=%llu syscalls=%u\n",
           static_cast<unsigned long long>(stats.blocks),
           static_cast<unsigned long long>(stats.code_bytes),
           static_cast<unsigned long long>(stats.interp_blocks), syscalls);
    return status;
}

int run_guest(Loader& loader, const DarwinApi* api) {
    GuestProcess task(loader, api);
    GuestThread main(task, 0);
    return main.call();
}
} // namespace a64
