// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2025-2026 the x86Sim authors
// Modified 2026-12-27 for the independent Win64Sim fixture port.
// GuestThread and callback ABI from x86Sim linux/arm64jit/a64.h.
#pragma once
#include "loader.h"
#include <dynarmic/interface/A64/a64.h>
#include <dynarmic/interface/A64/config.h>
#include <dynarmic/interface/exclusive_monitor.h>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <memory>
#include <optional>

namespace a64 {
constexpr u32 kExitSvc = 0xffff;
constexpr u32 kXnuSvc = 0x80;
constexpr u64 kExitStub = 0x200000000;
constexpr u64 kStack = 0x300000000;
constexpr u64 kShared = kSharedAddress;
constexpr u64 kTbi = 0x00ffffffffffffffull;

struct GuestThread;

// Shared translations embed a single callback address. As in x86Sim's
// jit.cpp Forward, resolve the running CPU in native TLS for every callback.
struct Forward final : Dynarmic::A64::UserCallbacks {
    static thread_local GuestThread* active;
    std::optional<u32> MemoryReadCode(u64 a) override;
    void CallSVC(u32 svc) override;
    void ExceptionRaised(u64, Dynarmic::A64::Exception) override;
    void InterpreterFallback(u64, size_t) override;
    void AddTicks(u64 n) override;
    u64 GetTicksRemaining() override;
    u64 GetCNTPCT() override { return mach_ticks(); }
#define DATA_CALLBACKS(bits, T) \
    T MemoryRead##bits(u64 a) override; \
    void MemoryWrite##bits(u64 a, T value) override; \
    bool MemoryWriteExclusive##bits(u64 a, T value, T expected) override
    DATA_CALLBACKS(8, uint8_t);
    DATA_CALLBACKS(16, uint16_t);
    DATA_CALLBACKS(32, uint32_t);
    DATA_CALLBACKS(64, u64);
    DATA_CALLBACKS(128, Dynarmic::A64::Vector);
#undef DATA_CALLBACKS
};

struct MemoryLock {
    const DarwinApi* api;
    std::recursive_mutex local;
    explicit MemoryLock(const DarwinApi* services) : api(services) {}
    void lock() { if (api) api->protect_memory(true); else local.lock(); }
    void unlock() { if (api) api->protect_memory(false); else local.unlock(); }
};

struct GuestProcess {
    struct Mutex { u64 address = 0, owner = 0; u32 waiters = 0; };
    Loader& loader;
    const DarwinApi* api;
    MemoryLock memory;
    Forward callbacks;
    Dynarmic::ExclusiveMonitor monitor{2};
    std::shared_ptr<Dynarmic::A64::Jit::SharedCode> shared;
    std::array<std::vector<u8>, 2> stacks;
    u32 self_refs = 0;
    std::array<Mutex, 32> mutexes{};
    std::condition_variable_any changed;
    std::atomic<bool> stopping{false};
    std::thread worker;
    std::unique_ptr<ThreadData> secondary;
    unsigned serial = 0, worker_calls = 0;
    u64 result = 0;
    char error[160]{};

    GuestProcess(Loader& mapped, const DarwinApi* services)
        : loader(mapped), api(services), memory(services) {
        for (auto& s : stacks) s.resize(64 * 1024);
    }
    u8* stack_at(u64 a, size_t n);
    void worker_start(u64 entry, u64 argument) noexcept;
    void shutdown();
    ~GuestProcess() { shutdown(); }
};

struct GuestThread {
    using Jit = Dynarmic::A64::Jit;
    GuestThread(GuestProcess& task, u32 index);
    int call();
    void fail(const char* why);

    void invoke(u64 entry, std::span<const u64> args);
    void helper(u32 index);
    u64 kernel_helper(u32 index);
    u64 system_call(u32 svc);
    u32 create_thread();
    u32 join_thread();
    u32 mutex_call(u32 svc);
    void destruct_keys();
    u32 mach_call(const MachCall& call);
    std::string_view path_at(u64 address) const;
    bool publish_images();
    char loader_error[128]{};
    GuestProcess& process;
    const u32 index;
    Loader& loader;
    ThreadData& local;
    const DarwinApi* api;
    std::vector<u8>& stack;
    const u64 stack_base;
    std::unique_ptr<Jit> jit;
    Jit::StatePointers st{};
    u64 tpidr = 0, tpidrro = 0;
    static constexpr u64 frame_ticks = 4000000;
    u64 ticks = 100000;
    unsigned syscalls = 0;
    int status = 70;
    const char* failure = nullptr;
    bool done = false, frame_boundary = false;

    u64 x(int i) { return i == 31 ? *st.sp : st.reg[i]; }
    void set_x(int i, u64 v) { if (i == 31) *st.sp = v; else st.reg[i] = v; }

    u8* writable(u64 a, size_t size);
    const u8* readable(u64 a, size_t size) const;
    template<typename T> T rd(u64 a) {
        std::lock_guard guard(process.memory);
        T v{};
        if (const auto* p = readable(a, sizeof v)) std::memcpy(&v, p, sizeof v);
        else fail("guest read outside mapped data");
        return v;
    }
    template<typename T> void wr(u64 a, T v) {
        std::lock_guard guard(process.memory);
        if (auto* p = writable(a, sizeof v)) std::memcpy(p, &v, sizeof v);
        else fail("guest write outside mapped data");
    }
    template<typename T> bool exclusive(u64 a, T value, T expected) {
        std::lock_guard guard(process.memory);
        auto* p = writable(a, sizeof value);
        if (!p) { fail("guest write outside mapped data"); return false; }
        if (std::memcmp(p, &expected, sizeof value)) return false;
        std::memcpy(p, &value, sizeof value);
        return true;
    }
    std::optional<u32> MemoryReadCode(u64 a);
    void CallSVC(u32 swi);
};

void h_xnu_syscall(GuestThread& t);
} // namespace a64
