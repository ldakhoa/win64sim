// SPDX-License-Identifier: GPL-3.0-or-later
// Freestanding ARM64 guest calls. No SDK, imports, or shared server headers.
#pragma once
typedef unsigned word;
typedef unsigned long address;
#define PAGE ((volatile word*)0x400000000UL)
#define INBOX 0x103
#define PEER 0x107
#define CHECK(condition, code) do { if (!(condition)) return (code); } while (0)

static inline word trap(long number, address a0, address a1, address a2, address a3,
                        address a4, address a5, address a6, address a7) {
    register address x0 __asm__("x0") = a0;
    register address x1 __asm__("x1") = a1;
    register address x2 __asm__("x2") = a2;
    register address x3 __asm__("x3") = a3;
    register address x4 __asm__("x4") = a4;
    register address x5 __asm__("x5") = a5;
    register address x6 __asm__("x6") = a6;
    register address x7 __asm__("x7") = a7;
    register long x16 __asm__("x16") = number;
    __asm__ volatile("svc #0x80" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
                     "r"(x5), "r"(x6), "r"(x7), "r"(x16) : "cc", "memory");
    return (word)x0;
}

static inline word port(long number, word task, word name, address arg, word disposition) {
    return trap(number, task, name, arg, disposition, 0, 0, 0, 0);
}

static inline void header(word* msg, word bits, word remote, word local, word id, word body) {
    msg[0] = bits;
    msg[1] = 28;
    msg[2] = remote;
    msg[3] = local;
    msg[4] = 0;
    msg[5] = id;
    msg[6] = body;
}

static inline word message(word* msg, word options, word send, word capacity, word name, word timeout) {
    return trap(-31, (address)msg, options, send, capacity, name, timeout, 0, 0);
}
