// SPDX-License-Identifier: GPL-3.0-or-later
extern int step(int), bias;
extern unsigned step_count;

int calculate(int n) {
    if (step_count) return -1;
    const int result = step(n);
    return step_count == 1 && result == bias + n ? result : -1;
}

int announce(void) {
    static const char line[] = "Win64Sim dylib OK\n";
    register unsigned long fd __asm("x0") = 1;
    register const char *buf __asm("x1") = line;
    register unsigned long len __asm("x2") = sizeof line - 1;
    register unsigned long call __asm("x16") = 4;
    __asm volatile("svc #0x80" : "+r"(fd) : "r"(buf), "r"(len), "r"(call) : "cc", "memory");
    return fd == sizeof line - 1;
}
