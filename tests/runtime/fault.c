// SPDX-License-Identifier: GPL-3.0-or-later
#include "kernel.h"

// Every variant must fault at the actual ARM64 access or SVC.
int main(void) {
    word task = task_self_trap();
    CHECK(task, 151);
#if FAULT == 1 || FAULT == 2
    address page;
    CHECK(!vm_allocate(task, &page, 1, any), 152);
# if FAULT == 1
    CHECK(!vm_protect(task, page, 1, 0, prot_read), 153);
    *(volatile word *)page = 1;
# else
    CHECK(!vm_deallocate(task, page, 1), 154);
    return *(volatile word *)page;
# endif
#elif FAULT == 3
    const struct process *info = snapshot(task);
    CHECK(info && info->count == 2, 155);
    *(volatile word *)info = 0;
#elif FAULT == 4
    __asm volatile("svc #0x11d" ::: "memory");
#else
# error unsupported fault
#endif
    return 156;
}
