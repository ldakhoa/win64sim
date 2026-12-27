// SPDX-License-Identifier: GPL-3.0-or-later
extern void record(unsigned);
extern int path_value(void);
static int selected;

static void top_init(void) {
    selected = path_value();
    record(3);
}

// Keep one chained, rebased function pointer. The fixture builder changes
// only this section's name and type after LLD has produced its chain.
__attribute__((used, section("__DATA_CONST,__ctor_ptr")))
static void (*const initializer)(void) = top_init;

int configuration(void) { return selected; }
