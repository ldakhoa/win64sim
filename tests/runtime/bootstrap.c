// SPDX-License-Identifier: GPL-3.0-or-later
// A redistributable MH_DYLINKER that must fix its own two pointers
// before it can use the normal guest loader. No SDK or host symbols.
#include "../dyld/layout.h"

extern u64 prepare(u64, const char **, const char **, const char **, const byte *,
                   const byte *, u64, const struct helpers *, u64 *);

static const char kernel[] = "/usr/lib/system/libsystem_kernel.dylib";
static const char *volatile writable_pointer = kernel;
__attribute__((used, section("__DATA_CONST,__const")))
static const char *const constant_pointer = kernel;
static volatile u32 boots;

static const char *relocate(const byte *header, u64 slide) {
    struct image im;
    im.base = header;
    im.preferred = (u64)header - slide;
    im.nseg = im.ndep = im.reexports = 0;
    im.chains.data = 0;
    im.chains.size = 0;
    const byte *cmd = header + 32;
    const u32 count = get32(header + 16);
    for (u32 i = 0; i < count; ++i, cmd += get32(cmd + 4)) {
        if (get32(cmd) == segment64) {
            if (im.nseg == max_segments) return "self segment limit";
            im.segments[im.nseg++] = (const struct segment *)cmd;
        } else if (get32(cmd) == chained_fixups) {
            if (!im.nseg) return "missing self linkedit";
            const struct segment *link = im.segments[im.nseg - 1];
            const u64 offset = get32(cmd + 8) - link->fileoff;
            im.chains.size = get32(cmd + 12);
            if (!within(link->filesize, offset, im.chains.size)) return "bad self linkedit";
            im.chains.data = header + (link->vmaddr - im.preferred) + offset;
        }
    }
    if (!im.chains.data || im.chains.size < 28 || get32(im.chains.data + 16))
        return "self imports unsupported";
    const char *error = bind_image(&im);
    if (error) return error;
    const char *const volatile *sealed = &constant_pointer;
    if (!slide || *sealed != kernel || writable_pointer != kernel || boots++)
        return "self rebase missing";
    return 0;
}

static const char *check_helpers(const struct helpers *sys) {
    for (unsigned n = 1; n <= 67; ++n) {
        int enabled = n <= 9 || (12 <= n && n <= 16) || (22 <= n && n <= 29) || n == 37 ||
                      n == 48 || n == 54 || n == 55 || (59 <= n && n <= 61) || n >= 66;
        if (enabled != !!get64((const byte *)sys + 8 * n)) return "wrong v18 slot map";
    }
    if (sys->getpid() <= 0 || sys->getpid() != sys->getpid()) return "getpid mismatch";
    char path[max_path];
    path[0] = 'a';
    if (sys->getcwd(path, 4) || *sys->error() != 34 || path[0] != 'a' ||
        sys->getcwd(path, sizeof path) != path || !equal(path, "/app")) return "getcwd mismatch";
    if (sys->realpath("/app/../outside.dylib", path) || *sys->error() != 13 ||
        sys->realpath(writable_pointer, path) != path || !equal(path, kernel))
        return "realpath mismatch";
    u64 addr = sys->mmap(0, 16384, 3, 0x1002, -1, 0);
    if (addr == ~0ull) return "private page unavailable";
    *(volatile u32 *)addr = 71;
    if (sys->madvise(addr, 16384, 3) || !sys->madvise(addr + 1, 16383, 0) ||
        *sys->error() != 22 || *(volatile u32 *)addr != 71 || sys->munmap(addr, 16384) ||
        !sys->madvise(addr, 16384, 3) || *sys->error() != 12) return "madvise mismatch";
    void *volatile ptr = path;
    if (sys->compare_swap(0, (void *)kernel, &ptr) || ptr != path) return "unexpected pointer exchange";
    if (!sys->compare_swap(path, (void *)kernel, &ptr)) return "pointer exchange failed";
    sys->barrier();
    if (ptr != kernel) return "pointer exchange mismatch";
    u32 ports[2] = {321, 123}, count = 2;
    if (sys->notify_get(ports, &count) || count || ports[0] != 321 || ports[1] != 123)
        return "unexpected monitor";
    u64 size = 0;
    u32 value = 33;
    if (sys->sysctlbyname("hw.cputype", 0, &size, 0, 0) || size != 4) return "bad sysctl size";
    size = 1;
    if (!sys->sysctlbyname("hw.cputype", &value, &size, 0, 0) || *sys->error() != 12 || value != 33)
        return "short sysctl write";
    size = 4;
    if (sys->sysctlbyname("hw.cputype", &value, &size, 0, 0) || value != 0x100000c ||
        sys->sysctlbyname("hw.cpusubtype", &value, &size, 0, 0) || value ||
        sys->sysctlbyname("hw.optional.arm64", &value, &size, 0, 0) || value != 1 ||
        !sys->sysctlbyname("hw.unknown", &value, &size, 0, 0) || *sys->error() != 2 ||
        !sys->sysctlbyname("hw.cputype", &value, &size, &value, sizeof value) || *sys->error() != 1)
        return "guest sysctl mismatch";
    return 0;
}

u64 bootstrap(u64 argc, const char **argv, const char **envp, const char **apple,
              const byte *mh, const byte *dyld, u64 slide, const struct helpers *sys, u64 *glue) {
    if (!sys || sys->version != 18) return 0;
    const char *error = relocate(dyld, slide);
    if (!error) error = check_helpers(sys);
#if PROBE_GAP
    // This deliberate demand is a reproducible fixture gap. It is not
    // a trace of Apple's loader or a prediction about its first failure.
    if (!error && !get64((const byte *)sys + 8 * 64)) error = "missing v18 slot 64 getattrlist";
#endif
    if (error) {
        u64 n = 0;
        while (error[n]) ++n;
        sys->write(2, error, n);
        return 0;
    }
    return prepare(argc, argv, envp, apple, mh, dyld, slide, sys, glue);
}
