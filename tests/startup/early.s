// SPDX-License-Identifier: GPL-3.0-or-later
// The GOT must be read-only by the first initializer, before main.
.text
.p2align 2
.globl _main
_main:
    mov w0, #91
    ret
.p2align 2
.globl _early_initialize
.private_extern _early_initialize
_early_initialize:
    adrp x8, _bias@GOTPAGE
    ldr x9, [x8, _bias@GOTPAGEOFF]
    ldr w0, [x9]
    str xzr, [x8]
    ret
.section __DATA,__mod_init_func,mod_init_funcs
.p2align 3
.quad _early_initialize
