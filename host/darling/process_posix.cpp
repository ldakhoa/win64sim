// SPDX-License-Identifier: GPL-3.0-or-later
#include "supervisor.h"
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

namespace darling {
namespace {
struct Fd {
    int fd = -1;
    void reset() {
        if (fd >= 0) close(fd);
        fd = -1;
    }
    ~Fd() { reset(); }
};
} // namespace

struct Processes::Native {
    Fd page;
    std::array<Fd, 2 * max_tasks> sockets{};
};

Processes::Processes(const char* path, bool control)
    : os(std::make_unique<Native>()), control(control) {
    std::signal(SIGPIPE, SIG_IGN);
    os->page.fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    struct stat info{};
    if (os->page.fd < 0 || fstat(os->page.fd, &info) || !S_ISREG(info.st_mode) ||
        info.st_size != kPageSize) throw std::runtime_error("invalid shared page");
    if (flock(os->page.fd, LOCK_EX | LOCK_NB)) throw std::runtime_error("shared page in use");
}

Processes::~Processes() {
    for (auto& c : children) {
        if (c.pid > 0) {
            kill(c.pid, SIGKILL);
            while (waitpid(c.pid, nullptr, 0) < 0 && errno == EINTR) {}
        }
        detach(c.ep);
    }
}

const Child& Processes::start(Word index, const char* host, const char* guest,
                              const char* display, const char* runtime) {
    auto& c = children.at(index);
    if (c.pid) throw std::runtime_error("child already running");
    detach(c.ep);
    os->sockets[index].reset();
    os->sockets[index + max_tasks].reset();
    workers[index] = {};
    char filename[] = "/tmp/win64sim-XXXXXX";
    Fd lane{mkstemp(filename)};
    if (lane.fd < 0 || unlink(filename) || ftruncate(lane.fd, lane_bytes))
        throw std::runtime_error("cannot create RPC mapping");
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) throw std::runtime_error("socketpair failed");
    auto& parent = os->sockets[index];
    parent.fd = pair[0];
    Fd remote{pair[1]};
    c.ep.request = c.ep.reply = parent.fd;
    if (fcntl(parent.fd, F_SETFD, FD_CLOEXEC) || !attach(c.ep, os->page.fd, lane.fd))
        throw std::runtime_error("cannot map RPC channel");
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) throw std::runtime_error("worker socketpair failed");
    auto& second = os->sockets[index + max_tasks];
    second.fd = pair[0];
    Fd peer{pair[1]};
    if (fcntl(second.fd, F_SETFD, FD_CLOEXEC)) throw std::runtime_error("worker socket setup failed");
    const auto worker_wake = std::to_string(peer.fd);
    const auto page = std::to_string(os->page.fd), storage = std::to_string(lane.fd);
    const auto wake = std::to_string(remote.fd);
#ifdef __linux__
    const auto supervisor = getpid();
#endif
    const pid_t pid = fork();
    if (pid < 0) throw std::runtime_error("fork failed");
    if (pid == 0) {
#ifdef __linux__
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != supervisor) _exit(74);
#endif
        // Do not give a guest the control pipe, the event stream, or the
        // other child's socket. Only its own inherited page and lanes survive.
        const int nullfd = open("/dev/null", O_RDONLY);
        if (nullfd < 0 || dup2(nullfd, STDIN_FILENO) < 0 || dup2(STDERR_FILENO, STDOUT_FILENO) < 0 ||
            fcntl(os->page.fd, F_SETFD, 0)) _exit(74);
        if (nullfd != STDIN_FILENO) close(nullfd);
        execl(host, host, "--darling", page.c_str(), storage.c_str(), wake.c_str(), wake.c_str(),
              worker_wake.c_str(), worker_wake.c_str(), guest, display, runtime, static_cast<char*>(nullptr));
        _exit(74);
    }
    c.pid = c.tid = pid;
    const auto fd = static_cast<Handle>(second.fd);
    workers[index] = {{c.ep.lane + 1, c.ep.page, fd, fd}, c.pid, c.tid};
    return c;
}

void Processes::stop(Word index) {
    const auto pid = children.at(index).pid;
    if (pid <= 0 || kill(pid, SIGKILL)) throw std::runtime_error("no live child");
}

Event Processes::wait(int timeout_ms) {
    std::array<pollfd, 2 * max_tasks + 1> fds{};
    for (Word i = 0; i < 2 * max_tasks; ++i)
        fds[i] = {children[i % max_tasks].pid ? os->sockets[i].fd : -1, POLLIN, 0};
    fds.back() = {control ? STDIN_FILENO : -1, POLLIN, 0};
    if (poll(fds.data(), fds.size(), timeout_ms) < 0 && errno != EINTR)
        throw std::runtime_error("poll failed");
    for (Word i = 0; i < max_tasks; ++i) {
        auto& c = children[i];
        if (!c.pid) continue;
        int status = 0;
        const auto pid = waitpid(c.pid, &status, WNOHANG);
        if (pid < 0 && errno != EINTR) throw std::runtime_error("waitpid failed");
        if (pid > 0) {
            c.pid = 0;
            const int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            return {Event::exited, i, static_cast<Word>(code)};
        }
        if ((fds[i].revents & POLLIN) && await_reply(c.ep.request)) return {Event::request, i};
        if ((fds[i + max_tasks].revents & POLLIN) && await_reply(workers[i].ep.request))
            return {Event::worker_request, i};
    }
    if (control && fds.back().revents) {
        unsigned char ch;
        if (read(STDIN_FILENO, &ch, 1) != 1) throw std::runtime_error("control disconnected");
        return {Event::input, 0, ch};
    }
    return {Event::idle};
}
} // namespace darling
