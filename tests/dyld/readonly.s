// SPDX-License-Identifier: GPL-3.0-or-later
// The first store to the GOT after prepare must fault.
.text
.p2align 2
.globl _main
_main:
    adrp x8, _bias@GOTPAGE
    ldr x9, [x8, _bias@GOTPAGEOFF]
    ldr w0, [x9]
    str xzr, [x8]
    ret
