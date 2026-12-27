// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "native.h"
#include "../simfb/protocol.h"
#include <vector>

namespace launcher {
inline constexpr char bundle_id[] = "org.win64sim.counter";
inline constexpr char home_id[] = "org.win64sim.home";
inline constexpr size_t control_bytes = 4096;
struct Kit {
    Path exe, host, guests;
    explicit Kit(const char* argv0);
};

struct Device {
    Path path;
    std::string name;
    bool shell = false, leased = false;
    Path app() const { return path / "Counter.app"; }
    Path data() const { return path / "Counter.data"; }
    std::string id() const { return path.filename().string(); }
    bool active() const { return !Lock(path / "run.lock").held(); }
};

bool valid_title(const std::string& text);
CounterDocument read_document(const Device& d);
void save_document(const Device& d, const CounterDocument& document);
uint64_t random_id();
std::string json(const std::string& text);
Path registry();
std::vector<Device> devices(const Path& root);
Device selected(const Path& root, const Path& path);
Device create(const Path& root, const std::string& name, bool shell, bool leased = false);
void erase(const Device& device, const Kit& kit);
unsigned installed(const Device& device, const Kit& kit);
void install(const Device& device, const Kit& kit, const Path& source);
void uninstall(const Device& device, const Kit& kit);
} // namespace launcher
