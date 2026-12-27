// SPDX-License-Identifier: GPL-3.0-or-later
// Both tasks start with a receive right named 0x103 and a send right to
// the other task's port named 0x107. The two namespaces are independent.
// Input w10 destination, w11 message id, w12 body. Buffer at sp.
Lsend:
    mov w8, #19                    // MACH_MSG_TYPE_COPY_SEND
    mov w9, #28
    stp w8, w9, [sp]
    stp w10, wzr, [sp, #8]         // remote, local
    stp wzr, w11, [sp, #16]        // voucher, id
    str w12, [sp, #24]
    mov x0, sp
    mov x1, #1                     // MACH_SEND_MSG
    mov x2, #28
    mov x3, #0
    mov x4, #0
    mov x5, #0
    mov x6, #0
    mov x16, #-31                  // mach_msg_trap
    cmp x1, #1
    svc #0x80
    b.ne Lfailed                   // Mach traps preserve NZCV and x1
    b.cc Lfailed
    cmp x1, #1
    b.ne Lfailed
    ret

Lreceive:
    mov x0, sp
    mov x1, #2                     // MACH_RCV_MSG
    mov x2, #0
    mov x3, #36                    // message and format-zero trailer
    mov x4, #0x103
    mov x5, #0
    mov x6, #0
    mov x16, #-31
    cmp x1, #2
    svc #0x80
    b.ne Lfailed
    b.cc Lfailed
    cmp x1, #2
    b.ne Lfailed
    cbz w0, Lreceived
    mov w8, #0x4005
    movk w8, #0x1000, lsl #16      // MACH_RCV_INTERRUPTED
    cmp w0, w8
    b.ne Lfailed
    mov x0, #94
    b Lexit
Lreceived:
    ldp w8, w9, [sp]
    mov w13, #0x1100               // received destination right in local bits
    cmp w8, w13
    b.ne Lfailed
    cmp w9, #28
    b.ne Lfailed
    ldp w8, w9, [sp, #8]
    cbnz w8, Lfailed
    cmp w9, #0x103
    b.ne Lfailed
    ldp w11, w12, [sp, #20]
    ldp w8, w9, [sp, #28]
    cbnz w8, Lfailed
    cmp w9, #8
    b.ne Lfailed
    ret

Lfailed:
    mov x0, #93
Lexit:
    mov x16, #1
    svc #0x80
