// SPDX-License-Identifier: GPL-3.0-or-later
// SFBR v3 wire layout from x86Sim's host/simfb/simfb.c at 745e0d4.
// The guest paints directly into the selected BGRA plane. The supervisor
// finishes a present only after the guest goes back to its event wait.
#include "ring.h"
#include "../launcher/device.h"
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <sstream>

namespace launcher {
namespace {
constexpr uint32_t magic = 0x52424653; // SFBR, little endian
struct Slot {
    uint64_t sequence, time_ns;
    uint32_t width, height, stride, age_us;
};
struct Header {
    uint32_t signature, version, slots, bytes, width, height, stride, pad;
    uint64_t sequence;
    uint32_t latest, reserved;
    uint64_t want_ns, held;
    Slot meta[4];
    uint64_t submits, superseded, watchdog, copied, ready, wait_ns, wait_max, copy_ns, copy_max, pid;
};
static_assert(sizeof(Slot) == 32 && sizeof(Header) <= SFB_HEADER);
static_assert(offsetof(Header, sequence) == 32 && offsetof(Header, latest) == 40);
static_assert(offsetof(Header, want_ns) == 48 && offsetof(Header, meta) == 64);
static_assert(offsetof(Header, submits) == 192 && offsetof(Header, pid) == 264);
static_assert(std::atomic_ref<uint64_t>::is_always_lock_free);

uint64_t now_ns() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
}
template<typename T> T get(T& v) { return std::atomic_ref(v).load(std::memory_order_acquire); }
template<typename T> void put(T& v, T x) { std::atomic_ref(v).store(x, std::memory_order_release); }
void check(const Header& h) {
    require(h.signature == magic && h.version == 3 && h.slots == SFB_SLOTS && h.bytes == SFB_PLANE &&
            h.width == SFB_WIDTH && h.height == SFB_HEIGHT && h.stride == SFB_STRIDE, "invalid frame header");
}
template<size_t N> std::string string_field(const char (&bytes)[N]) {
    auto end = static_cast<const char*>(std::memchr(bytes, 0, N));
    require(end != nullptr, "invalid accessibility string");
    return json(std::string(bytes, end));
}
} // namespace

Ring::Ring(const Device& d) : map(d.path / "frame.ring", SFB_SIZE) {
    auto& h = *new (map.data()) Header{};
    h.signature = magic;
    h.version = 3;
    h.slots = SFB_SLOTS;
    h.bytes = SFB_PLANE;
    h.width = SFB_WIDTH;
    h.height = SFB_HEIGHT;
    h.stride = SFB_STRIDE;
    h.want_ns = now_ns() + 20000000000ULL;
}

Ring::~Ring() { put<uint64_t>(static_cast<Header*>(map.data())->sequence, 0); }

void Ring::begin(DisplayPage& p) {
    auto& h = *static_cast<Header*>(map.data());
    check(h);
    require(last != UINT32_MAX && get(h.sequence) == last && get(h.latest) < SFB_SLOTS, "invalid present");
    writable = (get(h.latest) + 1) % SFB_SLOTS;
    put<uint64_t>(h.meta[writable].sequence, 0);
    p.slot = writable;
    p.sequence = last + 1;
    p.presented = 0;
}

void Ring::publish(const DisplayPage& p, uint32_t pid) {
    auto& h = *static_cast<Header*>(map.data());
    require(p.slot == writable && p.presented == last + 1 && p.sequence == p.presented && pid,
            "missing guest frame");
    auto& s = h.meta[writable];
    s.width = SFB_WIDTH;
    s.height = SFB_HEIGHT;
    s.stride = SFB_STRIDE;
    s.time_ns = now_ns();
    h.pid = pid;
    h.ready = h.copied = h.submits = ++last;
    put<uint64_t>(s.sequence, last);
    put(h.latest, writable);
    put<uint64_t>(h.sequence, last);
}

namespace {
uint32_t current_slot(Header& h, const State& state) {
    check(h);
    require(state.pid && state.sequence, "frame unavailable");
    const auto seq = get(h.sequence);
    const auto i = get(h.latest);
    require(seq == state.sequence && i < SFB_SLOTS && h.pid == state.pid, "frame unavailable");
    auto& s = h.meta[i];
    require(get(s.sequence) == seq && s.time_ns && s.width == SFB_WIDTH &&
            s.height == SFB_HEIGHT && s.stride == SFB_STRIDE, "incomplete frame");
    return i;
}
} // namespace

bool frame_available(const Device& d, const State& state) {
    // Listing other devices must neither copy pixels nor request a new frame.
    try {
        Mapping map(d.path / "frame.ring", SFB_SIZE);
        current_slot(*static_cast<Header*>(map.data()), state);
        return true;
    } catch (const std::runtime_error&) {
        return false;
    }
}

Frame frame(const Device& d, const State& state) {
    require(state.pid && state.sequence && d.active(), "frame unavailable");
    Mapping map(d.path / "frame.ring", SFB_SIZE);
    auto& h = *static_cast<Header*>(map.data());
    const auto i = current_slot(h, state);
    put<uint64_t>(h.want_ns, now_ns() + 3000000000ULL);
    const auto seq = state.sequence;
    auto& s = h.meta[i];
    const auto* pixels = static_cast<const uint8_t*>(map.data()) + SFB_HEADER + i * SFB_PLANE;
    Frame result(pixels, pixels + SFB_HEIGHT * SFB_STRIDE);
    require(get(s.sequence) == seq && get(h.sequence) == seq, "frame changed during copy");
    return result;
}

std::string snapshot(const Device& d, const State& s) {
    require(s.pid && s.sequence && s.tree.count && s.tree.count <= SFB_AX_MAX, "accessibility unavailable");
    std::ostringstream out;
    out << R"({"schema":1,"platform":"fixture","phone":)" << json(d.name)
        << R"(,"rot":0,"screen":[)" << SFB_WIDTH << ',' << SFB_HEIGHT
        << R"(],"front":[)" << json(s.home ? home_id : bundle_id) << R"(],"sequence":)" << s.sequence << R"(,"elements":[)";
    for (unsigned i = 0; i < s.tree.count; ++i) {
        const auto& e = s.tree.items[i];
        require(e.width && e.height && e.width <= SFB_WIDTH && e.x <= SFB_WIDTH - e.width &&
                e.height <= SFB_HEIGHT && e.y <= SFB_HEIGHT - e.height, "invalid accessibility frame");
        if (i) out << ',';
        out << R"({"role":)" << string_field(e.role) << R"(,"label":)" << string_field(e.label)
            << R"(,"value":)" << string_field(e.value) << R"(,"id":)" << string_field(e.id)
            << R"(,"enabled":)" << (e.enabled ? "true" : "false")
            << R"(,"focused":)" << (e.focused ? "true" : "false")
            << R"(,"frame":[)" << e.x << ',' << e.y << ',' << e.width << ',' << e.height << "]}";
    }
    return out.str() + "]}";
}
} // namespace launcher
