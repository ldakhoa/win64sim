// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "registry.h"

namespace launcher {
std::string lease(const Path& root, const Kit& kit, const std::string& name, const std::string& duration);
void check_lease(const Device& d, const Kit& kit, const std::string& id);
} // namespace launcher
