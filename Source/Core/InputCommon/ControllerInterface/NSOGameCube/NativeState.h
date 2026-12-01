// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <stdexcept>
#include "Bridge/ble.hpp"

namespace ciface::NSOGameCube
{
inline std::optional<int> FindOrAllocateId(const std::array<std::uint64_t, 4>& addresses,
                                         std::uint64_t address)
{
  if (!address || address > 0xffffffffffffULL)
    throw std::runtime_error("Invalid NSO controller address.");
  for (int id = 0; id < 4; ++id)
    if (addresses[id] == address)
      return id;
  for (int id = 0; id < 4; ++id)
    if (!addresses[id])
      return id;
  return std::nullopt;
}
inline void ValidateIds(const std::array<std::uint64_t, 4>& addresses)
{
  for (int i = 0; i < 4; ++i)
  {
    if (addresses[i] > 0xffffffffffffULL)
      throw std::runtime_error("Invalid saved NSO controller address.");
    for (int j = 0; j < i; ++j)
      if (addresses[i] && addresses[i] == addresses[j])
        throw std::runtime_error("Duplicate saved NSO controller IDs; no devices were renumbered.");
  }
}
enum class InputKind { Button, RawButton, LeftTrigger, RightTrigger, Stick };
struct InputSpec { const char* name; InputKind kind; int value; };
inline constexpr InputSpec INPUTS[] = {
  {"A",InputKind::Button,0x1000},{"B",InputKind::Button,0x2000},
  {"X",InputKind::Button,0x4000},{"Y",InputKind::Button,0x8000},
  {"Z",InputKind::Button,0x200},{"ZL",InputKind::Button,0x100},
  {"Start",InputKind::Button,0x10},{"L",InputKind::Button,0x40},
  {"R",InputKind::Button,0x80},{"D-Pad Up",InputKind::Button,1},
  {"D-Pad Down",InputKind::Button,2},{"D-Pad Left",InputKind::Button,4},
  {"D-Pad Right",InputKind::Button,8},{"Home",InputKind::RawButton,0x10000},
  {"Capture",InputKind::RawButton,0x20000},{"C",InputKind::RawButton,0x100000},
  {"L-Analog",InputKind::LeftTrigger,0},{"R-Analog",InputKind::RightTrigger,0},
  {"Stick X-",InputKind::Stick,0},{"Stick X+",InputKind::Stick,1},
  {"Stick Y-",InputKind::Stick,2},{"Stick Y+",InputKind::Stick,3},
  {"C-Stick X-",InputKind::Stick,4},{"C-Stick X+",InputKind::Stick,5},
  {"C-Stick Y-",InputKind::Stick,6},{"C-Stick Y+",InputKind::Stick,7},
};
inline double InputValue(const nso::XboxState& mapped, const nso::RawState& raw,
                         const InputSpec& input)
{
  switch (input.kind)
  {
  case InputKind::Button: return (mapped.buttons & input.value) != 0;
  case InputKind::RawButton: return (raw.buttons & input.value) != 0;
  case InputKind::LeftTrigger: return mapped.left / 255.0;
  case InputKind::RightTrigger: return mapped.right / 255.0;
  case InputKind::Stick:
  {
    const std::array<int, 4> axes{mapped.lx, mapped.ly, mapped.rx, mapped.ry};
    const int value = axes[input.value / 2];
    return (input.value & 1) ? value / 32767.0 : value / -32768.0;
  }
  }
  return 0;
}
inline void SetMotor(BridgeState& state, double strength)
{
  std::lock_guard lock(state.mutex);
  const auto level = std::uint8_t(!state.closing && !state.disconnected &&
                                std::isfinite(strength) && strength > 0 ? 255 : 0);
  if (state.large_motor != level || state.small_motor != 0)
  {
    state.large_motor = level;
    state.small_motor = 0;
    ++state.feedback_version;
    state.changed.notify_all();
  }
}
}  // namespace ciface::NSOGameCube
