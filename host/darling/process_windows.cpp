// SPDX-License-Identifier: GPL-3.0-or-later
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX 1
#endif
#ifdef _WIN32_WINNT
#undef _WIN32_WINNT
#endif
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include "supervisor.h"
#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace darling {
namespace {
[[noreturn]] void failure(const char* operation) {
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
}

struct Object {
    HANDLE h = nullptr;
    Object() = default;
    Object(const Object&) = delete;
    Object& operator=(const Object&) = delete;
    void reset() {
        if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = nullptr;
    }
    ~Object() { reset(); }
};

struct Attributes {
    std::vector<uint8_t> buffer;
    PPROC_THREAD_ATTRIBUTE_LIST list;
    Attributes() {
        SIZE_T length = 0;
        InitializeProcThreadAttributeList(nullptr, 2, 0, &length);
        buffer.resize(length);
        list = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
        if (!InitializeProcThreadAttributeList(list, 2, 0, &length)) failure("process attributes");
    }
    ~Attributes() { DeleteProcThreadAttributeList(list); }
};

std::wstring path(const char* file) {
    auto p = std::filesystem::absolute(file).wstring();
    if (p.find(L'"') != std::wstring::npos || p.back() == L'\\' || p.back() == L'/')
        throw std::runtime_error("invalid file name");
    return p;
}
} // namespace

struct Processes::Native {
    Object backing, page, job;
    std::array<Object, max_tasks> process{};
    std::array<Object, 2 * max_tasks> request{}, reply{};
    SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
};

Processes::Processes(const char* file, bool control)
    : os(std::make_unique<Native>()), control(control) {
    // The mapping alone does not retain CreateFile's share-mode lock.
    // Keep the non-inheritable file handle until all child views are gone.
    auto& backing = os->backing;
    backing.h = CreateFileW(path(file).c_str(), GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    LARGE_INTEGER size{};
    if (backing.h == INVALID_HANDLE_VALUE || GetFileType(backing.h) != FILE_TYPE_DISK ||
        !GetFileSizeEx(backing.h, &size) || size.QuadPart != kPageSize)
        throw std::runtime_error("invalid shared page");
    os->page.h = CreateFileMappingW(backing.h, &os->inheritable, PAGE_READWRITE, 0, kPageSize, nullptr);
    if (!os->page.h) failure("shared page mapping");
    // The job itself is never inheritable. Its only handle belongs to this
    // supervisor, so even its unexpected exit terminates both guest hosts.
    os->job.h = CreateJobObjectW(nullptr, nullptr);
    if (!os->job.h) failure("create job");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(os->job.h, JobObjectExtendedLimitInformation, &limits, sizeof limits))
        failure("job limits");
}

Processes::~Processes() {
    CloseHandle(os->job.h);
    os->job.h = nullptr;
    for (Word i = 0; i < max_tasks; ++i) {
        if (children[i].pid) WaitForSingleObject(os->process[i].h, 5000);
        detach(children[i].ep);
    }
}

const Child& Processes::start(Word index, const char* host, const char* guest,
                              const char* display, const char* runtime) {
    auto& c = children.at(index);
    if (c.pid) throw std::runtime_error("child already running");
    detach(c.ep);
    os->process[index].reset();
    for (auto i : {index, index + max_tasks}) {
        os->request[i].reset();
        os->reply[i].reset();
    }
    workers[index] = {};
    auto& request = os->request[index].h;
    auto& reply = os->reply[index].h;
    Object lane, input, error;
    lane.h = CreateFileMappingW(INVALID_HANDLE_VALUE, &os->inheritable,
                                PAGE_READWRITE, 0, lane_bytes, nullptr);
    request = CreateEventW(&os->inheritable, FALSE, FALSE, nullptr);
    reply = CreateEventW(&os->inheritable, FALSE, FALSE, nullptr);
    auto& request2 = os->request[index + max_tasks].h;
    auto& reply2 = os->reply[index + max_tasks].h;
    request2 = CreateEventW(&os->inheritable, FALSE, FALSE, nullptr);
    reply2 = CreateEventW(&os->inheritable, FALSE, FALSE, nullptr);
    if (!lane.h || !request || !reply || !request2 || !reply2) failure("create RPC channel");
    c.ep.request = reinterpret_cast<Handle>(request);
    c.ep.reply = reinterpret_cast<Handle>(reply);
    const auto page = reinterpret_cast<Handle>(os->page.h);
    const auto storage = reinterpret_cast<Handle>(lane.h);
    if (!attach(c.ep, page, storage)) failure("map RPC channel");

    input.h = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          &os->inheritable, OPEN_EXISTING, 0, nullptr);
    const auto current = GetCurrentProcess();
    if (input.h == INVALID_HANDLE_VALUE ||
        !DuplicateHandle(current, GetStdHandle(STD_ERROR_HANDLE), current,
                         &error.h, 0, TRUE, DUPLICATE_SAME_ACCESS)) failure("child streams");

    HANDLE inherited[]{os->page.h, lane.h, request, reply, request2, reply2, input.h, error.h};
    Attributes attrs;
    if (!UpdateProcThreadAttribute(attrs.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                   sizeof inherited, nullptr, nullptr) ||
        !UpdateProcThreadAttribute(attrs.list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &os->job.h,
                                   sizeof(HANDLE), nullptr, nullptr)) failure("child handle and job lists");
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.h;
    startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = error.h;
    startup.lpAttributeList = attrs.list;
    PROCESS_INFORMATION process{};
    const auto exe = path(host);
    auto command = L"\"" + exe + L"\" --darling " + std::to_wstring(page) + L" " +
                   std::to_wstring(storage) + L" " + std::to_wstring(c.ep.request) + L" " +
                   std::to_wstring(c.ep.reply) + L" " +
                   std::to_wstring(reinterpret_cast<Handle>(request2)) + L" " +
                   std::to_wstring(reinterpret_cast<Handle>(reply2)) + L" \"" + path(guest) + L"\"";
    if (display) command += L" \"" + path(display) + L"\"";
    if (runtime && display) command += L" \"" + path(runtime) + L"\"";
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr,
                        &startup.StartupInfo, &process))
        failure("create arm64host");
    os->process[index].h = process.hProcess;
    c.process = reinterpret_cast<Handle>(process.hProcess);
    CloseHandle(process.hThread);
    c.pid = static_cast<int32_t>(process.dwProcessId);
    c.tid = static_cast<int32_t>(process.dwThreadId);
    workers[index] = {{c.ep.lane + 1, c.ep.page, reinterpret_cast<Handle>(request2),
                       reinterpret_cast<Handle>(reply2)}, c.pid, c.tid, c.process};
    return c;
}

void Processes::stop(Word index) {
    if (!children.at(index).pid || !TerminateProcess(os->process[index].h, 137)) failure("stop child");
}

Event Processes::wait(int timeout_ms) {
    HANDLE handles[3 * max_tasks];
    Event events[3 * max_tasks];
    DWORD count = 0;
    for (Word i = 0; i < max_tasks; ++i) {
        if (!children[i].pid) continue;
        handles[count] = os->process[i].h;
        events[count++] = {Event::exited, i};
        handles[count] = os->request[i].h;
        events[count++] = {Event::request, i};
        handles[count] = os->request[i + max_tasks].h;
        events[count++] = {Event::worker_request, i};
    }
    if (control) {
        const auto input = GetStdHandle(STD_INPUT_HANDLE);
        DWORD available = 0;
        if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) failure("control pipe");
        if (available) {
            unsigned char ch;
            DWORD read;
            if (!ReadFile(input, &ch, 1, &read, nullptr) || read != 1) failure("control read");
            return {Event::input, 0, ch};
        }
        timeout_ms = std::min(timeout_ms, 10);
    }
    const auto pos = WaitForMultipleObjects(count, handles, FALSE, timeout_ms);
    if (pos == WAIT_TIMEOUT) return {Event::idle};
    if (pos >= WAIT_OBJECT_0 + count) failure("wait for arm64host");
    auto event = events[pos - WAIT_OBJECT_0];
    if (event.kind == Event::exited) {
        DWORD code;
        if (!GetExitCodeProcess(handles[pos - WAIT_OBJECT_0], &code)) failure("child status");
        children[event.index].pid = 0;
        event.value = code;
    }
    return event;
}
} // namespace darling
