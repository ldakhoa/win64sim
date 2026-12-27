// SPDX-License-Identifier: GPL-3.0-or-later
#include "native.h"
#include <chrono>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX 1
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace launcher {
bool plain(const Path& path, bool directory) {
    const auto status = fs::symlink_status(path);
    if (!(directory ? fs::is_directory(status) : fs::is_regular_file(status))) return false;
#ifdef _WIN32
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
#endif
    return directory || fs::hard_link_count(path) == 1;
}

#ifdef _WIN32
namespace {
struct File {
    HANDLE h;
    explicit File(const Path& path, bool dir = false) {
        h = CreateFileW(path.c_str(), dir ? FILE_READ_ATTRIBUTES : GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT |
            (dir ? FILE_FLAG_BACKUP_SEMANTICS : FILE_ATTRIBUTE_NORMAL), nullptr);
        require(h != INVALID_HANDLE_VALUE, "cannot open device file");
    }
    ~File() { CloseHandle(h); }
    BY_HANDLE_FILE_INFORMATION info() const {
        BY_HANDLE_FILE_INFORMATION i{};
        require(GetFileInformationByHandle(h, &i) && !(i.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT),
                "expected plain file or directory");
        return i;
    }
};
}
bool connected() {
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    require(GetFileType(input) == FILE_TYPE_PIPE, "lease needs an input pipe");
    DWORD available = 0;
    if (PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) return !available;
    require(GetLastError() == ERROR_BROKEN_PIPE || GetLastError() == ERROR_PIPE_NOT_CONNECTED,
            "cannot inspect lease input");
    return false;
}

struct DirectoryPin::Native {
    File file;
    explicit Native(const Path& path) : file(path, true) {}
};

std::string DirectoryPin::id() const {
    auto i = os->file.info();
    require(i.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY, "expected directory handle");
    return std::to_string(i.dwVolumeSerialNumber) + "-" + std::to_string(i.nFileIndexHigh) +
           "-" + std::to_string(i.nFileIndexLow);
}

Path executable(const char*) {
    std::wstring path(32768, 0);
    DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    require(n && n < path.size(), "cannot locate launcher");
    path.resize(n);
    return fs::canonical(path);
}

void background(const Path& exe, const Path& device, const std::string& boot) {
    auto cmd = L"\"" + exe.wstring() + L"\" --serve \"" + device.wstring() + L"\" " +
               std::wstring(boot.begin(), boot.end());
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    require(CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                           nullptr, nullptr, &si, &pi), "cannot create device supervisor");
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

void background_streams() {
    // arm64host receives a duplicate of this handle, never the caller's pipes.
    HANDLE h = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    require(h != INVALID_HANDLE_VALUE && SetStdHandle(STD_ERROR_HANDLE, h), "cannot open NUL");
}

struct Lock::Native {
    File file;
    bool owned = false;
    explicit Native(const Path& path) : file(path) {
        require(file.info().nNumberOfLinks == 1, "invalid lock");
    }
    bool acquire() {
        OVERLAPPED ov{};
        owned = LockFileEx(file.h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov);
        require(owned || GetLastError() == ERROR_LOCK_VIOLATION, "lock failed");
        return owned;
    }
    ~Native() {
        OVERLAPPED ov{};
        if (owned) UnlockFileEx(file.h, 0, 1, 0, &ov);
    }
};

struct Mapping::Native {
    File file;
    void* ptr;
    Native(const Path& path, size_t bytes) : file(path) {
        auto i = file.info();
        require(i.nNumberOfLinks == 1 && !i.nFileSizeHigh && i.nFileSizeLow == bytes, "invalid device mapping");
        HANDLE mapping = CreateFileMappingW(file.h, nullptr, PAGE_READWRITE, 0, 0, nullptr);
        require(mapping != nullptr, "cannot create device mapping");
        ptr = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, bytes);
        CloseHandle(mapping);
        require(ptr != nullptr, "cannot map device");
    }
    ~Native() { UnmapViewOfFile(ptr); }
};
#else
bool connected() {
    struct stat input{};
    require(fstat(STDIN_FILENO, &input) == 0 && S_ISFIFO(input.st_mode), "lease needs an input pipe");
    pollfd fd{STDIN_FILENO, POLLIN, 0};
    int rc;
    do { rc = poll(&fd, 1, 0); } while (rc < 0 && errno == EINTR);
    require(rc >= 0, "cannot inspect lease input");
    return rc == 0;
}

struct DirectoryPin::Native {
    int fd;
    explicit Native(const Path& path) {
        fd = open(path.c_str(), O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW | O_RDONLY);
        require(fd >= 0, "cannot pin directory");
    }
    ~Native() { close(fd); }
};

std::string DirectoryPin::id() const {
    struct stat s{};
    require(fstat(os->fd, &s) == 0 && S_ISDIR(s.st_mode), "invalid directory");
    return std::to_string(s.st_dev) + "-" + std::to_string(s.st_ino);
}

Path executable(const char* argv0) {
#ifdef __linux__
    (void)argv0;
    return fs::canonical("/proc/self/exe");
#else
    return fs::canonical(argv0);
#endif
}

void background(const Path& exe, const Path& device, const std::string& boot) {
    auto pid = fork();
    require(pid >= 0, "cannot start device");
    if (!pid) {
        if (setsid() < 0) _exit(74);
        int fd = open("/dev/null", O_RDWR);
        if (fd < 0) _exit(74);
        for (int i = 0; i < 3; ++i) if (dup2(fd, i) < 0) _exit(74);
        if (fd > 2) close(fd);
        execl(exe.c_str(), exe.c_str(), "--serve", device.c_str(), boot.c_str(), static_cast<char*>(nullptr));
        _exit(74);
    }
}
void background_streams() {}

namespace {
struct File {
    int fd;
    explicit File(const Path& path) {
        fd = open(path.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        require(fd >= 0, "cannot open device file");
    }
    struct stat info() const {
        struct stat s{};
        require(!fstat(fd, &s) && S_ISREG(s.st_mode) && s.st_nlink == 1, "invalid device file");
        return s;
    }
    ~File() { close(fd); }
};
}
struct Lock::Native {
    File file;
    bool owned = false;
    explicit Native(const Path& path) : file(path) { file.info(); }
    bool acquire() {
        owned = flock(file.fd, LOCK_EX | LOCK_NB) == 0;
        require(owned || errno == EWOULDBLOCK, "lock failed");
        return owned;
    }
};
struct Mapping::Native {
    void* ptr;
    size_t size;
    Native(const Path& path, size_t bytes) : size(bytes) {
        File file(path);
        require(file.info().st_size == static_cast<off_t>(size), "invalid device mapping");
        ptr = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, file.fd, 0);
        require(ptr != MAP_FAILED, "cannot map device");
    }
    ~Native() { munmap(ptr, size); }
};
#endif

DirectoryPin::DirectoryPin(const Path& path) : os(std::make_unique<Native>(path)) {}
DirectoryPin::~DirectoryPin() = default;

std::string directory_id(const Path& path) {
    return DirectoryPin(path).id();
}

Lock::Lock(const Path& path, bool wait) : os(std::make_unique<Native>(path)) {
    using namespace std::chrono;
    const auto limit = steady_clock::now() + seconds(15);
    while (!os->acquire() && wait) {
        require(steady_clock::now() < limit, "registry busy");
        std::this_thread::sleep_for(milliseconds(10));
    }
}
bool Lock::held() const { return os->owned; }
Lock::~Lock() = default;

Mapping::Mapping(const Path& path, size_t bytes) : os(std::make_unique<Native>(path, bytes)) {}
void* Mapping::data() const { return os->ptr; }
Mapping::~Mapping() = default;
} // namespace launcher
