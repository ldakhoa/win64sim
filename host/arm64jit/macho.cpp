// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2025-2026 the x86Sim authors
// Modified 2026-12-26 for the independent Win64Sim fixture port.
// Thin ARM64 subset of map_macho in x86Sim's linux/arm64jit/host.cpp.
// Guest addresses never become native executable addresses.
#include "image.h"
#include "macho.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace a64 {
namespace {
constexpr u32 iOSSimulator = 7;

[[noreturn]] void invalid(const char* why) {
    throw std::runtime_error(why);
}

template<class T> T read_at(std::span<const u8> bytes, size_t offset) {
    if (!contains(0, bytes.size(), offset, sizeof(T))) invalid("truncated Mach-O");
    T record;
    std::memcpy(&record, bytes.data() + offset, sizeof(T));
    return record;
}

bool named(const char (&field)[16], const char* target) {
    return std::strncmp(field, target, sizeof(field)) == 0;
}

const char* name_of(std::span<const u8> cmd, u32 minimum) {
    const auto offset = read_at<u32>(cmd, 8);
    if (offset < minimum || offset >= cmd.size() || !cmd[offset] ||
        !std::memchr(cmd.data() + offset, 0, cmd.size() - offset))
        invalid("bad load command string");
    return reinterpret_cast<const char*>(cmd.data() + offset);
}

void section(Image& image, const segment_command_64& sg, const section_64& sec, size_t end) {
    if (std::strncmp(sec.segname, sg.segname, sizeof sec.segname) || sec.nreloc ||
        !contains(sg.vmaddr, sg.vmsize, sec.addr, sec.size)) invalid("bad Mach-O section");
    if ((sec.flags & 255) == 1) { // S_ZEROFILL
        if (!named(sg.segname, "__DATA")) invalid("bad zero-fill section");
        std::fill_n(image.bytes.data() + (sec.addr + image.slide - image.base), sec.size, u8{});
        return;
    }
    if (sec.offset < end || sec.addr - sg.vmaddr != sec.offset - sg.fileoff ||
        !contains(sg.fileoff, sg.filesize, sec.offset, sec.size)) invalid("bad section offset");
    const u32 type = sec.flags & 255;
    if (type == S_MOD_INIT_FUNC_POINTERS || type == S_INIT_FUNC_OFFSETS) {
        const bool pointers = type == S_MOD_INIT_FUNC_POINTERS;
        const u64 width = pointers ? 8 : 4;
        if ((pointers ? !(sg.initprot & VM_PROT_WRITE) : !named(sg.segname, "__TEXT")) ||
            !sec.size || sec.size % width || sec.addr % width)
            invalid("bad initializer section");
        image.has_initializers = true;
        return;
    }
    if (!named(sg.segname, "__TEXT")) return;
    const u64 addr = sec.addr + image.slide;
    if (named(sec.sectname, "__text")) {
        if (image.code || (addr & 3) || !sec.size || !(sec.flags & S_ATTR_PURE_INSTRUCTIONS))
            invalid("bad instruction section");
        image.code = addr;
        image.code_size = sec.size;
    } else if (named(sec.sectname, "__stubs")) {
        if (image.stubs || (addr & 3) || !sec.size || (sec.flags & 255) != 8 ||
            !(sec.flags & S_ATTR_PURE_INSTRUCTIONS) || sec.reserved2 != 12 || sec.size % 12)
            invalid("bad stub section");
        image.stubs = addr;
        image.stub_size = sec.size;
    }
}

struct Layout {
    Image& image;
    Kind kind;
    u64 preferred, limit = 0, file_end = 0, linkedit = 0, linksize = 0;
    bool data = false, constant = false;

    void segment(std::span<const u8> cmd, std::span<const u8> file, size_t end) {
        const auto sg = read_at<segment_command_64>(cmd, 0);
        if (sg.nsects > (cmd.size() - sizeof(sg)) / sizeof(section_64) ||
            !contains(0, file.size(), sg.fileoff, sg.filesize))
            invalid("bad Mach-O segment");
        if (named(sg.segname, "__PAGEZERO") && !sg.initprot && !sg.filesize &&
            !sg.nsects && kind == Kind::executable && !limit) return;
        // A zero-fill __DATA can push __LINKEDIT forward in memory
        // without consuming a single byte in the file.
        const u64 offset = sg.vmaddr - preferred;
        const bool text = named(sg.segname, "__TEXT");
        const bool ro = named(sg.segname, "__DATA_CONST");
        const bool rw = named(sg.segname, "__DATA");
        const bool link = named(sg.segname, "__LINKEDIT");
        if (linkedit || (!text && !ro && !rw && !link) || text != (limit == 0) ||
            (text && (offset || sg.fileoff || sg.filesize < std::max<size_t>(4096, end))) ||
            (link && (sg.nsects || !sg.filesize)) || (ro && constant) || (rw && data) ||
            offset < limit || offset % kPageSize || !contains(0, max_image, offset, sg.vmsize) ||
            sg.fileoff < file_end || sg.fileoff % kPageSize || (!sg.filesize && !rw) ||
            !sg.vmsize || sg.filesize > sg.vmsize ||
            sg.initprot != (text ? 5 : link ? 1 : 3))
            invalid("unsupported segment layout");
        if (link) {
            linkedit = sg.fileoff;
            linksize = sg.filesize;
        }
        data |= rw;
        constant |= ro;
        limit = offset + sg.vmsize;
        file_end = sg.fileoff + sg.filesize;
        image.bytes.resize(limit);
        std::copy_n(file.data() + sg.fileoff, sg.filesize, image.bytes.data() + offset);
        image.segments.push_back({offset, sg.vmsize, sg.fileoff, sg.filesize,
                                  static_cast<u32>(sg.initprot), ro, kind != Kind::library});
        u64 next = sg.vmaddr;
        for (u32 j = 0; j < sg.nsects; ++j) {
            const auto sec = read_at<section_64>(cmd, sizeof(sg) + j * sizeof(section_64));
            if (sec.addr < next) invalid("overlapping Mach-O sections");
            section(image, sg, sec, end);
            next = sec.addr + sec.size;
        }
    }
};
} // namespace

const u8* Image::readable(u64 a, size_t size) const {
    if (!contains(base, bytes.size(), a, size)) return nullptr;
    for (const auto& s : segments)
        if (s.mapped && contains(base + s.offset, s.size, a, size)) return bytes.data() + (a - base);
    return nullptr;
}

u8* Image::writable(u64 a, size_t size, bool binding) {
    if (!contains(base, bytes.size(), a, size)) return nullptr;
    for (const auto& s : segments)
        if (s.mapped && (s.protection & VM_PROT_WRITE) && (!s.constant || binding) &&
            contains(base + s.offset, s.size, a, size)) return bytes.data() + (a - base);
    return nullptr;
}

bool Image::executable(u64 a) const {
    return !(a & 3) && (contains(code, code_size, a, 4) || contains(stubs, stub_size, a, 4)) &&
           readable(a, 4);
}

Image map_macho(const std::filesystem::path& path, Kind kind, u64 base) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) invalid(kind == Kind::linker ? "cannot open dyld_sim" : "cannot open image");
    const auto size = file.tellg();
    if (size < 0 || static_cast<u64>(size) > max_image) invalid("invalid image size");
    std::vector<u8> input(static_cast<size_t>(size));
    if (!file.seekg(0).read(reinterpret_cast<char*>(input.data()), size)) invalid("cannot read image");
    return map_macho_bytes(input, kind, base);
}

Image map_macho_bytes(std::span<const u8> bytes, Kind kind, u64 base) {
    if (bytes.size() > max_image) invalid("invalid image size");
    const auto header = read_at<mach_header_64>(bytes, 0);
    if (header.magic != MH_MAGIC_64 || header.cputype != CPU_TYPE_ARM64)
        invalid("expected thin ARM64 Mach-O");
    if ((header.cpusubtype & 0xff) != 0) invalid("unsupported ARM64 subtype");
    if (kind == Kind::executable && header.filetype != MH_EXECUTE) invalid("expected MH_EXECUTE");
    if (kind == Kind::linker && header.filetype != MH_DYLINKER) invalid("expected MH_DYLINKER");
    if (kind == Kind::library && header.filetype != MH_DYLIB) invalid("expected MH_DYLIB");
    if (!contains(0, bytes.size(), sizeof(header), header.sizeofcmds))
        invalid("truncated load commands");

    Image image;
    Layout layout{image, kind, kind == Kind::library ? 0 : main_base};
    image.base = base;
    image.file_size = bytes.size();
    image.slide = base - layout.preferred;
    size_t pos = sizeof(header);
    const size_t end = pos + header.sizeofcmds;
    if (end > 4096) invalid("load commands exceed header window");
    bool version = false, main = false, thread = false, dyld = false, id = false;
    bool chains = false, trie = false, legacy = false;
    u64 entryoff = 0;
    for (u32 i = 0; i < header.ncmds; ++i) {
        const auto lc = read_at<load_command>(bytes.first(end), pos);
        if (lc.cmdsize < sizeof(lc) || lc.cmdsize % 8 || lc.cmdsize > end - pos)
            invalid("bad load command size");
        const auto data = bytes.subspan(pos, lc.cmdsize);
        pos += lc.cmdsize;
        switch (lc.cmd) {
        case LC_SEGMENT_64:
            layout.segment(data, bytes, end);
            break;
        case LC_MAIN:
            if (main) invalid("duplicate LC_MAIN");
            main = true;
            entryoff = read_at<entry_point_command>(data, 0).entryoff;
            break;
        case LC_UNIXTHREAD:
            if (thread || data.size() != 288 || read_at<u32>(data, 8) != 6 ||
                read_at<u32>(data, 12) != 68) invalid("expected ARM_THREAD_STATE64");
            thread = true;
            entryoff = read_at<u64>(data, 16 + 32 * 8) - layout.preferred;
            break;
        case LC_BUILD_VERSION:
            if (version || read_at<build_version_command>(data, 0).platform != iOSSimulator)
                invalid("expected iOS Simulator platform");
            version = true;
            break;
        case LC_ID_DYLINKER:
        case LC_LOAD_DYLINKER:
            if (dyld || kind == Kind::library || (lc.cmd == LC_ID_DYLINKER) != (kind == Kind::linker) ||
                std::strcmp(name_of(data, 12), "/usr/lib/dyld")) invalid("unsupported dyld name");
            dyld = true;
            break;
        case LC_ID_DYLIB:
            if (id || kind != Kind::library) invalid("unexpected dylib ID");
            name_of(data, 24);
            id = true;
            break;
        case LC_RPATH:
            name_of(data, 12);
            break;
        case LC_REEXPORT_DYLIB:
            if (kind != Kind::library) invalid("unexpected re-export");
            [[fallthrough]];
        case LC_LOAD_DYLIB:
        case LC_LOAD_WEAK_DYLIB:
            name_of(data, 24);
            image.dynamic = true;
            break;
        case LC_DYLD_CHAINED_FIXUPS:
        case LC_DYLD_EXPORTS_TRIE: {
            bool& present = lc.cmd == LC_DYLD_CHAINED_FIXUPS ? chains : trie;
            if (present || data.size() != 16 || !layout.linkedit ||
                !contains(layout.linkedit, layout.linksize, read_at<u32>(data, 8), read_at<u32>(data, 12)))
                invalid("bad linkedit range");
            present = true;
            break;
        }
        case LC_DYLD_INFO_ONLY:
            if (legacy || data.size() != 48 || read_at<u32>(data, 12) || read_at<u32>(data, 20) ||
                read_at<u32>(data, 28) || read_at<u32>(data, 36))
                invalid("dyld fixups required");
            legacy = true;
            break;
        case LC_SYMTAB: case LC_DYSYMTAB: case LC_UUID:
        case 0x26: // LC_FUNCTION_STARTS
        case 0x29: // LC_DATA_IN_CODE
            break;
        default:
            invalid("unsupported load command");
        }
    }
    if (pos != end || !image.code || !version || !layout.linkedit ||
        main != (kind == Kind::executable) || thread != (kind == Kind::linker) ||
        id != (kind == Kind::library)) invalid("incomplete Mach-O");
    if (kind != Kind::library) {
        if (!dyld) invalid("missing dyld name");
        if (entryoff >= layout.limit || entryoff % 4 ||
            !contains(image.code, image.code_size, image.base + entryoff, 4))
            invalid("entry outside __text");
        image.entry = image.base + entryoff;
    }
    // The linker may have local chained rebases. It must bootstrap
    // itself without dependencies, import stubs or initializers.
    if (kind == Kind::linker && (image.dynamic || image.has_initializers || image.stubs))
        invalid("expected self-contained dyld_sim");
    image.dynamic |= chains || image.has_initializers;
    if ((image.dynamic || kind == Kind::library) &&
        (!chains || !trie || legacy)) invalid("expected chained Mach-O");
    if (!image.dynamic && (layout.data || layout.constant || image.stubs))
        invalid("unsupported freestanding data");
    return image;
}
} // namespace a64
