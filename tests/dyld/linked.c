// SPDX-License-Identifier: GPL-3.0-or-later
extern int calculate(int), announce(void), step(int), bias;
extern unsigned step_count;

int main(int argc, char **argv, char **envp, char **apple) {
    if (argc != 1 || !argv[0] || argv[1] || *envp || !apple[0] || apple[1]) return 90;
    // Both the executable and libcalc depend on the very same libleaf.
    int answer = calculate(23);
    if (answer != bias + 23 || step_count != 1) return 91;
    ++bias;
    if (step(22) != answer || step_count != 2) return 92;
    if (!announce()) return 93;
    return answer;
}
