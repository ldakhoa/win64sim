// SPDX-License-Identifier: GPL-3.0-or-later
// A second MH_DYLINKER entry checks the v18 ABI without relying on a
// library export. It then calls exactly the regular guest prepare code.
#include "../dyld/layout.h"

extern u64 prepare(u64, const char **, const char **, const char **, const byte *,
                   const byte *, u64, const struct helpers *, u64 *);

static int check_view(const struct helpers *sys, u32 task, const byte *main, u32 count) {
    u32 out[6], words = 5;
    out[5] = 0x55aa55aa;
    if (sys->task_info(task, 17, out, &words) || words != 5 || out[5] != 0x55aa55aa ||
        get64((const byte *)(out + 2)) != 368 || out[4] != 1) return 0;
    const struct all_infos *state = (const struct all_infos *)get64((const byte *)out);
    return state && state != sys->process_info() && state->self == state &&
           state->version == 17 && state->count == count && state->array[0].header == main;
}

static int check_vm(const struct helpers *sys, u32 task) {
    const u64 page = 16384;
    const u64 temp = sys->mmap(0, page, 3, 0x1002, -1, 0);
    if (temp == ~0ull || temp % page) return 0;
    u64 block = 0;
    if (sys->vm_allocate(task, &block, page, 1) || block == temp || block % page) return 0;
    *(volatile u64 *)temp = 0x123456789abcdef0ull;
    if (sys->vm_copy(task, temp, page, block) || *(volatile u64 *)block != *(volatile u64 *)temp)
        return 0;
    if (sys->vm_protect(task, block, page, 0, 1) || sys->vm_copy(task, temp, 8, block) != 2 ||
        sys->vm_protect(task, block, page, 0, 3) || sys->vm_deallocate(task, block, page) ||
        sys->munmap(temp, page)) return 0;
    return 1;
}

u64 check_prepare(u64 argc, const char **argv, const char **envp, const char **apple,
                  const byte *mh, const byte *dyld, u64 slide, const struct helpers *sys, u64 *glue) {
    if (!sys || sys->version != 18) return 0;
    const u32 task = sys->task_self();
    const u64 begin = sys->absolute_time();
    u32 timebase[2];
    if (!task || sys->timebase(timebase) || timebase[0] != 125 || timebase[1] != 3 ||
        !check_view(sys, task, mh, 1) || !check_vm(sys, task)) return 0;
    const u64 main = prepare(argc, argv, envp, apple, mh, dyld, slide, sys, glue);
    if (!main) return 0;
    const struct all_infos *live = sys->process_info();
    if (live->self != live || live->dyld != dyld || !live->count || live->timestamp < begin ||
        live->timestamp > sys->absolute_time() || !check_view(sys, task, mh, live->count + 1) ||
        sys->port_deallocate(task, task)) return 0;
    return main;
}
