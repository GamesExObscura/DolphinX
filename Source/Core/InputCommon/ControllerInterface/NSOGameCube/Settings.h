// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <filesystem>
#include <optional>
namespace ciface::NSOGameCube {
std::optional<bool> LoadEnabled(const std::filesystem::path& file);
void SaveEnabled(const std::filesystem::path& file,bool enabled);
}
