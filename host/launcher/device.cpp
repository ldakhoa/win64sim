// SPDX-License-Identifier: GPL-3.0-or-later
#include "device.h"
#include "../simfb/ring.h"
#include "darling/session.h"
#include "darling/simhost.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

namespace launcher {
namespace {
using namespace darling;
using namespace std::chrono_literals;

// One client at a time under the registry lock. Only the controller writes
// the request, and only the supervisor writes the response. Reopening an
// inactive device discards the mailbox of the previous boot.
struct Control {
    uint64_t boot;
    uint32_t request, response;
    Op op;
    uint32_t x, y;
    char text[SFB_TEXT + 1];
    State state;
    char error[192];
};
static_assert(sizeof(Control) <= control_bytes && std::atomic_ref<uint32_t>::is_always_lock_free);
uint32_t acquire(uint32_t& x) { return std::atomic_ref(x).load(std::memory_order_acquire); }
void publish(uint32_t& x, uint32_t n) { std::atomic_ref(x).store(n, std::memory_order_release); }

class Domain {
    Ring ring;
    Processes processes;
    Ports ports{max_tasks, false};
    SimHost parent{ports};
    static constexpr Word manager = 0, primary = 1, echo = 2, scale = 3, application = 4;
    std::array<Session, 5> sessions{};
    Word foreground = primary;
    bool app_stopping = false, used_application = false;
    std::array<Word, 2> jobs{};
    const Kit& kit;
    const Device& device;
    bool closing = false;
    uint32_t expected = 0, challenge = 0;

    Word* page() const { return reinterpret_cast<Word*>(processes.child(manager).ep.page); }
    bool at_home() const { return device.shell && foreground == primary; }
    Word* surface() const { return page() + (at_home() ? 2048 : 0); }
    DisplayPage& display() const {
        static_assert(sizeof(DisplayPage) <= 8192);
        return *reinterpret_cast<DisplayPage*>(surface());
    }
    Word pid(Word i) const { return processes.child(i).pid; }
    bool parked(Word i) const { return pid(i) && sessions.at(i).waiting_for(); }

    void start(Word i, const Path& image, bool screen = false) {
        require(plain(image), "missing guest program");
        if (i != manager) require(ports.inherit(i, manager, 0), "cannot inherit bootstrap");
        const auto file = (device.path / "frame.ring").string();
        const auto runtime = (kit.guests / "Runtime" / "full").string();
        processes.start(i, kit.host.string().c_str(), image.string().c_str(),
                        screen ? file.c_str() : nullptr, screen && !at_home() ? runtime.c_str() : nullptr);
    }

    Path program(const char* name) const { return kit.guests / "Runtime" / "full" / name; }

    void presented() {
        wait([&] {
            return parked(foreground) && display().presented && parked(manager) &&
                   (!device.shell || (parked(echo) && parked(scale)));
        });
        ring.publish(display(), pid(foreground));
    }

    void advance(int timeout) {
        auto e = processes.wait(timeout);
        auto& session = sessions.at(e.index);
        const auto& c = processes.child(e.index);
        if (e.kind == Event::request) {
            session.dispatch(ports, e.index, c);
        } else if (e.kind == Event::exited) {
            if ((!closing && !(app_stopping && e.index == application)) || e.value || !session.clean()) {
                const auto& trace = c.ep.lane->diagnostic.line;
                throw std::runtime_error("guest slot " + std::to_string(e.index) + " exited " +
                    std::to_string(e.value) + " after " + std::to_string(session.requests()) +
                    " requests, " + std::string(trace, strnlen(trace, sizeof trace)));
            }
            session.stop();
            ports.terminate(e.index);
        } else {
            require(e.kind == Event::idle, "unexpected guest thread");
        }
        bool changed;
        do {
            changed = false;
            for (Word i = 0; i < sessions.size(); ++i)
                if (pid(i)) changed |= sessions[i].progress(ports, i, processes.child(i));
            if (!closing) {
                changed |= parent.pump(ports);
                // Preserve the request in its backed queue. The manager
                // transfers that queue to the ARM64 job during check-in.
                for (Word i = 0; i < jobs.size(); ++i) {
                    if (jobs[i] && !pid(echo + i) && ports.demand(manager, jobs[i]))
                        start(echo + i, program(i ? "scale.macho" : "echo.macho"));
                }
            }
        } while (changed);
    }

    template<class Ready> void wait(Ready done) {
        const auto deadline = Clock::now() + 6s;
        while (!done()) {
            require(Clock::now() < deadline, "guest response timed out");
            advance(25);
        }
    }

public:
    Domain(const Device& d, const Kit& k)
        : ring(d), processes((d.path / "service.page").string().c_str(), false), kit(k), device(d) {
        start(manager, d.shell ? program("launch.macho") : k.guests / "devicemanager.macho");
        wait([&] { return parked(manager) && parent.ready(ports); });
        const auto plan = ports.managed(manager);
        require(plan.size() == jobs.size(), "incomplete service domain");
        if (d.shell) {
            jobs = {plan[0], plan[1]};
            std::memset(page(), 0, 16384);
            refresh();
        }
    }

    void refresh(bool touch = false) {
        require(at_home(), "fixture home unavailable");
        Word nonce = static_cast<Word>(random_id()) & 0x3fffffffu;
        if (nonce == challenge) nonce ^= 1;
        surface()[0] = nonce;
        ring.begin(display());
        if (!pid(foreground)) {
            start(foreground, program("home.macho"), true);
        } else {
            surface()[4] = touch ? 2 : 3;
            sessions[foreground].interrupt(processes.child(foreground));
        }
        presented();
        require(surface()[0] == nonce || (touch && surface()[0] == challenge), "invalid home challenge");
        challenge = surface()[0];
        expected = (challenge + 13) * 3;
        char code[9];
        std::snprintf(code, sizeof code, "%08X", expected);
        const auto& tree = display().tree;
        require(surface()[3] == expected && tree.count == 4 &&
                !std::strncmp(tree.items[2].id, "reply", sizeof tree.items[2].id) &&
                !std::strncmp(tree.items[2].value, code, sizeof tree.items[2].value),
                "stale home response");
    }

    void launch() {
        const auto version = installed(device, kit);
        require((!expected || at_home()) && version, "cannot launch app");
        if (device.shell) {
            foreground = application;
            if (used_application) {
                require(ports.reactivate(application), "application still has Mach rights");
                sessions[application] = Session{};
            }
            used_application = true;
        }
        const Word nonce = static_cast<Word>(random_id()) & 0x7fffffffu;
        std::memset(surface(), 0, 8192);
        surface()[0] = nonce;
        if (device.shell) {
            surface()[7] = 1;
            display().document = read_document(device);
        }
        ring.begin(display());
        start(foreground, device.app() / "Counter", true);
        presented();
        expected = nonce ^ 0xb007c0deu ^ version;
        require(surface()[2] == version && surface()[3] == expected, "invalid guest identity");
    }

    void tap(Word x, Word y) {
        require(expected && x < SFB_WIDTH && y < SFB_HEIGHT && parked(foreground), "input unavailable");
        display().x = x;
        display().y = y;
        if (at_home()) return refresh(true);
        ring.begin(display());
        surface()[4] = 2;
        sessions[foreground].interrupt(processes.child(foreground));
        presented();
    }

    void type(const std::string& text) {
        require(foreground == application && parked(application) &&
                can_type(display().tree, text), "text input unavailable");
        ring.begin(display());
        std::memcpy(display().text, text.c_str(), text.size() + 1);
        surface()[4] = 4;
        sessions[application].interrupt(processes.child(application));
        presented();
    }

    void terminate(State& state) {
        require(foreground == application && parked(application), "app is not running");
        app_stopping = true;
        surface()[4] = 1;
        sessions[application].interrupt(processes.child(application));
        // Wait until the prior registration has been removed by the
        // manager's dead-name handler before returning to the same Home.
        wait([&] { return !pid(application) && parked(manager); });
        require(surface()[5] == (expected ^ 0xdead0000u), "app did not acknowledge termination");
        save_document(device, display().document);
        ++state.clean_exits;
        app_stopping = false;
        foreground = primary;
        refresh();
    }

    void idle() { advance(16); }

    void observe(State& state) const {
        state.manager = pid(manager);
        state.pid = pid(foreground);
        state.home = at_home();
        state.home_pid = device.shell ? pid(primary) : 0;
        state.echo_pid = pid(echo);
        state.scale_pid = pid(scale);
        state.challenge = challenge;
        state.version = expected ? surface()[2] : 0;
        state.proof = expected;
        state.requests = sessions[foreground].requests();
        state.sequence = ring.sequence();
        state.tree = expected ? display().tree : Tree{};
    }

    void close(State& state) {
        if (foreground == application) terminate(state);
        closing = true;
        if (expected) {
            surface()[4] = 1;
            sessions[foreground].interrupt(processes.child(foreground));
            wait([&] { return !pid(manager) && !pid(foreground) && !pid(echo) && !pid(scale); });
            require(surface()[5] == (expected ^ 0xdead0000u), "guest did not acknowledge termination");
            if (device.shell) require(page()[1] == 2, "missing service returns");
            ++state.clean_exits;
        } else {
            page()[6] = 0x53544f50;
            sessions[manager].interrupt(processes.child(manager));
            wait([&] { return !pid(manager); });
            require(page()[6] == 0, "manager did not acknowledge stop");
        }
        for (Word i = 0; i < max_tasks; ++i) ports.terminate(i);
        const auto c = ports.counts();
        require(!c.tasks && !c.ports && !c.names && !c.queued && !c.reservations &&
                !c.mappings && !c.backings, "device leaked Mach state");
        const auto exits = state.clean_exits;
        state = State{state.boot};
        state.clean_exits = exits;
    }
};
} // namespace

State fixture_ready(const Device& d, const Kit& kit, const State& state) {
    require(d.shell && state.home, "fixture home unavailable");
    const auto previous = frame(d, state);
    const auto live = request(d, kit, Op::refresh);
    require(live.boot == state.boot && live.sequence == state.sequence + 1 &&
            live.challenge != state.challenge && live.proof != state.proof &&
            live.home && live.pid && live.pid == live.home_pid && live.echo_pid && live.scale_pid,
            "stale home response");
    require(frame(d, live) != previous, "stale home pixels");
    snapshot(d, live);
    return live;
}

bool can_type(const Tree& tree, const std::string& text) {
    if (text.empty() || text.size() > SFB_TEXT || tree.count != 5) return false;
    const auto& field = tree.items[3];
    return field.focused && field.enabled && !std::strncmp(field.id, "title", sizeof field.id) &&
           strnlen(field.value, sizeof field.value) + text.size() <= SFB_TEXT &&
           valid_title(text);
}

Resident::~Resident() {
    cancelled = true;
    if (thread.joinable()) thread.join();
}

State request(const Device& d, const Kit& kit, Op action, uint32_t x, uint32_t y,
              const std::string& text, Resident* resident) {
    Mapping map(d.path / "control", control_bytes);
    auto& box = *static_cast<Control*>(map.data());
    uint32_t sequence = 1;
    if (action == Op::boot) {
        require(!d.active(), "device already started");
        new (&box) Control{};
        box.boot = random_id() | 1;
    } else {
        require(d.active(), "device is off");
        sequence = acquire(box.response) + 1;
        require(sequence && sequence == acquire(box.request) + 1 && box.boot, "device busy");
    }
    box.op = action;
    box.x = x;
    box.y = y;
    require(text.size() <= SFB_TEXT, "text too long");
    std::memset(box.text, 0, sizeof box.text);
    std::memcpy(box.text, text.data(), text.size());
    publish(box.request, sequence);
    if (action == Op::boot) {
        const auto boot = std::to_string(box.boot);
        if (resident) {
            require(!resident->thread.joinable(), "lease already booted");
            resident->thread = std::thread([d, kit, boot, resident] {
                try { serve(d, kit, boot, &resident->cancelled); }
                catch (...) { /* The owner requires a confirmed clean stop. */ }
                resident->cancelled = true;
            });
        } else background(kit.exe, d.path, boot);
    }
    const auto limit = Clock::now() + 12s;
    while (acquire(box.response) != sequence) {
        require(!resident || !resident->cancelled, "lease supervisor stopped");
        require(Clock::now() < limit, "device response timed out");
        std::this_thread::sleep_for(4ms);
    }
    if (box.error[0]) throw std::runtime_error(std::string(box.error, strnlen(box.error, sizeof box.error)));
    require(box.state.boot == box.boot, "stale boot");
    if (action == Op::stop) {
        while (d.active()) {
            require(Clock::now() < limit, "device failed to stop");
            std::this_thread::sleep_for(4ms);
        }
    } else require(d.active(), "device exited");
    return box.state;
}

void serve(const Device& d, const Kit& kit, const std::string& boot, const std::atomic<bool>* cancelled) {
    Lock owner(d.path / "run.lock");
    require(owner.held(), "device already active");
    Mapping map(d.path / "control", control_bytes);
    auto& box = *static_cast<Control*>(map.data());
    require(acquire(box.request) == 1 && !acquire(box.response) && box.op == Op::boot &&
            box.boot && boot == std::to_string(box.boot), "invalid boot");
    std::unique_ptr<Domain> domain;
    State state{box.boot};
    uint32_t done = 0;
    while (!cancelled || !*cancelled) {
        const uint32_t n = acquire(box.request);
        if (n == done) {
            domain->idle();
            continue;
        }
        bool stopping = false;
        try {
            require(n == done + 1 && std::to_string(box.boot) == boot, "invalid request");
            switch (box.op) {
            case Op::boot:
                require(!domain, "duplicate boot");
                domain = std::make_unique<Domain>(d, kit);
                break;
            case Op::query: break;
            case Op::tap: domain->tap(box.x, box.y); break;
            case Op::refresh: domain->refresh(); break;
            case Op::type:
                require(!box.text[SFB_TEXT], "invalid text");
                domain->type(box.text);
                break;
            case Op::launch: domain->launch(); break;
            case Op::terminate:
                if (d.shell) {
                    domain->terminate(state);
                    break;
                }
                [[fallthrough]];
            case Op::stop:
                domain->close(state);
                domain.reset();
                stopping = box.op == Op::stop;
                if (!stopping) domain = std::make_unique<Domain>(d, kit);
                break;
            default: throw std::runtime_error("unknown device command");
            }
            if (domain) domain->observe(state);
            box.state = state;
        } catch (const std::exception& e) {
            domain.reset();
            std::snprintf(box.error, sizeof box.error, "%s", e.what());
            stopping = true;
        }
        publish(box.response, n);
        if (stopping) return;
        done = n;
    }
}
} // namespace launcher
