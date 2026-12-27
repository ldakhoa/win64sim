// SPDX-License-Identifier: GPL-3.0-or-later
#include "device.h"
#include "lease.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include "../arm64jit/helpers.h"
#include "../simfb/ring.h"
#include <charconv>
#include <cmath>
#include <iostream>
#include <sstream>

namespace launcher {
namespace {
using Args = std::vector<std::string>;

std::string capabilities() {
    std::ostringstream out;
    out << R"({"schema":1,"platform":"fixture","arch":"arm64","abi":18,)"
        << R"("iosRuntime":false,"iosHome":false,"uikit":false,"iosFleet":false,)"
        << R"("cache":"Win64SimCache001","fixtures":["full","gap"],"helpers":[)";
    unsigned present = 0;
    for (const auto& entry : a64::helpers) {
        if (entry.slot > 1) out << ',';
        out << R"({"slot":)" << entry.slot << R"(,"name":)" << json(entry.name)
            << R"(,"available":)" << (entry.available ? "true" : "false") << '}';
        present += entry.available;
    }
    out << R"(],"available":)" << present << '}';
    return out.str();
}

std::string inventory(const Path& root, const Kit& kit) {
    std::ostringstream out;
    out << R"({"schema":1,"limits":null,"phones":[)";
    bool first = true;
    for (const auto& d : devices(root)) {
        const bool active = d.active();
        if (!first) out << ',';
        first = false;
        out << R"({"id":)" << json(d.id()) << R"(,"name":)" << json(d.name)
            << R"(,"path":)" << json(d.path.string())
            << R"(,"kind":"fixture","model":)" << json(d.shell ? "FixturePhone" : "Counter")
            << R"(,"os":"Win64Sim fixture","state":)"
            << json(active ? "running" : "off") << R"(,"hung":false,"paused":false,"responsive":)"
            << (active ? "true" : "false");
        if (active) {
            const auto state = request(d, kit, Op::query);
            const char* input = !state.pid ? "none: no foreground guest" :
                                frame_available(d, state) ? "ready" : "down: frame unavailable";
            out << R"(,"input":)" << json(input);
        }
        out << R"(,"home":false,"iosHome":false})";
    }
    return out.str() + "]}";
}

std::string apps(const Device& d, const Kit& kit) {
    const auto v = installed(d, kit);
    std::ostringstream out;
    out << R"({"schema":1,"phone":)" << json(d.name) << R"(,"apps":{)";
    if (d.shell) {
        out << json(home_id) << R"(:{"CFBundleDisplayName":"Home","CFBundleName":"Home",)"
            << R"("CFBundleShortVersionString":"1","CFBundleVersion":"1","ApplicationType":"System"})";
        if (v) out << ',';
    }
    if (v) {
        out << json(bundle_id) << R"(:{"CFBundleDisplayName":"Counter","CFBundleName":"Counter",)"
            << R"("CFBundleShortVersionString":")" << v << R"(","CFBundleVersion":")" << v
            << R"(","ApplicationType":"User"})";
    }
    return out.str() + "}}";
}

std::string report(const Device& d, const State& s) {
    std::ostringstream out;
    out << R"({"schema":1,"phone":)" << json(d.name) << R"(,"platform":"fixture","iosHome":false,)"
        << R"("boot":")" << s.boot << R"(","manager":)" << s.manager << R"(,"pid":)" << s.pid
        << R"(,"fixtureHome":)" << (s.home ? "true" : "false")
        << R"(,"homePid":)" << s.home_pid << R"(,"services":[)" << s.echo_pid << ',' << s.scale_pid << ']'
        << R"(,"challenge":)" << s.challenge
        << R"(,"version":)" << s.version << R"(,"proof":)" << s.proof
        << R"(,"sequence":)" << s.sequence << R"(,"requests":)" << s.requests << R"(,"cleanExits":)" << s.clean_exits << '}';
    return out.str();
}

uint32_t coordinate(std::string_view field, uint32_t limit) {
    double v = -1;
    const auto end = field.data() + field.size();
    auto r = std::from_chars(field.data(), end, v, std::chars_format::fixed);
    require(r.ec == std::errc{} && r.ptr == end && std::isfinite(v) && v >= 0 && v < limit, "invalid point");
    return static_cast<uint32_t>(v);
}

std::string phone(const Device& d, const Kit& kit, const Args& args) {
    if (args == Args{"start"}) return report(d, request(d, kit, Op::boot));
    if (args == Args{"stop"}) return report(d, request(d, kit, Op::stop));
    if (args == Args{"listapps", "--json"}) return apps(d, kit);
    if (args.size() >= 2 && args[0] == "wait" && args[1] == "home")
        throw std::runtime_error("iOS home unavailable on a fixture device");
    const auto state = request(d, kit, Op::query);
    if (args == Args{"status", "--json"}) return report(d, state);
    if (args == Args{"wait", "fixture"}) return report(d, fixture_ready(d, kit, state));
    if (args == Args{"snapshot", "--json"}) {
        frame(d, state);
        return snapshot(d, state);
    }
    if (args == Args{"view", "status", "--json"}) return reader(d, state);
    if (args.size() == 2 && args[0] == "screenshot") {
        screenshot(args[1], frame(d, state));
        return report(d, state);
    }
    if ((args.size() == 2 || (args.size() == 4 && args[2] == "--after" && args[3] == "none")) &&
        args[0] == "tap") {
        require(state.pid, "input unavailable");
        const std::string_view point(args[1]);
        const auto comma = point.find(',');
        require(comma != point.npos, "invalid point");
        const auto x = coordinate(point.substr(0, comma), SFB_WIDTH);
        const auto y = coordinate(point.substr(comma + 1), SFB_HEIGHT);
        return report(d, request(d, kit, Op::tap, x, y));
    }
    if ((args.size() == 2 || (args.size() == 4 && args[2] == "--after" && args[3] == "none")) &&
        args[0] == "type") {
        require(d.shell && !state.home && can_type(state.tree, args[1]), "text input unavailable");
        return report(d, request(d, kit, Op::type, 0, 0, args[1]));
    }
    if (args.size() == 2 && args[0] == "install") {
        install(d, kit, args[1]);
        return apps(d, kit);
    }
    if (args == Args{"uninstall", bundle_id}) {
        require(!state.pid || state.home, "terminate the app first");
        uninstall(d, kit);
        return apps(d, kit);
    }
    if (args == Args{"terminate", bundle_id}) {
        require(state.pid && !state.home, "app is not running");
        return report(d, request(d, kit, Op::terminate));
    }
    if (args == Args{"launch", bundle_id} || args == Args{"launch", "--terminate-running-process", bundle_id}) {
        require(installed(d, kit), "app not installed");
        if (d.shell) read_document(d);
        if (state.pid && !state.home) {
            require(args.size() == 3, "app already running");
            request(d, kit, Op::terminate);
        }
        return report(d, request(d, kit, Op::launch));
    }
    throw std::runtime_error("unsupported phone command or bundle");
}

std::string run(const Kit& kit, const Args& args) {
    if (!args.empty() && args[0] == "runtime")
        throw std::runtime_error("only runtime inspect --json is available, iOS runtime disabled");
    const Path root = registry();
    if (!args.empty() && args[0] == "lease") {
        require(args.size() == 4 && args[1] == "fixture", "expected lease fixture SLOT SECONDS");
        return lease(root, kit, args[2], args[3]);
    }
    if (args.size() == 3 && args[0] == "--serve") {
        background_streams();
        const auto d = selected(root, args[1]);
        require(!d.leased, "lease owns this device");
        serve(d, kit, args[2]);
        return {};
    }
    if ((args.size() == 3 || (args.size() == 4 && args[3] == "--hidden")) &&
        args[0] == "--phone" && args[2] == "view") {
        const auto d = selected(root, args[1]);
        require(!d.leased, "lease owns this device");
        view(d, kit, args.size() == 4);
        return {};
    }
    if (args.size() == 6 && args[0] == "--lease" && args[2] == "--phone" &&
        args[4] == "screenshot" && args[5] == "-") {
        Frame pixels;
        {
            Lock gate(root / "registry.lock", true);
            const auto d = selected(root, args[3]);
            check_lease(d, kit, args[1]);
            pixels = frame(d, request(d, kit, Op::query));
        }
        // A client that stops reading must never stall another lease
        // or hold the registry gate past this booking's expiry.
        const auto bytes = encode_png(pixels);
#ifdef _WIN32
        require(_setmode(_fileno(stdout), _O_BINARY) != -1, "cannot select binary stdout");
#endif
        std::cout.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        require(bool(std::cout), "cannot write frame");
        return {};
    }
    Lock serialize(root / "registry.lock", true);
    if (args.size() >= 5 && args[0] == "--lease" && args[2] == "--phone") {
        const auto d = selected(root, args[3]);
        check_lease(d, kit, args[1]);
        Args command(args.begin() + 4, args.end());
        require(command.front() != "start" && command.front() != "stop" && command.front() != "view",
                "lease controls device lifetime");
        require(command.front() != "screenshot", "leased captures require stdout");
        if (command.front() == "install") {
            require(command.size() == 2 && (command[1] == "1" || command[1] == "2"),
                    "lease requires fixture version 1 or 2");
            command[1] = (kit.guests / "Bundles" / command[1] / "Counter.app").string();
        }
        return phone(d, kit, command);
    }
    if (args == Args{"device", "list", "--json"}) return inventory(root, kit);
    if (args.size() >= 3 && args[0] == "device" && args[1] == "create") {
        size_t i = 2;
        bool shell = false;
        if (args[i] == "--model") {
            require(args.size() >= 5 && (args[3] == "Counter" || args[3] == "FixturePhone"),
                    "expected --model Counter or FixturePhone");
            shell = args[3] == "FixturePhone";
            i += 2;
        }
        if (args[i] == "--os") {
            require(args.size() >= i + 3 && args[i + 1] == "fixture", "only --os fixture is available");
            i += 2;
        }
        require(i + 1 == args.size() && !args[i].starts_with('-'), "expected one device name");
        return create(root, args[i], shell).path.string();
    }
    if ((args.size() == 3 || (args.size() == 4 && args.back() == "--stop")) &&
        args[0] == "device" && args[1] == "delete") {
        const auto d = selected(root, args[2]);
        require(!d.leased, "lease owns this device");
        if (args.size() == 4 && d.active()) request(d, kit, Op::stop);
        erase(d, kit);
        return {};
    }
    if (args.size() >= 3 && args[0] == "--phone") {
        const auto d = selected(root, args[1]);
        require(!d.leased, "lease owns this device");
        return phone(d, kit, Args(args.begin() + 2, args.end()));
    }
    throw std::runtime_error("expected device create|list|delete or --phone ABSOLUTE_PATH COMMAND");
}
} // namespace
} // namespace launcher

int main(int argc, char** argv) {
    try {
        const launcher::Args args(argv + 1, argv + argc);
        const auto output = args == launcher::Args{"runtime", "inspect", "--json"} ?
            launcher::capabilities() : launcher::run(launcher::Kit(argv[0]), args);
        if (!output.empty()) std::cout << output << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "win64sim: " << e.what() << '\n';
        return 74;
    }
}
