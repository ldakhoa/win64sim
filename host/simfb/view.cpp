// SPDX-License-Identifier: GPL-3.0-or-later
#include "ring.h"
#include "../launcher/device.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX 1
#endif
#include <windows.h>
#include <atomic>
#include <cstring>
#include <iostream>
#include <sstream>

namespace launcher {
namespace {
struct Reader {
    uint64_t reserved, heartbeat, boot, window;
    uint32_t proof, sequence, sample, process, top;
};
static_assert(sizeof(Reader) <= 128);

struct Viewer {
    const Device& device;
    const Kit& kit;
    State state;
    Reader& record;
    HDC canvas{};
    HBITMAP bitmap{};
    HGDIOBJ previous{};
    void* dib{};
    bool pressed = false, failed = false;
    uint32_t painted = 0;

    ~Viewer() {
        if (previous) SelectObject(canvas, previous);
        if (bitmap) DeleteObject(bitmap);
        if (canvas) DeleteDC(canvas);
    }

    void create(HWND window) {
        BITMAPINFO format{};
        auto& h = format.bmiHeader;
        h.biSize = sizeof h;
        h.biWidth = SFB_WIDTH;
        h.biHeight = -static_cast<LONG>(SFB_HEIGHT); // SFBR rows are top down
        h.biPlanes = 1;
        h.biBitCount = 32;
        h.biCompression = BI_RGB;
        canvas = CreateCompatibleDC(nullptr);
        require(canvas != nullptr, "cannot create display DC");
        bitmap = CreateDIBSection(canvas, &format, DIB_RGB_COLORS, &dib, nullptr, 0);
        require(bitmap && dib, "cannot create display surface");
        previous = SelectObject(canvas, bitmap);
        require(previous != nullptr, "cannot select display surface");
        record.window = reinterpret_cast<uintptr_t>(window);
        record.boot = state.boot;
        record.proof = state.proof;
        record.process = GetCurrentProcessId();
        require(SetTimer(window, 1, 32, nullptr) != 0, "cannot start display timer");
    }

    bool update(HWND window) {
        const auto root = device.path.parent_path().parent_path();
        Lock lock(root / "registry.lock");
        if (!lock.held()) return true;
        selected(root, device.path);
        if (!device.active()) return false;
        const auto current = request(device, kit, Op::query);
        if (current.boot != state.boot || !current.pid) return false;
        // A successful Home refresh changes the displayed service proof.
        // A standalone Counter window stays bound to its original process.
        if (!device.shell && (current.proof != state.proof || current.pid != state.pid)) return false;
        state = current;
        if (state.sequence != painted) {
            const auto bytes = frame(device, state);
            GdiFlush();
            std::memcpy(dib, bytes.data(), bytes.size());
            const auto sample = GetPixel(canvas, 74, 330);
            require(sample != CLR_INVALID, "cannot read display surface");
            record.proof = state.proof;
            record.sample = sample;
            record.top = GetPixel(canvas, 240, 155);
            record.sequence = painted = state.sequence;
            InvalidateRect(window, nullptr, FALSE);
            UpdateWindow(window);
        }
        std::atomic_ref(record.heartbeat).store(GetTickCount64(), std::memory_order_release);
        return true;
    }

    void key(WPARAM input) {
        if (input < 32 || input > 126 || !device.shell || state.home) return;
        const std::string text(1, static_cast<char>(input));
        const auto root = device.path.parent_path().parent_path();
        Lock lock(root / "registry.lock", true);
        selected(root, device.path);
        const auto current = request(device, kit, Op::query);
        require(current.boot == state.boot, "stale window");
        if (current.proof != state.proof || current.pid != state.pid || !can_type(current.tree, text)) return;
        request(device, kit, Op::type, 0, 0, text);
    }

    void tap(uint32_t x, uint32_t y) {
        const auto root = device.path.parent_path().parent_path();
        Lock lock(root / "registry.lock", true);
        selected(root, device.path);
        const auto current = request(device, kit, Op::query);
        require(current.boot == state.boot, "stale window");
        // Never forward a click to a process that replaced the one shown.
        if (current.proof != state.proof || current.pid != state.pid || current.sequence != painted) return;
        request(device, kit, Op::tap, x, y);
    }
};

LRESULT CALLBACK window_proc(HWND w, UINT msg, WPARAM key, LPARAM param) {
    auto* v = reinterpret_cast<Viewer*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* init = reinterpret_cast<CREATESTRUCTW*>(param);
        SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(init->lpCreateParams));
        return TRUE;
    }
    if (!v) return DefWindowProcW(w, msg, key, param);
    try {
        switch (msg) {
        case WM_TIMER:
            if (!v->update(w)) DestroyWindow(w);
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            auto dc = BeginPaint(w, &ps);
            if (v->painted) BitBlt(dc, 0, 0, SFB_WIDTH, SFB_HEIGHT, v->canvas, 0, 0, SRCCOPY);
            EndPaint(w, &ps);
            return 0;
        }
        case WM_CHAR:
            v->key(key);
            return 0;
        case WM_LBUTTONDOWN:
            v->pressed = true;
            return 0;
        case WM_LBUTTONUP:
            if (v->pressed && LOWORD(param) < SFB_WIDTH && HIWORD(param) < SFB_HEIGHT)
                v->tap(LOWORD(param), HIWORD(param));
            v->pressed = false;
            return 0;
        case WM_DESTROY:
            KillTimer(w, 1);
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(w, msg, key, param);
    } catch (const std::exception& e) {
        std::cerr << "viewer: " << e.what() << '\n';
        v->failed = true;
        DestroyWindow(w);
        return 0;
    }
}
} // namespace

void view(const Device& d, const Kit& kit, bool hidden) {
    Lock owner(d.path / "view.lock");
    require(owner.held(), "viewer already connected");
    Mapping mapped(d.path / "view.lock", 128);
    auto* record = new (mapped.data()) Reader{};
    State state{};
    {
        Lock lock(d.path.parent_path().parent_path() / "registry.lock", true);
        state = request(d, kit, Op::query);
        require(state.pid && state.sequence, "frame unavailable");
    }
    Viewer v{d, kit, state, *record};
    WNDCLASSW wc{};
    wc.lpfnWndProc = window_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"Win64Sim.SFBR";
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    require(RegisterClassW(&wc) != 0, "cannot register viewer");
    const DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const DWORD extended = WS_EX_NOACTIVATE;
    RECT bounds{0, 0, SFB_WIDTH, SFB_HEIGHT};
    require(AdjustWindowRectEx(&bounds, style, FALSE, extended), "cannot size viewer");
    const auto title = L"Win64Sim  -  " + std::wstring(d.name.begin(), d.name.end());
    auto window = CreateWindowExW(extended, wc.lpszClassName, title.c_str(), style, CW_USEDEFAULT,
        CW_USEDEFAULT, bounds.right - bounds.left, bounds.bottom - bounds.top,
        nullptr, nullptr, wc.hInstance, &v);
    require(window != nullptr, "cannot create viewer");
    v.create(window);
    if (!hidden) ShowWindow(window, SW_SHOWNOACTIVATE);
    MSG event{};
    while (true) {
        const int result = GetMessageW(&event, nullptr, 0, 0);
        require(result >= 0, "cannot read window events");
        if (!result) break;
        TranslateMessage(&event);
        DispatchMessageW(&event);
    }
    std::atomic_ref(record->heartbeat).store(0, std::memory_order_release);
    require(!v.failed, "viewer disconnected");
}

std::string reader(const Device& d, const State& s) {
    require(s.pid && !Lock(d.path / "view.lock").held(), "viewer unavailable");
    Mapping map(d.path / "view.lock", 128);
    auto& r = *static_cast<Reader*>(map.data());
    const auto heartbeat = std::atomic_ref(r.heartbeat).load(std::memory_order_acquire);
    require(heartbeat && GetTickCount64() - heartbeat < 2500 && s.boot == r.boot &&
            s.proof == r.proof && r.sequence, "viewer unavailable");
    std::ostringstream out;
    out << R"({"schema":1,"phone":)" << json(d.name) << R"(,"window":)" << r.window
        << R"(,"process":)" << r.process << R"(,"sequence":)" << r.sequence << R"(,"sample":)" << r.sample
        << R"(,"top":)" << r.top << '}';
    return out.str();
}
} // namespace launcher
#else
namespace launcher {
void view(const Device&, const Kit&, bool) { throw std::runtime_error("Win32 viewer unavailable"); }
std::string reader(const Device&, const State&) { throw std::runtime_error("viewer unavailable"); }
} // namespace launcher
#endif
