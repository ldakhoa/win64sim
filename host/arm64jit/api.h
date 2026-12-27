// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

#ifdef _WIN32
# ifdef arm64jit_EXPORTS
#  define JIT_API __declspec(dllexport)
# else
#  define JIT_API __declspec(dllimport)
# endif
#else
# define JIT_API __attribute__((visibility("default")))
#endif

// A typed subset of the arm64host -> arm64jit service table.
// This is not a binary-compatible replacement for Darling's libSystem.
constexpr std::uint32_t kPageSize = 16384;
// The bootstrap task send right uses the same name in every private namespace.
constexpr std::uint32_t kTaskSelfName = 0x203;
constexpr std::uint64_t kSharedAddress = 0x400000000;
// Memory mappings are local to the host process. Only a guest range and
// its access bits participate in the JIT's data callbacks.
constexpr std::uint64_t kVmBase = 0x500000000;
constexpr std::uint32_t kMaxRegions = 32;
constexpr std::uint32_t kMaxRegionSize = 4 * kPageSize;
struct GuestRegion {
    std::uint64_t address;
    std::uint32_t length, protection;
    std::uint8_t* bytes;
};
struct MachCall {
    int trap;
    std::uint32_t args[8];
    std::uint64_t input, output;
    std::uint32_t capacity;
    std::uint64_t vm_address, vm_size;
    void* thread;
    const std::uint8_t* (*read)(void*, std::uint64_t, std::uint32_t);
    std::uint8_t* (*write)(void*, std::uint64_t, std::uint32_t);
};
// A supervised guest writes one terminal diagnostic in its own mapping.
struct GuestDiagnostic {
    char line[256];
};
struct DarwinApi {
    std::uint32_t (*mach_trap)(const MachCall&);
    std::uint8_t* shared_page;
    GuestDiagnostic* diagnostic;
    const GuestRegion* regions;
    // Native thread checkin/checkout owns the lane. Never hold the memory
    // lock across a blocking RPC, thread join or guest mutex wait.
    bool (*enter_worker)();
    bool (*leave_thread)();
    void (*protect_memory)(bool lock);
    // Only an explicitly launched foreground app gets these BGRA planes.
    std::uint8_t* pixels = nullptr;
    // Optional system root for a supervised bundle. Never a guest pointer.
    const char* runtime_root = nullptr;
};
extern "C" JIT_API int a64_host_main(int argc, char** argv, char** envp,
                                     char** apple, const DarwinApi* api);
