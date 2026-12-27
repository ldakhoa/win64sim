// SPDX-License-Identifier: GPL-3.0-or-later
extern void record(unsigned);
static int bonus;

__attribute__((constructor))
static void option_init(void) {
    record(5);
    bonus = 13;
}

int optional_value(void) { return bonus; }
