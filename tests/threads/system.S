// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted 2026-12-27 from x86Sim linux/arm64jit/handlers.cpp guest key paths.
// Copyright (C) 2025-2026 the x86Sim authors
.text
.p2align 2
.macro stub name, number
.globl \name
\name:
    svc #\number
    ret
.endm

#if defined(BUILD_PLATFORM)
#define PLATFORM(name, number) stub _##name, number
#define PTHREAD(name, number)
#else
#define PLATFORM(name, number)
#define PTHREAD(name, number) stub _##name, number
#endif
#include "../../host/arm64jit/system.def"

#ifndef BUILD_PLATFORM
// The TSD fast paths run as ARM64. Slots 0 and 766 are read-only.
// 32 dynamic keys start at slot 256. Two parallel arrays after slot
// 767 store the process and the thread generations for each key.
.globl _pthread_self
_pthread_self:
    mrs x8, tpidrro_el0
    ldr x0, [x8]
    ret

.globl _pthread_main_np
_pthread_main_np:
    mrs x8, tpidrro_el0
    ldr x0, [x8, #6128]
    cmp x0, #1
    cset w0, eq
    ret

.macro lookup bad
    sub x9, x0, #256
    cmp x9, #32
    b.hs \bad
    mrs x8, tpidrro_el0
    add x10, x8, x9, lsl #2
    ldr w11, [x10, #6144]
    tbz w11, #0, \bad
.endm
.globl _pthread_getspecific
_pthread_getspecific:
    lookup Lempty
    ldr w12, [x10, #6272]
    cmp w11, w12
    b.ne Lempty
    ldr x0, [x8, x0, lsl #3]
    ret
Lempty:
    mov x0, #0
    ret

.globl _pthread_setspecific
_pthread_setspecific:
    lookup Linvalid
    str x1, [x8, x0, lsl #3]
    str w11, [x10, #6272]
    mov w0, #0
    ret
Linvalid:
    mov w0, #22
    ret
#endif
