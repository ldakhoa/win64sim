// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Independent, SDK-free consumer declarations for the public kernel calls.
#include "../guest/mach.h"

enum { page_size = 16384, any = 1, prot_read = 1, rw = 3, private_anon = 0x1002 };
extern word task_self_trap(void);
extern word mach_port_deallocate(word, word);
extern word mach_timebase_info(word *);
extern address mach_absolute_time(void);
extern word task_info(word, word, void *, word *);
extern word vm_allocate(word, address *, address, word);
extern word vm_protect(word, address, address, int, word);
extern word vm_copy(word, address, address, address);
extern word vm_deallocate(word, address, address);
extern address mmap(address, address, int, int, int, address);
extern int munmap(address, address);
extern int *__error(void);

struct entry {
    const word *header;
    const char *path;
    address modified;
};
struct process {
    word version, count;
    const struct entry *images;
    address unused1[2];
    const word *dyld;
    address unused2[8];
    const struct process *self;
    address initial_count;
    address unused3[8];
    address changed;
    const char *dyld_path;
    address unused4[21];
};
struct query {
    const struct process *info;
    address size;
    word format;
    word canary;
};
_Static_assert(sizeof(struct process) == 368 && sizeof(struct entry) == 24, "Darwin LP64");
_Static_assert(__builtin_offsetof(struct query, canary) == 20, "task_info writes five words");

static inline const struct process *snapshot(word task) {
    struct query result;
    result.canary = 0xa55a1234;
    word count = 6;
    if (task_info(task, 17, &result, &count) || count != 5 || result.size != 368 ||
        result.format != 1 || result.canary != 0xa55a1234) return 0;
    return result.info;
}
