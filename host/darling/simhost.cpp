// SPDX-License-Identifier: GPL-3.0-or-later
// The host side of x86Sim's host/simhost/simhost.c iOS bootstrap exchange.
// All rights, including the retained send right, go through the registry.
#include "simhost.h"
#include "message.h"
#include <stdexcept>

namespace darling {
SimHost::SimHost(Ports& ports) : task(ports.self(native)) {
    if (ports.insert(native, task, inbox, inbox, mach::make_send) || !ports.inherit(0, native, inbox))
        throw std::runtime_error("could not install simhost bootstrap port");
}

bool SimHost::pump(Ports& ports) {
    Output out;
    const Word status = ports.receive(native, inbox, 0x03000002, max_output, out);
    if (status == receive_timeout) return false;
    const auto* in = out.bytes.data();
    const auto h = mach::get<mach::Header>(in, 0);
    // Only the initial manager inherits the simhost port. The sender ID
    // in the Mach audit trailer was stamped by the server at copyin.
    if (status || domain || h.id != 708 || h.size != 24 || h.bits != 0x1112 ||
        !h.remote || out.size != 76 || mach::get(in, 64) != 1)
        throw std::runtime_error("invalid simhost service-port request");
    if (ports.allocate(native, task, 1, domain) ||
        ports.insert(native, task, domain, domain, mach::make_send))
        throw std::runtime_error("could not create service port");
    const Word reply[]{mach::complex | mach::move_once, 40, h.remote, 0, 0, h.id + 100,
                       1, domain, 0, mach::move_receive << 16};
    if (ports.send(native, {reinterpret_cast<const uint8_t*>(reply), sizeof reply}))
        throw std::runtime_error("could not transfer service receive right");
    return true;
}
} // namespace darling
