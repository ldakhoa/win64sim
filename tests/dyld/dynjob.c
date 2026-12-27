// SPDX-License-Identifier: GPL-3.0-or-later
// Both launches need fresh library data, then execute the unchanged M4 job.
extern int calculate(int), run_job(void);

int main(void) {
    if (calculate(23) != 42) return 98;
    return run_job();
}
