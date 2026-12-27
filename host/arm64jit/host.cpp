// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2025-2026 the x86Sim authors
// Modified 2026-12-26 for the independent Win64Sim fixture port.
// Native shared-library entry and per-process diagnostics.
#include "loader.h"
#include <cstdarg>
#include <cstdio>
#include <exception>

namespace a64 {
void report(const DarwinApi* api, const char* format, ...) {
    std::va_list args;
    va_start(args, format);
    if (api) {
        auto& line = api->diagnostic->line;
        std::vsnprintf(line, sizeof line, format, args);
    } else {
        std::vfprintf(stderr, format, args);
    }
    va_end(args);
}
} // namespace a64

extern "C" int a64_host_main(int argc, char** argv, char**, char**, const DarwinApi* api) {
    if (argc != 2) return 64;
    try {
        a64::Loader loader(argv[1], api ? api->runtime_root : nullptr);
        return a64::run_guest(loader, api);
    } catch (const std::exception& e) {
        a64::report(api, "arm64host: %s\n", e.what());
        return 65;
    }
}
