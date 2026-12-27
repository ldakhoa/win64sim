// SPDX-License-Identifier: GPL-3.0-or-later
// Changing this library alone must change the executable's result.
#ifndef BIAS
#define BIAS 19
#endif
int bias = BIAS;
static int *volatile value = &bias; // a rebase in a library mapped away from zero
unsigned step_count;               // zero-fill

int step(int n) {
    ++step_count;
    return *value + n;
}
