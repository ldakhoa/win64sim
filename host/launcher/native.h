// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>

namespace launcher {
namespace fs = std::filesystem;
using Path = fs::path;

inline void require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}
bool plain(const Path& path, bool directory = false);
std::string directory_id(const Path& path);
// Keep the directory identity live for the entire device lease. On
// Windows the handle also prevents rename or deletion until retirement.
class DirectoryPin {
    struct Native;
    std::unique_ptr<Native> os;
public:
    explicit DirectoryPin(const Path& path);
    ~DirectoryPin();
    std::string id() const;
};

// A lease requires an anonymous pipe. EOF or any control byte retires it.
bool connected();
Path executable(const char* argv0);
void background(const Path& exe, const Path& device, const std::string& boot);
void background_streams();

// Locks are held by an open, non-inherited file, never a stored process ID.
class Lock {
    struct Native;
    std::unique_ptr<Native> os;
public:
    explicit Lock(const Path& path, bool wait = false);
    ~Lock();
    bool held() const;
};

class Mapping {
    struct Native;
    std::unique_ptr<Native> os;
public:
    Mapping(const Path& path, size_t bytes);
    ~Mapping();
    void* data() const;
};
} // namespace launcher
