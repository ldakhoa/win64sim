// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "registry.h"
#include <atomic>
#include <thread>
#include "../simfb/protocol.h"

namespace launcher {
enum class Op : uint32_t { boot, query, launch, terminate, stop, tap, refresh, type };

struct State {
    uint64_t boot = 0;
    uint32_t manager = 0, pid = 0, version = 0, proof = 0, requests = 0;
    uint32_t clean_exits = 0, sequence = 0;
    uint32_t home_pid = 0, echo_pid = 0, scale_pid = 0, challenge = 0;
    bool home = false;
    Tree tree{};
};

// Lease workers host their supervisor in-process. Closing the worker
// releases the Windows job even if the local client disappears abruptly.
struct Resident {
    std::atomic<bool> cancelled{false};
    std::thread thread;
    ~Resident();
};

State fixture_ready(const Device& d, const Kit& kit, const State& state);
bool can_type(const Tree& tree, const std::string& text);
State request(const Device& device, const Kit& kit, Op action, uint32_t x = 0, uint32_t y = 0,
              const std::string& text = {}, Resident* resident = nullptr);
void serve(const Device& device, const Kit& kit, const std::string& boot, const std::atomic<bool>* cancelled = nullptr);
} // namespace launcher
