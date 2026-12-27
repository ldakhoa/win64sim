// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "entry.h"

// Public launchd job.defs subsystem, LP64 with 4-byte packing. These
// freestanding callers need no Apple runtime or server-side declarations.
#define CHECK_IN 402u
#define REGISTER 403u
#define LOOK_UP 404u
#define NOT_PRIVILEGED 1100u
#define NAME_IN_USE 1101u
#define UNKNOWN_SERVICE 1102u
#define SERVICE_ACTIVE 1103u
#define BAD_COUNT 1104u
#define ECHO "org.win64sim.echo"
#define SCALE "org.win64sim.scale"
#define CLIENT "org.win64sim.client"
#define TEMPORARY "org.win64sim.transient"
#define AUDIT 0x03000000u

static inline word new_receive(word task) {
    word name = 0;
    if (port(-16, task, 1, (address)&name, 0)) return 0;
    return name;
}

static inline word watch_port(word task, word name, word kind, word target) {
    word prior = ~0u;
    word rc = trap(-77, task, name, kind, 0, target, 21, (address)&prior, 0);
    return rc ? rc : prior;
}

static inline word audit_pid(const word* m) {
    const word trailer = m[1] / 4;
    if (m[1] > 236 || m[trailer] || m[trailer+1] != 52) return ~0u;
    return m[trailer+10];
}

static inline word bootstrap_call(word bp, word reply, word id, const char* name, word* port_name) {
    word m[72];
    const word reg = id == REGISTER;
    const word size = reg ? 184u : id == CHECK_IN ? 168u : 188u;
    header(m, reg ? 0x80001513 : 0x1513, bp, reply, id, reg);
    m[1] = size;
    if (reg) {
        descriptor(m + 7, *port_name, 19);
        m[10] = 0;
        m[11] = 1;
    } else {
        m[7] = 1;
    }
    const word start = reg ? 12u : 8u;
    // A fixed name_t, then zero flags and default pid / instance UUID.
    for (word i = start; i < size/4; ++i) m[i] = 0;
    char* dst = (char*)(m + start);
    for (word i = 0; name[i]; ++i) {
        if (i == 127) return BAD_COUNT;
        dst[i] = name[i];
    }
    const word opts = id == LOOK_UP ? (AUDIT | 3) : 3;
    word rc = message(m, opts, size, sizeof m, reply, 0);
    if (rc) return rc;
    if (m[2] || m[3] != reply || m[4] || m[5] != id + 100) return ~0u;
    if (id == LOOK_UP && audit_pid(m) != 1) return ~0u;
    if (m[0] == 0x1200 && m[1] == 36 && !m[6] && m[7] == 1)
        return reg || m[8] ? m[8] : ~0u;
    if (reg || m[0] != 0x80001200 || m[6] != 1 || !m[7] || m[7] == ~0u || m[8]) return ~0u;
    if (id == CHECK_IN) {
        if (m[1] != 64 || m[9] != (16 << 16) || m[10] || m[11] != 1) return ~0u;
    } else if (m[1] != 40 || m[9] != (17 << 16)) return ~0u;
    *port_name = m[7];
    return 0;
}
