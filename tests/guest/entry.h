// SPDX-License-Identifier: GPL-3.0-or-later
// Independent guest-side LP64 Mach wire layout. No SDK, generated server
// declarations, host addresses or native handles are available here.
#pragma once
#include "mach.h"

#define VM_PAGE 16384UL
#define DATA_ADDR 0x100000
#define NAMED_CREATE 0x020000
#define SERVICE_NAME 0x6f686365u // "echo", a fixture service identifier

static inline volatile word* data_at(address a) {
    return (volatile word*)a;
}

static inline void put64(word* p, address value) {
    p[0] = (word)value;
    p[1] = (word)(value >> 32);
}

static inline address get64(const word* p) {
    return p[0] | ((address)p[1] << 32);
}

static inline word allocate_vm(word task, address size, address* result) {
    *result = 0;
    return trap(-10, task, (address)result, size, 1, 0, 0, 0, 0);
}

static inline word release_vm(word task, address addr, address size) {
    return trap(-12, task, addr, size, 0, 0, 0, 0, 0);
}

static inline void descriptor(word* p, word name, word disposition) {
    p[0] = name;
    p[1] = 0;
    p[2] = disposition << 16;
}

static inline void object_request(word* m, word task, word reply, word id, word size, word name) {
    header(m, 0x80001513, task, reply, id, 1);
    m[1] = size;
    descriptor(m + 7, name, 19);
    m[10] = 0;
    m[11] = 1;
}

static inline word invoke(word* m, word reply, word size, word returns_port) {
    const word id = m[5];
    const word rc = message(m, 3, m[1], 128, reply, 0);
    if (rc) return rc;
    if (m[2] || m[3] != reply || m[4] || m[5] != id + 100) return ~0u;
    if (m[0] == 0x1200 && m[1] == 36 && !m[6] && m[7] == 1 && m[8]) return m[8];
    if (m[1] != size || m[size/4] || m[size/4 + 1] != 8) return ~0u;
    if (returns_port) {
        if (m[0] != 0x80001200 || m[6] != 1 || m[8] || m[9] != (17 << 16)) return ~0u;
    } else if (m[0] != 0x1200 || m[6] || m[7] != 1 || m[8]) return ~0u;
    return 0;
}

static inline word get_bootstrap(word task, word reply, word* result) {
    word m[32];
    header(m, 0x1513, task, reply, 3409, 0);
    m[1] = 36;
    m[7] = 1;
    m[8] = 4; // TASK_BOOTSTRAP_PORT
    word error = invoke(m, reply, 40, 1);
    if (!error) *result = m[7];
    return error;
}

static inline word set_bootstrap(word task, word reply, word name) {
    word m[32];
    object_request(m, task, reply, 3410, 52, name);
    m[12] = 4;
    return invoke(m, reply, 36, 0);
}

static inline word make_entry(word task, word reply, word parent, address start, address size,
                              word protection, word* result, address* length) {
    word m[32];
    object_request(m, task, reply, parent ? 4817 : 3825, 68, parent);
    put64(m + 12, size);
    put64(m + 14, start);
    m[16] = protection;
    word error = invoke(m, reply, 56, 1);
    if (error) return error;
    if (!m[7] || m[10] || m[11] != 1) return ~0u;
    *result = m[7];
    *length = get64(m + 12);
    return 0;
}

static inline void map_request(word* m, word task, word reply, word name, address offset,
                               address size, word flags, word copy, word protection) {
    object_request(m, task, reply, 4811, 100, name);
    put64(m + 12, 0);
    put64(m + 14, size);
    put64(m + 16, 0);
    m[18] = flags;
    put64(m + 19, offset);
    m[21] = copy;
    m[22] = m[23] = protection;
    m[24] = 1; // VM_INHERIT_DEFAULT
}

static inline word map_entry(word task, word reply, word name, address offset, address size,
                             word flags, word copy, word protection, address* result) {
    word m[32];
    map_request(m, task, reply, name, offset, size, flags, copy, protection);
    word error = invoke(m, reply, 44, 0);
    if (!error) *result = get64(m + 9);
    return error;
}
