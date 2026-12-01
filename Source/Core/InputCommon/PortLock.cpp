// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "InputCommon/PortLock.h"

#include <array>
#include <memory>
#include <vector>

#include <fmt/format.h>

#include "Common/Config/Config.h"
#include "Common/StringUtil.h"

namespace InputCommon::PortLock
{
namespace
{
using ciface::Core::Device;
using ciface::Core::DeviceContainer;
using ciface::Core::DeviceQualifier;

// Physical identities are "source|serial|path". Fallback identities are plain qualified names,
// which never contain the separator.
constexpr char SEPARATOR = '|';

const std::array<Config::Info<std::string>, NUM_PORTS> LOCK_IDENTITY{
    Config::Info<std::string>{{Config::System::Main, "PortLocks", "GCPort1"}, ""},
    Config::Info<std::string>{{Config::System::Main, "PortLocks", "GCPort2"}, ""},
    Config::Info<std::string>{{Config::System::Main, "PortLocks", "GCPort3"}, ""},
    Config::Info<std::string>{{Config::System::Main, "PortLocks", "GCPort4"}, ""},
};

const std::array<Config::Info<std::string>, NUM_PORTS> LOCK_DEVICE_STRING{
    Config::Info<std::string>{{Config::System::Main, "PortLocks", "GCPort1Device"}, ""},
    Config::Info<std::string>{{Config::System::Main, "PortLocks", "GCPort2Device"}, ""},
    Config::Info<std::string>{{Config::System::Main, "PortLocks", "GCPort3Device"}, ""},
    Config::Info<std::string>{{Config::System::Main, "PortLocks", "GCPort4Device"}, ""},
};

bool IsValidPort(int port)
{
  return port >= 0 && port < NUM_PORTS;
}

DeviceQualifier QualifierFor(const Device& device)
{
  DeviceQualifier devq;
  devq.FromDevice(&device);
  return devq;
}

// Returns the only device matching the predicate, or nullptr when none or several match.
template <typename Predicate>
std::shared_ptr<Device> FindUnique(const std::vector<std::shared_ptr<Device>>& devices,
                                   Predicate predicate)
{
  std::shared_ptr<Device> found;
  for (const auto& device : devices)
  {
    if (!predicate(*device))
      continue;
    if (found)
      return nullptr;
    found = device;
  }
  return found;
}
}  // namespace

std::string GetIdentity(const Device& device)
{
  const Device::PhysicalId id = device.GetPhysicalId();
  if (id.serial.empty() && id.path.empty())
    return device.GetQualifiedName();

  return fmt::format("{}{}{}{}{}", device.GetSource(), SEPARATOR, id.serial, SEPARATOR, id.path);
}

bool IsLocked(int port)
{
  return IsValidPort(port) && !Config::Get(LOCK_IDENTITY[port]).empty();
}

void Lock(int port, const Device& device)
{
  if (!IsValidPort(port))
    return;

  if (const std::optional<int> other_port = FindPort(device); other_port && *other_port != port)
    Unlock(*other_port);

  Config::SetBase(LOCK_IDENTITY[port], GetIdentity(device));
  Config::SetBase(LOCK_DEVICE_STRING[port], device.GetQualifiedName());
}

void Unlock(int port)
{
  if (!IsValidPort(port))
    return;

  Config::SetBase(LOCK_IDENTITY[port], std::string());
  Config::SetBase(LOCK_DEVICE_STRING[port], std::string());
}

std::optional<int> FindPort(const Device& device)
{
  const std::string identity = GetIdentity(device);
  for (int port = 0; port < NUM_PORTS; ++port)
  {
    if (Config::Get(LOCK_IDENTITY[port]) == identity)
      return port;
  }
  return std::nullopt;
}

std::string GetLockedDeviceString(int port)
{
  return IsValidPort(port) ? Config::Get(LOCK_DEVICE_STRING[port]) : std::string();
}

std::optional<DeviceQualifier> Resolve(int port, const DeviceContainer& devices)
{
  if (!IsLocked(port))
    return std::nullopt;

  const std::string identity = Config::Get(LOCK_IDENTITY[port]);
  const auto all_devices = devices.GetAllDevices();

  for (const auto& device : all_devices)
  {
    if (GetIdentity(*device) == identity)
      return QualifierFor(*device);
  }

  // Not an exact match: the controller may have moved to another USB port or switched between
  // USB and Bluetooth. Accept a serial or path match as long as it can't be confused with another.
  if (const auto parts = SplitStringIntoArray<3>(identity, SEPARATOR))
  {
    const auto [source, serial, path] = *parts;

    if (!serial.empty())
    {
      if (const auto device = FindUnique(all_devices, [&](const Device& d) {
            return d.GetSource() == source && d.GetPhysicalId().serial == serial;
          }))
      {
        return QualifierFor(*device);
      }
    }

    if (!path.empty())
    {
      if (const auto device = FindUnique(all_devices, [&](const Device& d) {
            return d.GetSource() == source && d.GetPhysicalId().path == path;
          }))
      {
        return QualifierFor(*device);
      }
    }
  }

  // Not connected. Park the port on the controller's source and name with no ID, which no device
  // matches, so the port stays idle instead of following whichever controller gets its old ID.
  DeviceQualifier parked;
  parked.FromString(Config::Get(LOCK_DEVICE_STRING[port]));
  parked.cid = -1;
  return parked;
}
}  // namespace InputCommon::PortLock
