// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../launcher/registry.h"
#include "protocol.h"

namespace launcher {
struct State;
class Ring {
    Mapping map;
    uint32_t last = 0, writable = 0;
public:
    explicit Ring(const Device& device);
    ~Ring();
    void begin(DisplayPage& page);
    void publish(const DisplayPage& page, uint32_t pid);
    uint32_t sequence() const { return last; }
};

using Frame = std::vector<uint8_t>;
bool frame_available(const Device& device, const State& state);
Frame frame(const Device& device, const State& state);
std::string snapshot(const Device& device, const State& state);
Frame encode_png(const Frame& pixels);
void screenshot(const Path& path, const Frame& pixels);
void view(const Device& device, const Kit& kit, bool hidden);
std::string reader(const Device& device, const State& state);
} // namespace launcher
