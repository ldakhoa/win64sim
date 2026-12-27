// SPDX-License-Identifier: GPL-3.0-or-later
// Guest-only dyld subset. No symbol names or resolved addresses come from
// the native host. See mach-o/fixup-chains.h for the on-disk layouts.
#include "layout.h"

static int mapped(const struct image *im, u64 offset) {
    for (unsigned i = 0; i < im->nseg; ++i) {
        const struct segment *s = im->segments[i];
        if (s->initprot && offset - (s->vmaddr - im->preferred) < s->vmsize) return 1;
    }
    return 0;
}

// All file, trie and VM offsets in this fixture fit in 32 bits.
static int uleb(const byte **p, const byte *end, u32 *value) {
    *value = 0;
    for (unsigned shift = 0; shift <= 28 && *p < end; shift += 7) {
        byte b = *(*p)++;
        if (shift == 28 && b > 15) return 0;
        *value |= (u32)(b & 127) << shift;
        if (!(b & 128)) return 1;
    }
    return 0;
}

// Follow one spelling through the compressed export trie. A terminal
// node may itself have children, e.g. _step and _step_count.
// Return failure for a malformed traversal. A well-formed miss instead
// succeeds with a null target, which only a weak import may use.
static int exported(const struct image *im, const byte *symbol, u64 *target, unsigned hops) {
    if (hops >= max_libs) return 0;
    const byte *original = symbol;
    const struct span trie = im->exports;
    if (!trie.data) return 0;
    if (!trie.size) return 1;
    const byte *end = trie.data + trie.size;
    u32 node = 0;
    for (unsigned depth = 0; depth < 128; ++depth) {
        const byte *p = trie.data + node;
        u32 size;
        if (!uleb(&p, end, &size) || size > end - p) return 0;
        if (!*symbol) {
            if (!size) return p < end;
            u32 flags, offset;
            const byte *limit = p + size;
            if (!uleb(&p, limit, &flags) || !uleb(&p, limit, &offset)) return 0;
            if (flags == 8) { // EXPORT_SYMBOL_FLAGS_REEXPORT
                // A null import name means use the original spelling.
                if (!offset || offset > im->ndep || !(im->reexports & (1u << (offset - 1))) ||
                    !im->deps[offset - 1] || p == limit || limit - p > 128 || limit[-1]) return 0;
                for (const byte *q = p; q + 1 < limit; ++q) if (!*q) return 0;
                return exported(im->deps[offset - 1], *p ? p : original, target, hops + 1);
            }
            if (flags || p != limit || !mapped(im, offset)) return 0;
            *target = (u64)im->base + offset;
            return 1;
        }
        p += size;
        if (p == end) return 0;
        unsigned children = *p++;
        unsigned matched = 0;
        while (children--) {
            if (p == end || !*p) return 0;
            const byte *name = symbol;
            int match = 1;
            while (p < end && *p) {
                if (match && *name == *p) ++name;
                else match = 0;
                ++p;
            }
            if (p == end) return 0;
            ++p;
            u32 child;
            if (!uleb(&p, end, &child) || child >= trie.size) return 0;
            if (match) {
                node = child;
                symbol = name;
                matched = 1;
                break;
            }
        }
        if (!matched) return 1;
    }
    return 0;
}

static const char *resolve_bind(const struct image *im, u32 index, u64 *target) {
    const byte *table = im->chains.data;
    if (index >= get32(table + 16)) return "bad import index";
    const u32 item = get32(table + get32(table + 8) + 4 * index);
    const u32 ordinal = item & 0xff;
    if (!ordinal || ordinal > im->ndep) return "bad library ordinal";
    const u32 names = get32(table + 12);
    const u32 offset = item >> 9;
    if (offset >= im->chains.size - names) return "bad symbol offset";
    const byte *name = table + names + offset;
    const byte *end = table + im->chains.size;
    unsigned n = 0;
    while (name + n < end && n < 128 && name[n]) ++n;
    if (!n || name + n == end || n == 128) return "bad symbol name";
    const struct image *lib = im->deps[ordinal - 1];
    *target = 0;
    if (lib && !exported(lib, name, target, 0)) return "unresolved import";
    return (*target || (item & 0x100)) ? 0 : "unresolved import";
}

static const char *fix_page(const struct image *im, const struct segment *seg,
                            u32 page, u32 size, u32 offset, u32 format) {
    for (;;) {
        const u64 location = (u64)page * size + offset;
        if ((offset & 7) || !within(size, offset, 8) || !within(seg->filesize, location, 8))
            return "bad fixup location";
        byte *slot = (byte *)im->base + (seg->vmaddr - im->preferred) + location;
        const u64 pointer = get64(slot);
        u64 target;
        if (pointer >> 63) {
            if ((pointer >> 24) & 0x7ffffff) return "unsupported bind addend";
            const char *error = resolve_bind(im, pointer & 0xffffff, &target);
            if (error) return error;
        } else {
            if ((pointer >> 36) & 0x7fff) return "unsupported tagged rebase";
            const u64 vm = pointer & 0xfffffffffull;
            const u64 relative = format == 2 ? vm - im->preferred : vm;
            if (!mapped(im, relative)) return "bad rebase target";
            target = (u64)im->base + relative;
        }
        __builtin_memcpy(slot, &target, sizeof target);
        const u32 next = (pointer >> 51) & 0xfff;
        if (!next) return 0;
        offset += 4 * next;
    }
}

const char *bind_image(struct image *im) {
    const struct span chains = im->chains;
    if (!chains.data || chains.size < 28 || get32(chains.data) ||
        get32(chains.data + 20) != 1 || get32(chains.data + 24))
        return "unsupported chained fixups";
    const u32 start = get32(chains.data + 4);
    const u32 imports = get32(chains.data + 8);
    const u32 names = get32(chains.data + 12);
    if (start < 28 || imports > names || names > chains.size ||
        !within(names, imports, 4ull * get32(chains.data + 16)) ||
        !within(imports, start, 4 + 4 * im->nseg)) return "bad fixup tables";
    const byte *starts = chains.data + start;
    if (get32(starts) != im->nseg) return "bad segment count";
    for (u32 i = 0; i < im->nseg; ++i) {
        const u32 pos = get32(starts + 4 + 4 * i);
        if (!pos) continue;
        const struct segment *seg = im->segments[i];
        if (!(seg->initprot & 2) || pos < 4 + 4 * im->nseg ||
            !within(imports - start, pos, 22)) return "bad fixup segment";
        const byte *info = starts + pos;
        const u32 bytes = get32(info);
        const u32 size = get16(info + 4);
        const u32 format = get16(info + 6);
        const u32 pages = get16(info + 20);
        if (!within(imports - start, pos, bytes) || bytes < 22 + 2 * pages ||
            (size != 16384 && size != 4096) || (format != 2 && format != 6) ||
            get64(info + 8) != seg->vmaddr - im->preferred || get32(info + 16) ||
            pages > (seg->vmsize + size - 1) / size) return "bad chain starts";
        for (u32 p = 0; p < pages; ++p) {
            const unsigned at = get16(info + 22 + 2 * p);
            if (at == 0xffff) continue;
            const char *error = fix_page(im, seg, p, size, at, format);
            if (error) return error;
        }
    }
    return 0;
}
