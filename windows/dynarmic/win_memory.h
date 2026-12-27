// SPDX-License-Identifier: 0BSD
// Only anonymous data used by the translator. Code pages stay under
// Dynarmic's own Windows block allocator.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// The emitter uses these identifiers for instruction distances.
#undef near
#undef far
#include <cstddef>
#include <cstdlib>
#include <cstring>

namespace Dynarmic {
constexpr int MAP_PRIVATE = 1, MAP_ANONYMOUS = 2, MAP_FIXED_NOREPLACE = 4, MAP_NORESERVE = 8;
constexpr int PROT_READ = 1, PROT_WRITE = 2;
constexpr int MADV_DONTNEED = 1;
constexpr void* MAP_FAILED = nullptr;

inline void* mmap(void* hint, std::size_t len, int prot, int flags, int fd, std::size_t off) {
    if (prot != (PROT_READ | PROT_WRITE) || fd != -1 || off != 0 ||
        (flags & ~(MAP_FIXED_NOREPLACE | MAP_NORESERVE)) != (MAP_PRIVATE | MAP_ANONYMOUS))
        std::abort();
    return VirtualAlloc(hint, len, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}
inline void munmap(void* ptr, std::size_t) {
    if (!VirtualFree(ptr, 0, MEM_RELEASE)) std::abort();
}
inline void madvise(void* ptr, std::size_t len, int advice) {
    if (advice != MADV_DONTNEED) std::abort();
    // The tables require zero reads after discard. MEM_RESET alone cannot guarantee that.
    std::memset(ptr, 0, len);
}
}  // namespace Dynarmic
