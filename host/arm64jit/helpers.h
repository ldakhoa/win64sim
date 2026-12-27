// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <iterator>

namespace a64 {
enum Helper : uint32_t {
#define ENTRY(number, id, name) h_##id = number,
#define GAP(number, name)
#include "helpers.def"
#undef ENTRY
#undef GAP
};
struct Spec { uint32_t slot; const char* name; bool available; };
inline constexpr Spec helpers[]{
#define ENTRY(number, id, name) {number, name, true},
#define GAP(number, name) {number, name, false},
#include "helpers.def"
#undef ENTRY
#undef GAP
};
inline constexpr uint32_t helper_count = 67;
static_assert(std::size(helpers) == helper_count);
static_assert([] {
    for (uint32_t n = 0; n < helper_count; ++n)
        if (helpers[n].slot != n + 1) return false;
    return true;
}());
} // namespace a64
