// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ports.h"

namespace darling {
// The native parent participates as a separate Mach task. It controls
// process launch, never the guest's service names or reply payloads.
class SimHost {
    static constexpr Word native = max_tasks - 1;
    Word task = 0;
    Word domain = 0;
public:
    explicit SimHost(Ports& ports);
    bool pump(Ports& ports);
    bool ready(const Ports& ports) const { return domain && ports.serves(0, native, domain); }
};
} // namespace darling
