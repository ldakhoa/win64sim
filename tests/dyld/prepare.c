// SPDX-License-Identifier: GPL-3.0-or-later
#include "layout.h"

static const byte *map_library(const struct helpers *sys, int fd) {
    _Alignas(8) byte header[header_bytes];
    if (sys->pread(fd, header, sizeof header, 0) != sizeof header ||
        get32(header) != 0xfeedfacf || get32(header + 12) != 6 ||
        get32(header + 20) > header_bytes - 32) return 0;
    u64 base = 0;
    const byte *cmd = header + 32;
    const byte *end = cmd + get32(header + 20);
    while (cmd < end) {
        if (end - cmd < 8) return 0;
        const u32 size = get32(cmd + 4);
        if (size < 8 || size % 8 || size > end - cmd) return 0;
        if (get32(cmd) == segment64) {
            if (size < sizeof(struct segment)) return 0;
            const struct segment *s = (const struct segment *)cmd;
            // MH_DYLIB images link at zero. Allocate __TEXT anywhere,
            // then use MAP_PRIVATE | MAP_FIXED for the remaining segments.
            const u64 address = base + s->vmaddr;
            // Pure zero-fill segments have no file backing at all.
            const int flags = s->filesize ? (base ? 0x12 : 2) : 0x1012;
            const u64 mapped = sys->mmap(address, s->vmsize, s->initprot, flags,
                                         s->filesize ? fd : -1, s->filesize ? s->fileoff : 0);
            if (!mapped || mapped == ~0ull || (base && mapped != address)) return 0;
            if (!base) base = mapped;
        }
        cmd += size;
    }
    return (const byte *)base;
}

static const char *load(struct context *ctx, struct image *im);

static const char *dependency(struct context *ctx, struct image *im, const char *name, int weak) {
    if (im->ndep == max_libs) return "dependency limit";
    // A missing weak dylib still owns its two-level ordinal.
    struct image **dep = im->deps + im->ndep++;
    *dep = 0;
    char path[max_path];
    u64 length = 0;
    const char *error = resolve(ctx, im, name, path, &length);
    if (error) return error;
    if (!*path) return weak ? 0 : "missing dependency";
    for (unsigned i = 1; i < ctx->count; ++i) {
        struct image *lib = ctx->images + i;
        if (!equal(path, lib->path)) continue;
        if (!lib->ready) return "dependency cycle";
        *dep = lib;
        return 0;
    }
    if (ctx->count == 1 + max_libs) return "dependency limit";
    const struct helpers *sys = ctx->sys;
    int fd = sys->open(path, 0);
    if (fd < 0) return "cannot open dependency";
    struct image *lib = ctx->images + ctx->count++;
    struct file_stat info;
    if (sys->fstat(fd, &info) || info.size != length || info.size < header_bytes ||
        sys->fcntl(fd, 50, lib->path) || !equal(path, lib->path)) return "bad dependency metadata";
    lib->install_name = name;
    lib->parent = im;
    lib->base = map_library(sys, fd);
    if (sys->close(fd) || !lib->base) return "cannot map dependency";
    *dep = lib;
    return load(ctx, lib);
}

static const char *load(struct context *ctx, struct image *im) {
    const byte *cmd = im->base + 32;
    const u32 count = get32(im->base + 16);
    im->preferred = im->install_name ? 0 : (u64)im->base;
    im->reexports = 0;
    im->nseg = im->ndep = im->npaths = im->ready = 0;
    im->exports.data = im->chains.data = 0;
    im->entry = 0;
    // Read the complete runpath list before following any dependency,
    // independent of the order of the different kinds of load command.
    for (u32 i = 0; i < count; ++i, cmd += get32(cmd + 4)) {
        switch (get32(cmd)) {
        case segment64:
            if (im->nseg == max_segments) return "segment limit";
            im->segments[im->nseg++] = (const struct segment *)cmd;
            break;
        case main_command:
            im->entry = get64(cmd + 8);
            break;
        case id_dylib:
            if (!equal(im->install_name, (const char *)cmd + get32(cmd + 8)))
                return "wrong install name";
            break;
        case rpath:
            if (im->npaths == max_runpaths) return "rpath limit";
            im->runpaths[im->npaths++] = (const char *)cmd + get32(cmd + 8);
            break;
        case exports_trie:
        case chained_fixups: {
            // map_macho checked the file range in __LINKEDIT. Convert
            // it to its VM address, accounting for preceding zero-fill.
            if (!im->nseg) return "missing linkedit";
            const struct segment *link = im->segments[im->nseg - 1];
            const u64 offset = get32(cmd + 8) - link->fileoff;
            struct span *s = get32(cmd) == exports_trie ? &im->exports : &im->chains;
            s->size = get32(cmd + 12);
            if (!within(link->filesize, offset, s->size)) return "bad linkedit span";
            s->data = im->base + (link->vmaddr - im->preferred) + offset;
            break;
        }
        }
    }
    cmd = im->base + 32;
    for (u32 i = 0; i < count; ++i, cmd += get32(cmd + 4)) {
        const u32 op = get32(cmd);
        if (op == load_dylib || op == load_weak_dylib || op == reexport_dylib) {
            if (op == reexport_dylib) im->reexports |= 1u << im->ndep;
            const char *name = (const char *)cmd + get32(cmd + 8);
            const char *error = dependency(ctx, im, name, op == load_weak_dylib);
            if (error) return error;
        }
    }
    const char *error = bind_image(im);
    if (error) return error;
    im->ready = 1;
    ctx->order[ctx->bound++] = im;
    return 0;
}

// The ninth argument is on the guest stack. KernelArgs immediately
// precede argv. Return the real LC_MAIN function address in x0.
u64 prepare(u64 argc, const char **argv, const char **envp, const char **apple,
            const byte *mh, const byte *dyld, u64 slide, const struct helpers *sys, u64 *glue) {
    const u64 *ka = (const u64 *)argv - 2;
    if (argc != 1 || ka[0] != (u64)mh || ka[1] != argc || !argv[0] || argv[1] ||
        envp != argv + 2 || *envp || apple != envp + 1 || !apple[0] || apple[1] ||
        get32(mh + 12) != 2 || get32(dyld + 12) != 7 ||
        get64(dyld + 32 + 24) + slide != (u64)dyld || !sys || sys->version != 18 ||
        !glue || *glue) return 0;
    struct context ctx;
    ctx.sys = sys;
    ctx.dyld = dyld;
    ctx.count = 1;
    ctx.bound = 0;
    struct image *exe = ctx.images;
    exe->base = mh;
    exe->install_name = 0;
    exe->parent = 0;
    for (unsigned i = 0; ; ++i) {
        if (i == max_path) return 0;
        if (!(exe->path[i] = argv[0][i])) break;
    }
    const char *error = load(&ctx, exe);
    if (!error) error = initialize(&ctx, (int)argc, argv, envp, apple);
    if (error) {
        u64 n = 0;
        while (error[n]) ++n;
        sys->write(2, error, n);
        return 0;
    }
    return (u64)mh + exe->entry;
}
