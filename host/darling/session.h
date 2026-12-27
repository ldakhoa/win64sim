// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "supervisor.h"
#include <chrono>
#include <optional>

namespace darling {
using Clock = std::chrono::steady_clock;

class Session {
    enum class Phase { new_task, checked_in, registered, checked_out, stopped };
    struct Pending {
        dserver_call_mach_msg_overwrite_t call;
        std::array<uint8_t, DSQ_MSG_MAX> input;
        std::vector<uint8_t> ool;
        bool sending;
        Clock::time_point started;
    };
    Phase phase = Phase::new_task;
    // Only the auxiliary ring may bind a new thread after checkout.
    int32_t worker_tid = 0;
    Cursor cursor;
    Changes changes;
    std::optional<Pending> pending;
    dserver_callnum_t number = dserver_callnum_invalid;
    void reply(const Child& c, Word status, const Output& data = {});
    void return_name(const Child& c, Word value);

public:
    void dispatch(Ports& ports, Word id, const Child& c, bool worker = false);
    bool progress(Ports& ports, Word id, const Child& c);
    void interrupt(const Child& c);
    bool blocked() const { return pending.has_value(); }
    bool registered() const { return phase == Phase::registered; }
    bool clean() const { return phase == Phase::checked_out; }
    void stop() { phase = Phase::stopped; pending.reset(); changes = {}; }
    Word requests() const { return cursor.requests; }
    Word waiting_for() const { return pending && !pending->sending ? pending->call.rcv_name : 0; }
    Clock::time_point deadline() const;
};
} // namespace darling
