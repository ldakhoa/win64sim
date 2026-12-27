// SPDX-License-Identifier: GPL-3.0-or-later
#include "registry.h"
#include "../simfb/protocol.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <set>
#include <sstream>

namespace launcher {
namespace {
std::string read(const Path& path, size_t maximum) {
    require(plain(path), "expected an ordinary file");
    const auto length = fs::file_size(path);
    require(length && length <= maximum, "invalid file length");
    std::string bytes(length, '\0');
    std::ifstream f(path, std::ios::binary);
    require(bool(f.read(bytes.data(), static_cast<std::streamsize>(length))) && f.peek() == EOF,
            "could not read device file");
    return bytes;
}

void write_new(const Path& path, const std::string& bytes) {
    require(!fs::exists(fs::symlink_status(path)), "file already exists");
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    require(bool(out), "cannot write device file");
}

std::string device_id(std::string name) {
    require(!name.empty() && name.size() <= 48, "invalid device name");
    for (auto& c : name) {
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        require((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_',
                "use letters, digits, hyphens or underscores in the device name");
    }
    return "device-a64-" + name;
}

bool reserved(const Path& root, const std::string& id) {
    // Device IDs already contain a validated lower-case name.
    const auto name = id.substr(sizeof("device-a64-") - 1);
    return fs::exists(fs::symlink_status(root / ("hold-" + name)));
}

std::string record(const Device& d) {
    return d.name + "\n" + d.path.string() + "\n" + directory_id(d.path) + "\n" +
           directory_id(d.path.parent_path()) + "\n" + (d.leased ? "FixtureLease\n" : d.shell ? "FixturePhone\n" : "");
}

bool owned(const Path& folder) {
    const auto s = folder.filename().string();
    return s.size() == 20 && s.starts_with("w64-") &&
           s.find_first_not_of("0123456789abcdef", 4) == std::string::npos;
}

void exact_contents(const Path& directory, std::set<std::string> names) {
    require(plain(directory, true), "expected a plain directory");
    for (const auto& entry : fs::directory_iterator(directory))
        require(names.erase(entry.path().filename().string()) == 1, "unexpected file, preserving directory");
    require(names.empty(), "incomplete directory");
}

unsigned version(const Path& app, const Kit& kit) {
    require(app.extension() == ".app", "expected .app directory");
    exact_contents(app, {"Info.plist", "Counter"});
    const auto plist = read(app / "Info.plist", 4096);
    const auto image = read(app / "Counter", 4 * 1024 * 1024);
    // This intentionally admits only the two known bundle pairs. Never
    // resolve an executable path supplied by an arbitrary plist.
    for (unsigned v : {1u, 2u}) {
        auto ref = kit.guests / "Bundles" / std::to_string(v) / "Counter.app";
        if (plist == read(ref / "Info.plist", 4096) && image == read(ref / "Counter", 4 * 1024 * 1024))
            return v;
    }
    throw std::runtime_error("unsupported fixture bundle");
}

void remove_bundle(const Path& app) {
    for (auto file : {"Counter", "Info.plist"}) require(fs::remove(app / file), "cannot remove app file");
    require(fs::remove(app), "cannot remove bundle");
}
} // namespace

uint64_t random_id() {
    std::random_device rng;
    return (static_cast<uint64_t>(rng()) << 32) | rng();
}

std::string json(const std::string& text) {
    std::string out = "\"";
    for (unsigned char c : text) {
        require(c >= 32, "invalid character");
        if (c == '"' || c == '\\') out += '\\';
        out += static_cast<char>(c);
    }
    return out + "\"";
}

Kit::Kit(const char* argv0) : exe(executable(argv0)) {
    host = exe.parent_path() / ("arm64host" + exe.extension().string());
    const char* source = std::getenv("WIN64SIM_GUESTS");
    guests = source ? Path(source) : exe.parent_path() / "guests";
    require(guests.is_absolute() && plain(guests, true) && plain(host),
            "set WIN64SIM_GUESTS to the absolute fixture directory beside a trusted host");
    guests = fs::canonical(guests);
}

Path registry() {
    const char* home = std::getenv("WIN64SIM_HOME");
    require(home && Path(home).is_absolute() && plain(home, true),
            "set WIN64SIM_HOME to an existing absolute private directory");
    const auto path = fs::canonical(home) / ".win64sim";
    fs::create_directory(path);
    require(plain(path, true), "invalid registry");
    const auto lock = path / "registry.lock";
    if (!fs::exists(fs::symlink_status(lock))) std::ofstream(lock, std::ios::app).close();
    require(plain(lock), "invalid registry lock");
    return path;
}

Device selected(const Path& root, const Path& path) {
    const auto parent = path.parent_path();
    require(path.is_absolute() && parent.parent_path() == root && owned(parent) &&
            plain(parent, true) && plain(path, true) && fs::canonical(path) == path, "stale device path");
    const auto identity = read(path / "identity", 8192);
    const bool leased = identity.ends_with("\nFixtureLease\n");
    Device d{path, identity.substr(0, identity.find('\n')), leased || identity.ends_with("\nFixturePhone\n"), leased};
    require(device_id(d.name) == d.id() && record(d) == identity &&
            (leased || !reserved(root, d.id())), "stale device identity");
    for (auto f : {"run.lock", "control", "service.page", "frame.ring", "view.lock"}) require(plain(path / f), "invalid device file");
    return d;
}

std::vector<Device> devices(const Path& root) {
    std::vector<Device> result;
    for (const auto& entry : fs::directory_iterator(root)) {
        if (!owned(entry.path())) continue;
        require(plain(entry.path(), true), "invalid generation directory");
        for (const auto& dev : fs::directory_iterator(entry.path()))
            result.push_back(selected(root, dev.path()));
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.id() < b.id(); });
    return result;
}

Device create(const Path& root, const std::string& name, bool shell, bool leased) {
    const auto id = device_id(name);
    require(!leased || id.starts_with("device-a64-lease-"), "invalid lease name");
    require(leased || !reserved(root, id), "reserved lease name");
    for (const auto& d : devices(root)) require(d.id() != id, "device already exists");
    std::ostringstream token;
    token << "w64-" << std::hex;
    token.width(16);
    token.fill('0');
    token << random_id();
    const auto parent = root / token.str();
    const Device d{parent / id, name, shell, leased};
    require(fs::create_directory(parent) && fs::create_directory(d.path), "cannot reserve device");
    write_new(d.path / "control", std::string(control_bytes, 0));
    write_new(d.path / "service.page", std::string(16384, 0));
    write_new(d.path / "run.lock", "0");
    write_new(d.path / "view.lock", std::string(128, 0));
    write_new(d.path / "frame.ring", std::string(SFB_SIZE, 0));
    write_new(d.path / "identity", record(d));
    return d;
}

bool valid_title(const std::string& text) {
    return text.size() <= SFB_TEXT &&
           text.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 ") ==
               std::string::npos;
}

static void validate(const CounterDocument& doc) {
    const auto n = strnlen(doc.title, sizeof doc.title);
    require(doc.count < 10000 && n <= SFB_TEXT && valid_title(std::string(doc.title, n)) &&
            std::all_of(doc.title + n, doc.title + sizeof doc.title, [](char c) { return c == 0; }),
            "invalid Counter data");
}

CounterDocument read_document(const Device& d) {
    static_assert(sizeof(CounterDocument) == 20);
    const auto bytes = read(d.data(), sizeof(CounterDocument));
    require(bytes.size() == sizeof(CounterDocument), "invalid Counter data");
    CounterDocument doc{};
    std::memcpy(&doc, bytes.data(), sizeof doc);
    validate(doc);
    return doc;
}

void save_document(const Device& d, const CounterDocument& doc) {
    validate(doc);
    Mapping file(d.data(), sizeof doc);
    std::memcpy(file.data(), &doc, sizeof doc);
}

unsigned installed(const Device& d, const Kit& kit) {
    return fs::exists(fs::symlink_status(d.app())) ? version(d.app(), kit) : 0;
}

void install(const Device& d, const Kit& kit, const Path& source) {
    require(!installed(d, kit), "uninstall the existing app first");
    const auto expected = version(source, kit);
    const auto temporary = d.path / "Installing.app";
    require(!fs::exists(fs::symlink_status(d.data())), "unexpected Counter data");
    require(fs::create_directory(temporary), "unfinished install");
    bool created = false;
    try {
        for (auto name : {"Counter", "Info.plist"}) fs::copy_file(source / name, temporary / name);
        require(version(temporary, kit) == expected, "bundle changed during copy");
        if (d.shell) {
            write_new(d.data(), std::string(sizeof(CounterDocument), 0));
            created = true;
        }
        fs::rename(temporary, d.app());
    } catch (...) {
        if (created) fs::remove(d.data());
        for (auto name : {"Counter", "Info.plist"}) fs::remove(temporary / name);
        fs::remove(temporary);
        throw;
    }
}

void uninstall(const Device& d, const Kit& kit) {
    require(installed(d, kit) != 0, "app not installed");
    if (d.shell) {
        read_document(d);
        require(fs::remove(d.data()), "cannot remove Counter data");
    }
    remove_bundle(d.app());
}

void erase(const Device& d, const Kit& kit) {
    require(!d.active(), "stop the device before deleting");
    require(Lock(d.path / "view.lock").held(), "close the viewer before deleting");
    exact_contents(d.path.parent_path(), {d.id()});
    std::set<std::string> files{"identity", "run.lock", "control", "service.page", "frame.ring", "view.lock"};
    const bool app = installed(d, kit) != 0;
    if (app) files.insert("Counter.app");
    if (app && d.shell) files.insert("Counter.data");
    exact_contents(d.path, files);
    if (app) uninstall(d, kit);
    for (auto f : {"control", "service.page", "frame.ring", "view.lock", "run.lock", "identity"})
        require(fs::remove(d.path / f), "cannot delete device file");
    require(fs::remove(d.path) && fs::remove(d.path.parent_path()), "cannot delete device directory");
}
} // namespace launcher
