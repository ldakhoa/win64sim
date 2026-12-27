// SPDX-License-Identifier: GPL-3.0-or-later
#include "kernel.h"

static const struct process *initial;
static address timestamp;
static word task;
extern int calculate(int);
#ifdef AS_JOB
extern int run_job(void);
#endif

static int same(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static int image(const struct entry *e, const char *path, word type) {
    return e->header && e->header[0] == 0xfeedfacf && e->header[1] == 0x100000c &&
           e->header[3] == type && e->path && same(e->path, path) && !e->modified;
}

__attribute__((constructor))
static void boot(int argc, const char **argv, const char **envp, const char **apple,
                 const word *const *vars) {
    (void)envp;
    (void)apple;
    task = task_self_trap();
    const struct process *p = snapshot(task);
    if (argc != 1 || !task || !p || p->version != 17 || p->self != p || !p->changed ||
        p->count != 4 || p->initial_count != p->count || !p->images ||
        p->images[0].header != *vars || !image(p->images, argv[0], 2) ||
        !image(p->images + 1, "/usr/lib/system/libsystem_kernel.dylib", 6) ||
        !image(p->images + 2, "/app/libcalc.dylib", 6) ||
        !image(p->images + 3, "/app/libleaf.dylib", 6) ||
        !p->dyld || p->dyld[3] != 7 || !same(p->dyld_path, "/usr/lib/dyld")) return;
    timestamp = p->changed;
    initial = p;
}

int main(int argc, const char **argv) {
    CHECK(initial && snapshot(task) == initial && initial->changed == timestamp, 101);
    CHECK(argc == 1 && image(initial->images, argv[0], 2) && calculate(23) == 42, 102);
    word ratio[2];
    CHECK(!mach_timebase_info(ratio) && ratio[0] == 125 && ratio[1] == 3, 103);
    address before = mach_absolute_time(), freq, ticks;
    __asm volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    __asm volatile("mrs %0, cntvct_el0" : "=r"(ticks));
    const address after = mach_absolute_time();
    CHECK(freq == 24000000 && before >= timestamp && ticks >= before && after >= ticks, 104);
    address page = 0;
    CHECK(!vm_allocate(task, &page, 2 * page_size, any) && !(page % page_size), 105);
    *(volatile word *)page = 0x1a2b3c4d;
    CHECK(!vm_copy(task, page, page_size, page + page_size), 106);
    CHECK(!vm_protect(task, page, page_size, 0, prot_read), 107);
    CHECK(*(volatile word *)(page + page_size) == 0x1a2b3c4d, 108);
    CHECK(vm_copy(task, page + page_size, 4, page) == 2, 109);
    CHECK(!vm_deallocate(task, page, 2 * page_size), 110);
#ifdef AS_JOB
    // Acquire from the current Darling task through an XNU trap and
    // drop the same name through the dylib. Both references must agree.
    CHECK(port(-28, 0, 0, 0, 0) == task, 111);
    CHECK(!mach_port_deallocate(task, task) && snapshot(task) == initial, 112);
#endif
    CHECK(!mach_port_deallocate(task, task) && !snapshot(task), 113);
#ifdef AS_JOB
    return run_job();
#else
    static const char line[] = "images=4 timebase=125/3 vm=ok\n";
    CHECK(trap(4, 1, (address)line, sizeof line - 1, 0, 0, 0, 0, 0) == sizeof line - 1, 114);
    return 42;
#endif
}
