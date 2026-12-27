// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ports.h"

namespace darling {
struct Child {
    Endpoint ep{};
    int32_t pid = 0, tid = 0;
    Handle process = 0;
};

struct Event {
    enum Kind { idle, request, worker_request, exited, input } kind;
    Word index = 0, value = 0;
};

// The server controls only its own children. "stop" takes a slot index,
// never a PID. A supervisor crash must also release the guest processes.
class Processes {
    struct Native;
    std::unique_ptr<Native> os;
    std::array<Child, max_tasks> children{}, workers{};
    bool control;
public:
    Processes(const char* page_path, bool control);
    ~Processes();
    const Child& start(Word index, const char* host, const char* guest,
                       const char* display = nullptr, const char* runtime = nullptr);
    const Child& child(Word index) const { return children.at(index); }
    const Child& worker(Word index) const { return workers.at(index); }
    void stop(Word index);
    Event wait(int timeout_ms);
};
} // namespace darling
