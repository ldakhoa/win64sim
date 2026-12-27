// SPDX-License-Identifier: GPL-3.0-or-later
#include "kernel.h"

int main(void) {
    const word task = task_self_trap();
    CHECK(task, 121);
    address dest = 9;
    CHECK(vm_allocate(0, &dest, page_size, any) == 16 && dest == 9, 122);
    CHECK(vm_allocate(task, &dest, page_size, 0) == 4 && dest == 9, 123);
    CHECK(vm_allocate(task, 0, page_size, any) == 1, 124);
    CHECK(vm_allocate(task, &dest, ~0ul, any) == 3 && dest == 9, 125);
    // A normal 128 KiB dyld pool, using a VM allocation tag.
    const address size = 8 * page_size;
    CHECK(!vm_allocate(task, &dest, size, 0x2a000001) && !(dest % page_size), 126);
    volatile word *data = (volatile word *)dest;
    CHECK(!data[0] && !data[size / 4 - 1], 127);
    data[0] = 0xdeadbeef;
    data[size / 4 - 1] = 13;
    CHECK(!vm_protect(task, dest, size, 0, prot_read), 128);
    CHECK(vm_copy(task, dest, 4, dest + page_size) == 2, 129);
    CHECK(!vm_protect(task, dest, size, 0, rw), 130);
    CHECK(!vm_copy(task, dest, 4, dest + page_size) && data[page_size / 4] == data[0], 131);
    CHECK(!vm_protect(task, dest + page_size, 1, 1, prot_read), 132);
    CHECK(vm_protect(task, dest, size, 0, rw) == 2, 133);
    CHECK(vm_protect(task, dest, size, 0, 5) == 2, 134);
    CHECK(vm_copy(task, ~0ul - 3, 8, dest) == 1 && data[0] == 0xdeadbeef, 135);
    CHECK(!vm_deallocate(task, dest, size) && vm_deallocate(task, dest, 1) == 1, 136);
    const address anon = mmap(0, size, rw, private_anon, -1, 0);
    CHECK(anon != ~0ul && !(anon % page_size), 137);
    data = (volatile word *)anon;
    CHECK(!data[0] && !data[size / 4 - 1] && !data[page_size / 4], 138);
    CHECK(munmap(anon + 1, 1) == -1 && *__error() == 22, 139);
    CHECK(!munmap(anon, size), 140);
    CHECK(mmap(0, size, 7, private_anon, -1, 0) == ~0ul && *__error() == 13, 141);
    CHECK(mmap(0, ~0ul, rw, private_anon, -1, 0) == ~0ul && *__error() == 12, 142);
    struct query result;
    result.canary = 15;
    result.size = 7;
    word count = 4;
    CHECK(task_info(task, 17, &result, &count) == 4 && count == 4 && result.size == 7, 143);
    count = 5;
    CHECK(task_info(task, 16, &result, &count) == 4 && result.size == 7, 144);
    CHECK(task_info(task, 17, 0, &count) == 1 && count == 5, 145);
    CHECK(task_info(task, 17, &result, 0) == 1 && result.canary == 15, 146);
    CHECK(mach_timebase_info(0) == 1 && mach_port_deallocate(task, 1) == 15, 147);
    CHECK(!mach_port_deallocate(task, task), 148);
    CHECK(task_info(task, 17, &result, &count) == 16, 149);
    CHECK(vm_allocate(task, &dest, page_size, any) == 16, 150);
    return 31;
}
