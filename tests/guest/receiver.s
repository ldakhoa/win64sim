// SPDX-License-Identifier: GPL-3.0-or-later
.text
.globl _main
_main:
    sub sp, sp, #48
    mov x24, x30
    mov x19, #0x400000000
    bl Lreceive
    cmp w11, #100
    b.ne Lfailed
    ldr w9, [x19, #4]
    cmp w9, w12
    b.ne Lfailed
    add w12, w9, #7
    str w12, [x19, #8]
    mov w10, #0x107
    mov w11, #101
    bl Lsend
    cbnz w0, Lfailed
    mov x0, #0
    add sp, sp, #48
    ret x24
.include "tests/guest/message.inc"
