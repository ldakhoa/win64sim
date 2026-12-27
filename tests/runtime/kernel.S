// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone counterpart to x86Sim's emit_stub. LLD builds real exported
// symbols, an install name and an export trie for the ARM64 guest linker.
.text
.p2align 2
.macro thunk name, slot
.globl \name
\name:
    svc #(0x100 + \slot)
    ret
.endm
#define KERNEL(name, slot) thunk _##name, slot
#include "../../host/arm64jit/kernel.def"
