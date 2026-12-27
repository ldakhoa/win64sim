// SPDX-License-Identifier: GPL-3.0-or-later
// ARM64-only startup. The host sees notifications, never an initializer
// list or a native callable pointer.
#include "layout.h"

struct program_vars {
    const byte *header;
    int *argc;
    const char ***argv, ***envp, **name;
};
typedef void (*initializer)(int, const char **, const char **, const char **,
                            const struct program_vars *);

struct section {
    char name[16], segment[16];
    u64 address, size;
    u32 offset, align, reloff, nreloc, flags, reserved[3];
};
_Static_assert(sizeof(struct section) == 80, "section_64");

enum { mod_init_pointers = 9, init_offsets = 0x16, max_initializers = 32 };
struct pending {
    initializer list[max_initializers];
    unsigned count;
};

static const char *collect(const struct image *im, struct pending *pending) {
    u64 code = 0, size = 0;
    for (unsigned i = 0; i < im->nseg; ++i) {
        const struct segment *sg = im->segments[i];
        const struct section *s = (const struct section *)(sg + 1);
        for (unsigned j = 0; j < sg->sections; ++j, ++s) {
            if ((sg->initprot & 4) && equal(s->name, "__text")) {
                code = (u64)im->base + (s->address - im->preferred);
                size = s->size;
            }
        }
    }
    for (unsigned i = 0; i < im->nseg; ++i) {
        const struct segment *sg = im->segments[i];
        const struct section *s = (const struct section *)(sg + 1);
        for (unsigned j = 0; j < sg->sections; ++j, ++s) {
            const u32 type = s->flags & 255;
            if (type != mod_init_pointers && type != init_offsets) continue;
            const unsigned width = type == mod_init_pointers ? 8 : 4;
            const byte *p = im->base + (s->address - im->preferred);
            for (u64 at = 0; at < s->size; at += width) {
                if (pending->count == max_initializers) return "initializer limit";
                const u64 target = width == 8 ? get64(p + at) : (u64)im->base + get32(p + at);
                if ((target & 3) || !within(size, target - code, 4)) return "bad initializer target";
                pending->list[pending->count++] = (initializer)target;
            }
        }
    }
    return 0;
}

const char *initialize(struct context *ctx, int argc, const char **argv, const char **envp,
                       const char **apple) {
    if (ctx->bound != ctx->count) return "incomplete image list";
    const byte *headers[1 + max_libs];
    const char *paths[1 + max_libs];
    struct pending pending;
    pending.count = 0;
    // Validate the entire graph before running any user code. Publication
    // follows load order, execution follows dependency-first bind order.
    for (unsigned i = 0; i < ctx->count; ++i) {
        headers[i] = ctx->images[i].base;
        paths[i] = ctx->images[i].path;
        const char *error = collect(ctx->order[i], &pending);
        if (error) return error;
    }
    const char *name = argv[0];
    for (const char *p = name; *p; ++p)
        if (*p == '/') name = p + 1;
    const struct program_vars vars = {headers[0], &argc, &argv, &envp, &name};
    const char *error = record_images(ctx);
    if (error) return error;
    ctx->sys->notify_images(0, ctx->count, headers, paths);
    ctx->sys->notify_before_initializers();
    for (unsigned i = 0; i < pending.count; ++i)
        pending.list[i](argc, argv, envp, apple, &vars);
    ctx->sys->notify_main();
    return 0;
}
