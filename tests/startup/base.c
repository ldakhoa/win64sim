// SPDX-License-Identifier: GPL-3.0-or-later
// Every initializer sees this one copy, including those in indirect clients.
unsigned order;

void record(unsigned digit) {
    order = order * 10 + digit;
}

__attribute__((constructor))
static void base_init(void) {
    record(1);
}

#ifndef OLD_BASE
int enhancement(void) { return 5; }
int extra_data = 2;
#endif
