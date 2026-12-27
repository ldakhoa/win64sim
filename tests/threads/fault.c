// SPDX-License-Identifier: GPL-3.0-or-later
#include "thread.h"

int main(void) {
    CHECK(pthread_self(), 101);
#if FAULT == 1
    slots()[0] = 1;
#elif FAULT == 2
    __asm volatile("svc #0x301" ::: "memory");
#elif FAULT == 3
    // Neither the zero page nor an overflowing range may be passed to libc.
    char good[8];
    _platform_memmove(good, (void *)(~0ul - 1), sizeof good);
#elif FAULT == 4
    _platform_memset((void *)slots(), 0, 8);
#else
# error unsupported fault
#endif
    return 103;
}
