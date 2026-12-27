// SPDX-License-Identifier: GPL-3.0-or-later
extern void record(unsigned);
extern unsigned order;
static int route;

__attribute__((constructor))
static void middle_init(void) {
    if (order == 1) route = ROUTE;
    record(2);
}

int path_value(void) { return route; }
