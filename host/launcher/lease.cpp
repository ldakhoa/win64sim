// SPDX-License-Identifier: GPL-3.0-or-later
// One local fixture lease, tied to the client's stdin pipe. No listener,
// remote booking, or implicit selection of an existing device.
#include "lease.h"
#include "device.h"
#include "../simfb/ring.h"
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>

namespace launcher {
namespace {
using namespace std::chrono_literals;

uint64_t now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

const char stale[] = "stale fixture lease";

std::string record(const Device& d, const Path& slot, const std::string& generation,
                   uint64_t boot, uint64_t expiry) {
    return generation + " " + std::to_string(boot) + " " + std::to_string(expiry) + "\n" +
           d.path.string() + "\n" + directory_id(slot) + "\n" + directory_id(d.path) + "\n" +
           directory_id(d.path.parent_path()) + "\n" + directory_id(slot.parent_path()) + "\n";
}

std::string marker(const Path& slot) {
    const auto path = slot / "record";
    require(plain(slot, true) && plain(path), stale);
    const auto length = fs::file_size(path);
    require(length > 0 && length <= 8192, stale);
    std::ifstream stream(path, std::ios::binary);
    std::string contents(static_cast<size_t>(length), '\0');
    require(stream.read(contents.data(), contents.size()) && stream.peek() == EOF, stale);
    return contents;
}

void write_marker(const Path& path, const std::string& text) {
    require(!fs::exists(fs::symlink_status(path)), "reservation already exists");
    std::ofstream stream(path, std::ios::binary);
    stream << text;
    stream.close();
    require(bool(stream), "cannot record reservation");
}

void inspect(const Path& root, const Device& d) {
    const auto check = selected(root, d.path);
    require(check.leased && check.shell && check.name == d.name, stale);
}

bool absent(const Path& path) {
    return fs::symlink_status(path).type() == fs::file_type::not_found;
}
} // namespace

void check_lease(const Device& d, const Kit& kit, const std::string& id) {
    require(d.leased && d.shell, stale);
    const auto slot = d.path.parent_path().parent_path() / ("hold-" + d.name);
    const auto contents = marker(slot);
    std::istringstream fields(contents);
    std::string current;
    uint64_t boot, expiry;
    require((fields >> current >> boot >> expiry) && current == id && now() < expiry &&
            contents == record(d, slot, current, boot, expiry) && !Lock(slot / "active").held(), stale);
    const auto state = request(d, kit, Op::query);
    require(state.boot == boot && state.pid && state.home_pid && state.echo_pid && state.scale_pid &&
            now() < expiry, stale);
}

std::string lease(const Path& root, const Kit& kit, const std::string& name, const std::string& duration) {
    require(!name.empty() && name.size() <= 32 &&
            name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == name.npos,
            "invalid fixture slot");
    unsigned seconds = 0;
    const auto end = duration.data() + duration.size();
    const auto parsed = std::from_chars(duration.data(), end, seconds);
    require(parsed.ec == std::errc{} && parsed.ptr == end && seconds && seconds <= 3600,
            "lease duration must be 1 to 3600 seconds");
    require(connected(), "lease input closed");
    const auto phone = "lease-" + name;
    const auto slot = root / ("hold-" + phone);
    DirectoryPin base(root);
    std::unique_ptr<DirectoryPin> reservation, parent, device;
    std::unique_ptr<Lock> active;
    Resident server;
    Device d;
    State ready;
    uint64_t expiry = 0;
    std::string generation, receipt;
    {
        Lock gate(root / "registry.lock", true);
        require(base.id() == directory_id(root), stale);
        for (const auto& other : devices(root))
            require(other.id() != "device-a64-" + phone, "fixture slot occupied");
        // The directory itself is the durable reservation. Any uncertain
        // cleanup leaves it in place, including after a worker crash.
        require(fs::create_directory(slot), "fixture slot reserved");
        reservation = std::make_unique<DirectoryPin>(slot);
        write_marker(slot / "active", "1");
        active = std::make_unique<Lock>(slot / "active");
        require(active->held(), "cannot reserve fixture slot");
        d = create(root, phone, true, true);
        parent = std::make_unique<DirectoryPin>(d.path.parent_path());
        device = std::make_unique<DirectoryPin>(d.path);
        inspect(root, d);
        require(!d.active() && !installed(d, kit), "expected a fresh fixture");
        const auto start = request(d, kit, Op::boot, 0, 0, {}, &server);
        ready = fixture_ready(d, kit, start);
        generation = d.path.parent_path().filename().string() + "-" + std::to_string(ready.boot);
        expiry = now() + seconds * 1000;
        receipt = record(d, slot, generation, ready.boot, expiry);
        write_marker(slot / "record", receipt);
        require(marker(slot) == receipt, stale);
    }
    std::cout << R"({"schema":1,"event":"ready","platform":"fixture","iosFleet":false,"iosHome":false,)"
              << R"("generation":)" << json(generation) << R"(,"path":)" << json(d.path.string())
              << R"(,"name":)" << json(phone) << R"(,"id":)" << json(d.id())
              << R"(,"sequence":)" << ready.sequence << R"(,"seconds":)" << seconds << "}\n" << std::flush;
    while (std::cout && !server.cancelled && now() < expiry && connected())
        std::this_thread::sleep_for(25ms);
    const bool expired = now() >= expiry;
    // Wait for any command that already holds the gate. Re-check the
    // generation, file IDs and live boot before touching a device.
    Lock gate(root / "registry.lock", true);
    require(!server.cancelled && base.id() == directory_id(root) &&
            reservation->id() == directory_id(slot) && parent->id() == directory_id(d.path.parent_path()) &&
            device->id() == directory_id(d.path) && marker(slot) == receipt, stale);
    inspect(root, d);
    require(request(d, kit, Op::query).boot == ready.boot, stale);
    const auto off = request(d, kit, Op::stop);
    server.thread.join();
    require(!off.pid && !off.manager && !d.active(), "uncertain fixture stop");
    device.reset();
    parent.reset();
    try {
        inspect(root, d);
        require(record(d, slot, generation, ready.boot, expiry) == receipt, stale);
        erase(d, kit);
        require(absent(d.path) && absent(d.path.parent_path()), "device root still exists");
        for (const auto& other : devices(root)) require(other.id() != d.id(), "device still listed");
        require(marker(slot) == receipt && plain(slot / "active"), stale);
        active.reset();
        reservation.reset();
        require(fs::remove(slot / "record") && fs::remove(slot / "active") && fs::remove(slot),
                "reservation still exists");
    } catch (...) {
        throw std::runtime_error("fixture slot quarantined after incomplete deletion");
    }
    return std::string(R"({"schema":1,"event":"released","generation":)") + json(generation) +
           R"(,"reason":)" + json(expired ? "expired" : "disconnected") + "}";
}
} // namespace launcher
