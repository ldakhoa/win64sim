// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Freestanding ARM64 fixture for the guest side of the prepare boundary.
// Image mapping checks segment geometry before publishing it to this guest.
typedef unsigned char byte;
typedef unsigned int u32;
typedef unsigned long long u64;

enum { max_libs = 10, max_segments = 6, max_runpaths = 4, max_path = 192, header_bytes = 4096 };
enum { segment64 = 0x19, load_dylib = 0xc, id_dylib = 0xd, main_command = 0x80000028,
       load_weak_dylib = 0x80000018, reexport_dylib = 0x8000001f, rpath = 0x8000001c,
       exports_trie = 0x80000033, chained_fixups = 0x80000034 };

// SyscallHelpers v18 slot numbers from x86Sim's linux/arm64jit/host.cpp.
// The supported entries are guest addresses. All other fields stay null.
struct file_stat {
    u32 device;
    unsigned short mode, links;
    byte reserved[88];
    u64 size;
    byte tail[40];
};

struct image_info {
    const byte *header;
    const char *path;
    u64 modified;
};

// Populated prefix of the live dyld_all_image_infos in Darwin's LP64 ABI.
struct all_infos {
    u32 version, count;
    struct image_info *array;
    u64 reserved1[2];
    const byte *dyld;
    u64 reserved2[8];
    struct all_infos *self;
    u64 initial_count;
    u64 reserved3[8];
    u64 timestamp;
    const char *dyld_path;
};
_Static_assert(__builtin_offsetof(struct all_infos, self) == 104, "dyld self");
_Static_assert(__builtin_offsetof(struct all_infos, timestamp) == 184, "change timestamp");

struct helpers {
    u64 version;
    int (*open)(const char *, int);
    int (*close)(int);
    long (*pread)(int, void *, u64, u64);
    long (*write)(int, const void *, u64);
    u64 (*mmap)(u64, u64, int, int, int, u64);
    int (*munmap)(u64, u64);
    int (*madvise)(u64, u64, int);
    int (*stat)(const char *, struct file_stat *);
    int (*fcntl)(int, int, ...);
    u64 unused10[2];
    char *(*getcwd)(char *, u64);
    char *(*realpath)(const char *, char *);
    u32 (*vm_allocate)(u32, u64 *, u64, u32);
    u32 (*vm_deallocate)(u32, u64, u64);
    u32 (*vm_protect)(u32, u64, u64, int, u32);
    u64 unused17[5];
    u32 (*port_deallocate)(u32, u32);
    u32 (*task_self)(void);
    u32 (*timebase)(u32 *);
    _Bool (*compare_swap)(void *, void *, void *volatile *);
    void (*barrier)(void);
    struct all_infos *(*process_info)(void);
    int *(*error)(void);
    u64 (*absolute_time)(void);
    u64 unused30[7];
    int (*getpid)(void);
    u64 unused38[10];
    u32 (*task_info)(u32, u32, void *, u32 *);
    u64 unused49[5];
    void (*notify_main)(void);
    void (*notify_images)(_Bool, u32, const byte **, const char **);
    u64 unused56[3];
    int (*fstat)(int, struct file_stat *);
    u32 (*vm_copy)(u32, u64, u64, u64);
    u32 (*notify_get)(u32 *, u32 *);
    u64 unused62[4];
    void (*notify_before_initializers)(void);
    int (*sysctlbyname)(const char *, void *, u64 *, void *, u64);
};
_Static_assert(sizeof(struct file_stat) == 144 && __builtin_offsetof(struct file_stat, size) == 96,
               "Darwin arm64 stat$INODE64");
#define SLOT(name, n) _Static_assert(__builtin_offsetof(struct helpers, name) == (n) * 8, #name)
SLOT(madvise, 7);
SLOT(getcwd, 12);
SLOT(realpath, 13);
SLOT(compare_swap, 25);
SLOT(barrier, 26);
SLOT(getpid, 37);
SLOT(notify_get, 61);
SLOT(sysctlbyname, 67);
SLOT(munmap, 6);
SLOT(stat, 8);
SLOT(fcntl, 9);
SLOT(vm_allocate, 14);
SLOT(vm_deallocate, 15);
SLOT(vm_protect, 16);
SLOT(port_deallocate, 22);
SLOT(task_self, 23);
SLOT(timebase, 24);
SLOT(process_info, 27);
SLOT(error, 28);
SLOT(absolute_time, 29);
SLOT(task_info, 48);
SLOT(notify_main, 54);
SLOT(notify_images, 55);
SLOT(fstat, 59);
SLOT(vm_copy, 60);
SLOT(notify_before_initializers, 66);
#undef SLOT

struct segment {
    u32 cmd, size;
    char name[16];
    u64 vmaddr, vmsize, fileoff, filesize;
    u32 maxprot, initprot, sections, flags;
};

struct span {
    const byte *data;
    u32 size;
};

struct image {
    const byte *base;
    const char *install_name;
    u64 preferred, entry;
    struct span exports, chains;
    const struct segment *segments[max_segments];
    struct image *deps[max_libs];
    unsigned reexports;
    struct image *parent;
    const char *runpaths[max_runpaths];
    char path[max_path];
    unsigned nseg, ndep, npaths;
    int ready;
};

struct context {
    const struct helpers *sys;
    const byte *dyld;
    struct image images[1 + max_libs];
    struct image *order[1 + max_libs];
    unsigned count, bound;
};

static inline int equal(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static inline unsigned get16(const byte *at) {
    unsigned short value;
    __builtin_memcpy(&value, at, 2);
    return value;
}

static inline u32 get32(const byte *at) {
    u32 value;
    __builtin_memcpy(&value, at, 4);
    return value;
}

static inline u64 get64(const byte *at) {
    u64 value;
    __builtin_memcpy(&value, at, 8);
    return value;
}

static inline int within(u64 size, u64 at, u64 count) {
    return at <= size && count <= size - at;
}

const char *resolve(const struct context *ctx, const struct image *im, const char *name,
                    char path[max_path], u64 *size);
const char *record_images(const struct context *ctx);
const char *bind_image(struct image *image);
const char *initialize(struct context *ctx, int argc, const char **argv, const char **envp,
                       const char **apple);
