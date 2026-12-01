// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <string>

#include "InputCommon/ControllerInterface/CoreDevice.h"

// GameCube port locks: a physical controller assigned to a GameCube port keeps driving that port
// whichever index it enumerates with, so identical controllers no longer swap players.
// Applies to the GameCube controller, GBA and keyboard configs of a port. Wii Remotes are
// untouched.
namespace InputCommon::PortLock
{
constexpr int NUM_PORTS = 4;

// Identifies the physical controller behind a device. Backends that can't tell controllers apart
// fall back to the device's qualified name, which matches the way ports worked without locks.
std::string GetIdentity(const ciface::Core::Device& device);

bool IsLocked(int port);

// Locks the controller to the port, releasing it from any other port it was locked to.
void Lock(int port, const ciface::Core::Device& device);
void Unlock(int port);

// The port the controller is locked to, if any.
std::optional<int> FindPort(const ciface::Core::Device& device);

// The locked controller's qualified name as of when it was locked, e.g. "SDL/0/Pro Controller".
std::string GetLockedDeviceString(int port);

// The device a locked port should use right now: the locked controller when it's connected,
// otherwise a qualifier that matches no device, so no other controller takes the port over.
// Returns nothing for unlocked ports.
std::optional<ciface::Core::DeviceQualifier> Resolve(int port,
                                                     const ciface::Core::DeviceContainer& devices);
}  // namespace InputCommon::PortLock
