// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>
#include <memory>
#include <string>
#include "InputCommon/ControllerInterface/InputBackend.h"

namespace ciface::NSOGameCube
{
struct ControllerInfo
{
  int id = 0;
  std::string address;
  std::string status;
  bool connected = false;
  bool registered = false;
  double left = 0, right = 0;
  bool left_click = false, right_click = false;
};
struct Status
{
  std::array<ControllerInfo, 4> controllers;
  bool available = false;
  bool enabled = false;
  bool active = false;
  bool scanning = false;
  std::string message;
};
using DiscoveryScanner = std::function<std::vector<std::uint64_t>(int, const std::atomic_bool&, bool, std::uint64_t)>;
std::unique_ptr<ciface::InputBackend> CreateInputBackend(ControllerInterface* controller_interface, DiscoveryScanner scanner = {});
void SetEnabled(bool enabled);
Status GetStatus();
void ConnectControllers();
void TestRumble(int id);
void RetryPairing(int id);
// Imports calibration and, when present, the same-user DPAPI registration from bridge 0.4.
void ImportBridgeSettings(const std::string& filename);
std::shared_ptr<Core::Device> GetDevice(int id);
}  // namespace ciface::NSOGameCube
