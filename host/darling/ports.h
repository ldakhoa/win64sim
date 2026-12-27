// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "memory.h"
#include <memory>
#include <span>
#include <vector>

namespace darling {
constexpr Word send_timeout = 0x10000004;
constexpr Word receive_timeout = 0x10004003;
constexpr Word receive_interrupted = 0x10004005;
constexpr Word invalid_data = 0x10000002;
constexpr Word inbox = 0x103, peer = 0x107;
// One manager, a client, two generations of two jobs and native simhost.
constexpr Word max_tasks = 7;
constexpr Word port_deleted = 65, port_destroyed = 69, dead_name = 72;

struct Output {
    std::array<uint8_t, max_output> bytes{};
    Word size = 0;
};

struct Counts {
    Word tasks = 0, ports = 0, names = 0, queued = 0, notifications = 0;
    Word mappings = 0, backings = 0, reservations = 0;
};

// One independent IPC namespace per server. The server serializes operations
// and never exposes a task identifier as a native handle or a port name.
class Ports {
    struct Task;
    std::unique_ptr<Task[]> tasks;
    Word notifications = 0;

public:
    explicit Ports(Word count, bool bootstrap = false);
    ~Ports();
    void terminate(Word task);
    bool reactivate(Word task);
    Counts counts() const;
    Word self(Word task);
    Word reply_port(Word task);
    Word allocate(Word task, Word target, int right, Word& name);
    Word type(Word task, Word target, Word name, Word& result) const;
    Word insert(Word task, Word target, Word name, Word poly, int disposition);
    Word deallocate(Word task, Word target, Word name);
    Word mod_refs(Word task, Word target, Word name, int right, int delta);
    Word request_notification(Word task, Word target, Word name, Word kind, Word sync,
                              Word notify, Word disposition, Word& previous);
    bool inherit(Word child, Word parent, Word name);
    bool serves(Word task, Word from, Word name) const;
    std::vector<Word> managed(Word task) const;
    bool demand(Word task, Word name = 0) const;
    Word vm_allocate(Word task, Word target, uint64_t size, Word flags, uint64_t& address, Changes& changes);
    Word vm_deallocate(Word task, Word target, uint64_t address, uint64_t size, Changes& changes);
    Word send(Word task, std::span<const uint8_t> bytes, std::span<const uint8_t> ool = {},
              Changes* changes = nullptr);
    Word receive(Word task, Word name, Word option, Word capacity, Output& out, Changes* changes = nullptr);
};
} // namespace darling
