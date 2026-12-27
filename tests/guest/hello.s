// SPDX-License-Identifier: GPL-3.0-or-later
// ARM64 iOS Simulator ABI, freestanding. No SDK, libc or host-side message.
.text
.p2align 2
.globl _main
_main:
    sub sp, sp, #16
    mov x9, #23
    str x9, [sp]
    mov x0, #1
    adr x1, Lmessage
    mov x2, #18
    mov x16, #4
    svc #0x80
    b.cs Lfail
    cmp x0, #18
    b.ne Lfail
    ldr x0, [sp]
    add sp, sp, #16
    mov x16, #1
    svc #0x80
Lfail:
    mov x0, #91
    ret
Lmessage:
    .ascii "Win64Sim ARM64 OK\n"
