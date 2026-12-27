// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2025-2026 the x86Sim authors
// Modified 2026-12-26 for the independent Win64Sim fixture port.
// Port of host/arm64host/arm64host.c. Native loaders resolve arm64jit.
#include "api.h"
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

int run_darling(char** argv);

int main(int argc, char** argv) {
    const bool supervised = (argc >= 9 && argc <= 11) && std::strcmp(argv[1], "--darling") == 0;
    if (argc != 2 && !supervised) {
        std::fputs("usage: arm64host <arm64-mach-o>\n", stderr);
        return 64;
    }
#ifdef _WIN32
    // Keep the guest's write(2) byte stream intact, including LF.
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) return 74;
#endif
    if (supervised) return run_darling(argv);
    return a64_host_main(argc, argv, nullptr, nullptr, nullptr);
}
