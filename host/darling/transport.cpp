// SPDX-License-Identifier: GPL-3.0-or-later
#include "lane.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX 1
#endif
#include <windows.h>
#else
#include <cerrno>
#include <climits>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#else
#include <pthread.h>
#endif
#endif

namespace darling {
#ifdef _WIN32
static void* map(Handle h, size_t size) {
    return MapViewOfFile(reinterpret_cast<HANDLE>(h), FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, size);
}

bool notify(Handle h) {
    return SetEvent(reinterpret_cast<HANDLE>(h)) != 0;
}

bool await_reply(Handle h, bool parked) {
    return WaitForSingleObject(reinterpret_cast<HANDLE>(h), parked ? INFINITE : 30000) == WAIT_OBJECT_0;
}

void detach(Endpoint& ep) {
    if (ep.page) UnmapViewOfFile(ep.page);
    if (ep.lane) UnmapViewOfFile(ep.lane);
    ep = {};
}
#else
static void* map(Handle h, size_t size) {
    struct stat info{};
    if (h > INT_MAX || fstat(h, &info) || !S_ISREG(info.st_mode) ||
        info.st_size != static_cast<off_t>(size)) return nullptr;
    void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, h, 0);
    return p == MAP_FAILED ? nullptr : p;
}

bool notify(Handle h) {
    const uint8_t b = DSERVER_RPC_RING_WAKE;
    ssize_t n;
    do { n = send(h, &b, 1, 0); } while (n < 0 && errno == EINTR);
    return n == 1;
}

bool await_reply(Handle h, bool parked) {
    if (h > INT_MAX) return false;
    pollfd pfd{static_cast<int>(h), POLLIN, 0};
    int ready;
    do { ready = poll(&pfd, 1, parked ? -1 : 30000); } while (ready < 0 && errno == EINTR);
    uint8_t b = 0;
    return ready > 0 && recv(h, &b, 1, 0) == 1 && b == DSERVER_RPC_RING_WAKE;
}

void detach(Endpoint& ep) {
    if (ep.page) munmap(ep.page, kPageSize);
    if (ep.lane) munmap(ep.lane, lane_bytes);
    ep = {};
}
#endif

bool attach(Endpoint& ep, Handle page, Handle lane) {
    ep.page = static_cast<uint8_t*>(map(page, kPageSize));
    ep.lane = static_cast<Lane*>(map(lane, lane_bytes));
    if (ep.page && ep.lane) return true;
    detach(ep);
    return false;
}
} // namespace darling

int32_t lane_pid() {
#ifdef _WIN32
    return GetCurrentProcessId();
#else
    return getpid();
#endif
}

int32_t lane_tid() {
#ifdef _WIN32
    return GetCurrentThreadId();
#elif defined(__linux__)
    return static_cast<int32_t>(syscall(SYS_gettid));
#else
    if (pthread_main_np()) return getpid();
    uint64_t id = 0;
    return pthread_threadid_np(nullptr, &id) ? 0 : static_cast<int32_t>(id);
#endif
}
