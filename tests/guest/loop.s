// SPDX-License-Identifier: GPL-3.0-or-later
.text
.globl _main
_main:
Lagain:
    add x0, x0, #1
    b Lagain
