// SPDX-License-Identifier: GPL-3.0-or-later
#include "memory.h"
#include <cstring>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX 1
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace darling {
#ifdef _WIN32
Backing::Backing(Word size) : extent(size) {
    const auto h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, size, nullptr);
    if (!h) return;
    handle = reinterpret_cast<Handle>(h);
    bytes = static_cast<uint8_t*>(MapViewOfFile(h, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, size));
}

Backing::~Backing() {
    if (bytes) UnmapViewOfFile(bytes);
    if (handle != static_cast<Handle>(-1)) CloseHandle(reinterpret_cast<HANDLE>(handle));
}

static DWORD access_bits(Word protection) {
    return FILE_MAP_READ | ((protection & 2) ? FILE_MAP_WRITE : 0);
}

bool prepare_grants(Handle process, Changes& changes) {
    for (Word i = 0; i < changes.count; ++i) {
        auto& grant = changes.wire.add[i];
        HANDLE duplicate = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), reinterpret_cast<HANDLE>(changes.stores[i]->handle),
                             reinterpret_cast<HANDLE>(process), &duplicate, access_bits(grant.protection),
                             FALSE, 0)) return false;
        grant.handle = reinterpret_cast<Handle>(duplicate);
    }
    return true;
}

bool send_grants(Handle, const Changes&) { return true; }

static uint8_t* accept_mapping(Handle, const Grant& grant) {
    auto h = reinterpret_cast<HANDLE>(grant.handle);
    auto* view = MapViewOfFile(h, access_bits(grant.protection), 0, 0, grant.extent);
    CloseHandle(h);
    return static_cast<uint8_t*>(view);
}

void LocalViews::release(Word i) {
    if (native[i].base) UnmapViewOfFile(native[i].base);
    native[i] = {};
    regions[i] = {};
}
#else
Backing::Backing(Word size) : extent(size) {
#ifdef __linux__
    const int fd = memfd_create("win64sim-entry", MFD_CLOEXEC | MFD_ALLOW_SEALING);
#else
    char name[] = "/tmp/win64sim-entry-XXXXXX";
    const int fd = mkstemp(name);
    if (fd >= 0 && (unlink(name) || fcntl(fd, F_SETFD, FD_CLOEXEC))) {
        close(fd);
        return;
    }
#endif
    if (fd < 0) return;
    handle = static_cast<Handle>(fd);
    if (ftruncate(fd, size)) return;
#ifdef __linux__
    if (fcntl(fd, F_ADD_SEALS, F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL)) return;
#endif
    auto* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p != MAP_FAILED) bytes = static_cast<uint8_t*>(p);
}

Backing::~Backing() {
    if (bytes) munmap(bytes, extent);
    if (handle != static_cast<Handle>(-1)) close(static_cast<int>(handle));
}

bool prepare_grants(Handle, Changes&) { return true; }

// The ordinary RPC doorbell, if armed, goes first. Each following record
// carries exactly one file descriptor on that child's private socket.
bool send_grants(Handle channel, const Changes& changes) {
    for (Word i = 0; i < changes.count; ++i) {
        char tag = 'M';
        iovec data{&tag, 1};
        alignas(cmsghdr) unsigned char ancillary[CMSG_SPACE(sizeof(int))]{};
        msghdr msg{};
        msg.msg_iov = &data;
        msg.msg_iovlen = 1;
        msg.msg_control = ancillary;
        msg.msg_controllen = sizeof ancillary;
        auto* c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        const int fd = static_cast<int>(changes.stores[i]->handle);
        std::memcpy(CMSG_DATA(c), &fd, sizeof fd);
        ssize_t result;
        do { result = sendmsg(channel, &msg, 0); } while (result < 0 && errno == EINTR);
        if (result != 1) return false;
    }
    return true;
}

static uint8_t* accept_mapping(Handle channel, const Grant& grant) {
    char tag = 0;
    iovec data{&tag, 1};
    alignas(cmsghdr) unsigned char ancillary[CMSG_SPACE(sizeof(int))]{};
    msghdr msg{};
    msg.msg_iov = &data;
    msg.msg_iovlen = 1;
    msg.msg_control = ancillary;
    msg.msg_controllen = sizeof ancillary;
    ssize_t result;
    do { result = recvmsg(channel, &msg, 0); } while (result < 0 && errno == EINTR);
    auto* c = CMSG_FIRSTHDR(&msg);
    if (result != 1 || !c || c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS ||
        c->cmsg_len != CMSG_LEN(sizeof(int))) return nullptr;
    int fd;
    std::memcpy(&fd, CMSG_DATA(c), sizeof fd);
    struct stat info{};
    void* p = MAP_FAILED;
    if (tag == 'M' && !(msg.msg_flags & MSG_CTRUNC) && !fstat(fd, &info) &&
        S_ISREG(info.st_mode) && info.st_size == grant.extent) {
        int prot = PROT_READ | ((grant.protection & 2) ? PROT_WRITE : 0);
        p = mmap(nullptr, grant.extent, prot, MAP_SHARED, fd, 0);
    }
    close(fd);
    return p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p);
}

void LocalViews::release(Word i) {
    if (native[i].base) munmap(native[i].base, native[i].extent);
    native[i] = {};
    regions[i] = {};
}
#endif

bool LocalViews::apply(Handle channel, const Updates& updates) {
    if (updates.remove) {
        Word i = 0;
        while (i < kMaxRegions && regions[i].address != updates.remove) ++i;
        if (i == kMaxRegions) return false;
        release(i);
    }
    for (const auto& g : updates.add) {
        if (!g.address) continue;
        if (g.address < kVmBase || g.address > UINT64_MAX - g.length || !g.length ||
            g.extent > kMaxRegionSize || g.offset > g.extent || g.length > g.extent - g.offset ||
            (g.address | g.length | g.offset | g.extent) % kPageSize ||
            (g.protection != 1 && g.protection != 3)) return false;
        Word free = kMaxRegions;
        for (Word i = 0; i < kMaxRegions; ++i) {
            const auto& m = regions[i];
            if (!m.address) free = i;
            else if (g.address < m.address + m.length && m.address < g.address + g.length) return false;
        }
        if (free == kMaxRegions) return false;
        auto* view = accept_mapping(channel, g);
        if (!view) return false;
        native[free] = {view, g.extent};
        regions[free] = {g.address, g.length, g.protection, view + g.offset};
    }
    return true;
}

void LocalViews::clear() {
    for (Word i = 0; i < kMaxRegions; ++i) release(i);
}
} // namespace darling
