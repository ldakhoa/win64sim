// SPDX-License-Identifier: GPL-3.0-or-later
.text
.globl _main
_main:
    sub sp, sp, #48
    mov x24, x30
    mov x19, #0x400000000
    ldr w20, [x19]
    add w12, w20, #5
    str w12, [x19, #4]
    mov w10, #0x777                // no send right for this name
    mov w11, #100
    bl Lsend
    mov w8, #3
    movk w8, #0x1000, lsl #16      // MACH_SEND_INVALID_DEST
    cmp w0, w8
    b.ne Lfailed
    mov w10, #0x107
    bl Lsend
    cbnz w0, Lfailed
    bl Lreceive
    cmp w11, #101
    b.ne Lfailed
    ldr w9, [x19, #8]
    cmp w9, w12
    b.ne Lfailed
    add w20, w20, #12
    cmp w9, w20
    b.ne Lfailed
    mov x0, #0
    add sp, sp, #48
    ret x24
.include "tests/guest/message.inc"
