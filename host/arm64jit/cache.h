// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "image.h"
#include <string>
#include <string_view>

namespace a64 {
// Fixed slots from x86Sim's arm64jit/a64.h. The fixture cache has its
// own magic and contains only independently linked, SDK-free dylibs.
constexpr u64 cache_base = 0x1c0000000, stub_base = 0x2fff00000, stub_size = 0x40000;

class FixtureCache {
    struct Entry {
        std::string path;
        Image image;
        u64 size;
    };
    std::vector<Entry> entries;

public:
    void load(const std::filesystem::path& root);
    u64 size(std::string_view path) const;
    Image take(std::string_view path);
};
} // namespace a64
