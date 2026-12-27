// SPDX-License-Identifier: GPL-3.0-or-later
#include "session.h"
#include "simhost.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace darling {
namespace {
void event(const char* name, Word index, Word value, Word requests) {
    std::printf("%s %u %u %u\n", name, index, value, requests);
    std::fflush(stdout);
}

int run(Word count, bool control, bool bootstrap, bool domain, char** args, bool device = false) {
    Processes processes(args[0], control);
    Ports ports(domain ? max_tasks : count, bootstrap);
    std::optional<SimHost> parent;
    if (domain) parent.emplace(ports);
    std::array<Session, max_tasks> sessions{}, workers{};
    std::array<Word, max_tasks> announced{}, worker_announced{};
    Word live = 0, started = 0;
    struct Job { Word name = 0, launches = 0; bool running = false; };
    std::array<Job, 2> plan{};
    const Word jobs = device ? 2 : 1;
    bool stopping = false;
    auto launch = [&](Word image, Word slot) {
        started = std::max(started, slot + 1);
        if (domain && slot && !ports.inherit(slot, 0, 0))
            throw std::runtime_error("failed to inherit domain bootstrap port");
        const auto& child = processes.start(slot, args[1], args[image + 2]);
        ++live;
        event("start", slot, child.pid, 0);
    };
    // Domain mode starts only its manager. The client needs the manager's
    // special port, and a job runs only with a message waiting for it.
    for (Word i = 0; i < (domain ? 1u : count); ++i) launch(i, i);
    std::string command;
    bool success = true;
    const auto limit = Clock::now() + std::chrono::seconds(20);
    while (live) {
        // Dispatching for one child may wake the other, including when
        // consuming a queued message makes room for a pending send.
        bool changed;
        do {
            changed = false;
            for (Word i = 0; i < started; ++i) {
                changed |= sessions[i].progress(ports, i, processes.child(i));
                if (sessions[i].clean() && workers[i].blocked()) {
                    workers[i].interrupt(processes.worker(i));
                    changed = true;
                } else {
                    changed |= workers[i].progress(ports, i, processes.worker(i));
                }
            }
            if (parent && !stopping) {
                if (parent->pump(ports)) {
                    std::puts("simhost 708 808");
                    std::fflush(stdout);
                    changed = true;
                }
                if (started == 1 && parent->ready(ports)) {
                    const auto names = ports.managed(0);
                    if (names.size() != jobs) throw std::runtime_error("incomplete service plan");
                    for (Word j = 0; j < jobs; ++j) plan[j].name = names[j];
                    launch(1, 1);
                }
                // The ARM64 manager owns names, checkins and handoffs. The
                // host observes the backed queue without consuming a message.
                for (Word j = 0; j < jobs && started > 1; ++j) {
                    auto& job = plan[j];
                    if (job.running || !ports.demand(0, job.name)) continue;
                    if (job.launches == 2) throw std::runtime_error("service restart limit");
                    const Word slot = 2 + j + jobs * job.launches;
                    if (device) event("demand", j, slot, job.launches);
                    launch(j + 2, slot);
                    ++job.launches;
                    job.running = true;
                }
            }
        } while (changed);
        auto next = limit;
        for (Word i = 0; i < started; ++i) {
            auto& s = sessions[i];
            if (s.blocked() && s.requests() != announced[i]) {
                announced[i] = s.requests();
                event("wait", i, s.waiting_for(), s.requests());
            }
            next = std::min(next, s.deadline());
            auto& w = workers[i];
            if (w.blocked() && w.requests() != worker_announced[i]) {
                worker_announced[i] = w.requests();
                event("workerwait", i, w.waiting_for(), w.requests());
            }
            next = std::min(next, w.deadline());
        }
        auto now = Clock::now();
        if (now >= limit) throw std::runtime_error("prefix deadline exceeded");
        const auto delay = std::chrono::ceil<std::chrono::milliseconds>(next - now).count();
        const auto e = processes.wait(delay > 0 ? static_cast<int>(delay) : 0);
        if (stopping && e.kind != Event::exited) continue;
        switch (e.kind) {
        case Event::idle: break;
        case Event::request:
            sessions[e.index].dispatch(ports, e.index, processes.child(e.index));
            break;
        case Event::worker_request:
            if (!sessions[e.index].registered() && !sessions[e.index].clean())
                throw std::runtime_error("worker without a task");
            workers[e.index].dispatch(ports, e.index, processes.worker(e.index), true);
            break;
        case Event::exited: {
            auto& s = sessions[e.index];
            // A Windows CRT can write one fprintf in many small pieces.
            // The writer is gone, so this private slot is now stable. Only
            // the supervisor emits these records to the shared stderr pipe.
            const auto& line = processes.child(e.index).ep.lane->diagnostic.line;
            if (line[0]) std::fprintf(stderr, "%.*s", static_cast<int>(sizeof line), line);
            auto& w = workers[e.index];
            success &= stopping || (!e.value && s.clean() && (!w.requests() || w.clean()));
            s.stop();
            w.stop();
            ports.terminate(e.index);
            --live;
            event("exit", e.index, e.value, s.requests() + w.requests());
            if (domain && e.index >= 2) plan[(e.index - 2) % jobs].running = false;
            if (stopping) break;
            if (domain && e.value && e.index < 2)
                throw std::runtime_error("service manager or client failed");
            if (domain && !e.index && (live || started == 1))
                throw std::runtime_error("service manager exited before its children");
            break;
        }
        case Event::input: {
            // Test-only control pipe, no handle/PID selection or injection
            // of messages or reply bytes. Commands act on blocked calls.
            if (e.value != '\n') {
                if (command.size() >= 12) throw std::runtime_error("bad control command");
                command.push_back(static_cast<char>(e.value));
                break;
            }
            // ReadFile receives raw bytes. Native Windows text writers use
            // CRLF. Strip only a single trailing CR before parsing the slot.
            if (command.ends_with('\r')) command.pop_back();
            if (device && command == "shutdown") {
                stopping = true;
                command.clear();
                for (Word i = 0; i < started; ++i) {
                    if (processes.child(i).pid) processes.stop(i);
                    sessions[i].stop();
                    workers[i].stop();
                }
                // Revoke the manager's bootstrap first. A teardown must
                // never turn a returning receive right into new demand.
                for (Word i = 0; i < max_tasks; ++i) ports.terminate(i);
                break;
            }
            const auto i = command.empty() ? started : static_cast<Word>(command.back() - '0');
            if (i >= started || !sessions[i].blocked()) throw std::runtime_error("no blocked child");
            if (command == "interrupt " + std::to_string(i)) {
                sessions[i].interrupt(processes.child(i));
            } else if (command == "stop " + std::to_string(i)) {
                processes.stop(i);
                sessions[i].stop();
                workers[i].stop();
            } else {
                throw std::runtime_error("bad control command");
            }
            command.clear();
            break;
        }
        }
    }
    // Also release the native parent's retained rights and any job
    // namespace that never needed a process.
    if (parent) for (Word i = 0; i < max_tasks; ++i) ports.terminate(i);
    const auto c = ports.counts();
    std::printf("mappings=%u backings=%u\n", c.mappings, c.backings);
    std::printf("tasks=%u ports=%u names=%u queued=%u notifications=%u\n",
                c.tasks, c.ports, c.names, c.queued, c.notifications);
    if (c.tasks || c.ports || c.names || c.queued || c.mappings || c.backings || c.reservations) throw std::runtime_error("leaked Mach state");
    return success ? 0 : 1;
}

int run_device(bool control, const char* root, const char* host, const char* images) {
    namespace fs = std::filesystem;
    const fs::path dir(root), guest(images);
    if (!fs::is_directory(fs::symlink_status(dir)))
        throw std::runtime_error("invalid device root");
    const auto page = fs::canonical(dir) / "service.page";
    if (!fs::is_regular_file(fs::symlink_status(page)) || fs::hard_link_count(page) != 1)
        throw std::runtime_error("invalid device page");
    // A distinct file lock is held for the lifetime of this supervisor.
    // The trusted launch plan names only the four installed test images.
    std::array<std::string, 6> files{page.string(), host};
    const char* programs[]{"devicemanager", "deviceclient", "echojob", "scalejob"};
    for (size_t i = 0; i < 4; ++i) {
        const auto path = guest / (std::string(programs[i]) + ".macho");
        if (!fs::is_regular_file(fs::symlink_status(path)))
            throw std::runtime_error("missing device program");
        files[i + 2] = path.string();
    }
    std::array<char*, 6> args;
    for (size_t i = 0; i < files.size(); ++i) args[i] = files[i].data();
    return run(4, control, false, true, args.data(), true);
}
} // namespace
} // namespace darling

int main(int argc, char** argv) {
    const bool control = argc >= 2 && std::strcmp(argv[1], "--control") == 0;
    int first = control ? 2 : 1;
    const bool device = argc > first && std::strcmp(argv[first], "--device") == 0;
    if (device) {
        if (argc != first + 4) {
            std::fputs("usage: win64sim-server [--control] --device ROOT HOST GUESTS\n", stderr);
            return 64;
        }
        try {
            return darling::run_device(control, argv[first + 1], argv[first + 2], argv[first + 3]);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "win64sim-server: %s\n", e.what());
            return 74;
        }
    }
    const bool bootstrap = argc > first && std::strcmp(argv[first], "--bootstrap") == 0;
    const bool domain = argc > first && std::strcmp(argv[first], "--domain") == 0;
    if (bootstrap || domain) ++first;
    const int count = argc - first - 2;
    if (domain ? count != 3 : ((bootstrap && count != 2) || count < 1 || count > 2)) {
        std::fputs("usage: win64sim-server [--control] [--bootstrap] PAGE HOST IMAGE [PEER_IMAGE]\n"
                   "       win64sim-server [--control] --domain PAGE HOST MANAGER CLIENT JOB\n", stderr);
        return 64;
    }
    try {
        return darling::run(count, control, bootstrap, domain, argv + first);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "win64sim-server: %s\n", e.what());
        return 74;
    }
}
