// SPDX-License-Identifier: GPL-3.0-or-later
#include "layout.h"

// Keep all paths outside the prepare stack. The simulator's live array
// covers its libraries. The host task view also includes the executable.
struct library_list {
    struct image_info entries[max_libs];
    char paths[max_libs][max_path];
};

const char *record_images(const struct context *ctx) {
    const struct helpers *sys = ctx->sys;
    struct all_infos *info = sys->process_info();
    if (!info || info->version != 17 || info->count || info->array)
        return "unexpected live image info";
    struct library_list *list = (struct library_list *)sys->mmap(0, sizeof *list, 3, 0x1002, -1, 0);
    if ((u64)list == ~0ull) return "image list allocation failed";
    for (unsigned i = 1; i < ctx->count; ++i) {
        const struct image *im = &ctx->images[i];
        char *path = list->paths[i - 1];
        for (unsigned j = 0; ; ++j)
            if (!(path[j] = im->path[j])) break;
        list->entries[i - 1].header = im->base;
        list->entries[i - 1].path = path;
    }
    info->dyld = ctx->dyld;
    info->self = info;
    info->initial_count = ctx->count - 1;
    info->timestamp = sys->absolute_time();
    info->array = list->entries;
    info->count = ctx->count - 1;
    return 0;
}
