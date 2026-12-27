// SPDX-License-Identifier: GPL-3.0-or-later
// Fail a write, observe Darwin errno in x0 and carry, then return through LR.
.text
.p2align 2
.globl _main
_main:
    mov x0, #9
    adr x1, _main
    mov x2, #1
    mov x16, #4
    svc #0x80
    b.cc Lfail
    cmp x0, #9
    b.ne Lfail
    cbnz x1, Lfail
    cmp x2, #1
    b.ne Lfail
    mov x0, #1
    mov x1, #0
    mov x16, #4
    svc #0x80
    b.cc Lfail
    cmp x0, #14
    b.ne Lfail
    mov x16, #999
    svc #0x80
    b.cc Lfail
    cmp x0, #78
    b.ne Lfail
    mov x0, #0
    ret
Lfail:
    mov x0, #92
    ret
