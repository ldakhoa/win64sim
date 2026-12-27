// SPDX-License-Identifier: GPL-3.0-or-later
#include "layout.h"

static const char *after(const char *s, const char *prefix) {
    while (*prefix)
        if (*s++ != *prefix++) return 0;
    return s;
}

// 'end' points past a slash in a normalized guest path. A parent component
// may remove a directory below /app, but never the /app root itself.
static char *append(char *path, char *end, const char *part) {
    if (!*part) return 0;
    for (;;) {
        if (part[0] == '.' && part[1] == '.' && part[2] == '/') {
            if (end <= path + 5) return 0;
            --end;
            while (end[-1] != '/') --end;
            part += 3;
        } else if (part[0] == '.' && part[1] == '/') {
            part += 2;
        } else {
            if (!*part || *part == '/' || *part == '.') return 0;
            while (*part && *part != '/') {
                const char c = *part++;
                if (end == path + max_path - 1 ||
                    !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                      (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return 0;
                *end++ = c;
            }
            if (end[-1] == '.') return 0;
            if (!*part) {
                *end = 0;
                return end;
            }
            if (end == path + max_path - 1) return 0;
            *end++ = *part++;
        }
    }
}

static int expand(const struct context *ctx, const struct image *owner, const char *name,
                  const char *suffix, char path[max_path]) {
    const char *part = after(name, "@loader_path");
    if (!part) {
        part = after(name, "@executable_path");
        if (!part) return 0;
        owner = ctx->images;
    }
    // Resolve each LC_RPATH against the image that declared it.
    char *end = path;
    for (unsigned i = 0; owner->path[i]; ++i) {
        path[i] = owner->path[i];
        if (path[i] == '/') end = path + i + 1;
    }
    if (end < path + 5 || (*part && *part != '/')) return 0;
    if (!suffix) return *part && append(path, end, part + 1);
    if (*part) {
        end = append(path, end, part + 1);
        if (!end || end == path + max_path - 1) return 0;
        *end++ = '/';
    }
    return append(path, end, suffix) != 0;
}

// Only ENOENT advances the search. A bad image, a denied path or a failed
// probe is a load error even when the reference is weak.
static const char *probe(const struct helpers *sys, char *path, u64 *size) {
    struct file_stat info;
    if (sys->stat(path, &info)) {
        if (*sys->error() != 2) return "invalid dependency path";
        path[0] = 0;
        return 0;
    }
    if ((info.mode & 0170000) != 0100000 || !info.links) return "not a library file";
    *size = info.size;
    return 0;
}

const char *resolve(const struct context *ctx, const struct image *im, const char *name,
                    char path[max_path], u64 *size) {
    // Only exact virtual system names may take this path.
    if (equal(name, "/usr/lib/system/libsystem_kernel.dylib") ||
        equal(name, "/usr/lib/system/libsystem_platform.dylib") ||
        equal(name, "/usr/lib/system/libsystem_pthread.dylib")) {
        for (unsigned i = 0; ; ++i)
            if (!(path[i] = name[i])) break;
        return probe(ctx->sys, path, size);
    }
    const char *suffix = after(name, "@rpath/");
    if (!suffix) {
        if (!expand(ctx, im, name, 0, path)) return "unsupported install name";
        return probe(ctx->sys, path, size);
    }
    path[0] = 0;
    for (const struct image *owner = im; owner; owner = owner->parent) {
        for (unsigned i = 0; i < owner->npaths; ++i) {
            if (!expand(ctx, owner, owner->runpaths[i], suffix, path)) return "unsupported rpath";
            const char *error = probe(ctx->sys, path, size);
            if (error || *path) return error;
        }
    }
    return 0;
}
