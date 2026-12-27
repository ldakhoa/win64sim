// SPDX-License-Identifier: GPL-3.0-or-later
// Keep the function call and reads visible so the JIT runs compiler-generated
// ARM64 call, stack, arithmetic and return instructions without an SDK.
__attribute__((noinline))
static unsigned weighted_sum(const volatile unsigned *values) {
    unsigned sum = 0;
    for (unsigned i = 0; i < 4; ++i)
        sum += (i + 1) * values[i];
    return sum;
}

int main(void) {
    unsigned values[] = {1, 2, 3, 7};
    return (int)weighted_sum(values);
}
