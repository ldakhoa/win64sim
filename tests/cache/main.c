// SPDX-License-Identifier: GPL-3.0-or-later
#include "../threads/thread.h"
extern int value(void);
extern int both(void);

static int result;

__attribute__((constructor))
static void ready(void) {
    static const char out[] = "cache constructor\n";
    if (trap(4, 1, (address)out, sizeof out - 1, 0, 0, 0, 0, 0) == sizeof out - 1)
        result = value();
}

int main(void) {
    CHECK(pthread_main_np() && pthread_self() && result == value() && both() == 7, 221);
    const struct process *info = snapshot(task_self_trap());
    CHECK(info && info->count == 7 && info->initial_count == 7, 222);
    word stubs = 0, cached = 0;
    for (word i = 1; i != info->count; ++i) {
        const struct entry *e = info->images + i;
        CHECK(e->header && e->header[0] == 0xfeedfacf && e->path, 223);
        address base = (address)e->header;
        if (!_platform_memcmp(e->path, "/usr/lib/system/", 16)) {
            CHECK(base >= 0x2fff00000UL && base < 0x2fffc0000UL && !(base & 0x3ffff), 224);
            stubs |= 1u << ((base - 0x2fff00000UL) / 0x40000);
        } else {
            CHECK(!_platform_memcmp(e->path, "/app/", 5) && base >= 0x1c0000000UL &&
                  base < 0x1c1000000UL && !(base & 0x3fff), 225);
            ++cached;
        }
    }
    CHECK(stubs == 7 && cached == 3, 226);
    static const char out[] = "images=7 system=3 cached=3\n";
    CHECK(trap(4, 1, (address)out, sizeof out - 1, 0, 0, 0, 0, 0) == sizeof out - 1, 227);
    return result + both();
}
