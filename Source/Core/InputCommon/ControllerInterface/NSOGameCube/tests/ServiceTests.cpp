// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#include "InputCommon/ControllerInterface/NSOGameCube/NSOGameCube.h"
#include "InputCommon/ControllerInterface/NSOGameCube/Bridge/config.hpp"
#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "Common/FileUtil.h"
#include <Windows.h>
#include <filesystem>
#include <iostream>
namespace NSO = ciface::NSOGameCube;
int main()
{
  try
  {
    // Fake addresses cannot select a real controller. This runs the actual service,
    // persistence and worker cancellation, without initializing other input backends.
    const auto directory = std::filesystem::current_path() /
        ("nso-service-fixture-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    File::SetUserPath(D_CONFIG_IDX, directory.string() + "/");
    auto backend = NSO::CreateInputBackend(&g_controller_interface);
    std::array<std::string, 4> identities;
    for (int id = 0; id < 4; ++id)
    {
      BridgeConfig config; config.address = 0x112233445501ULL + id;
      config.calibration.left_min = 21 + id;
      const auto path = directory / ("source" + std::to_string(id) + ".ini");
      save_config(path, config); NSO::ImportBridgeSettings(path.string());
      const auto status = NSO::GetStatus();
      if (status.controllers[id].id != id || status.controllers[id].address.empty())
        throw std::runtime_error("Actual service failed to reserve a permanent ID");
      identities[id] = status.controllers[id].address;
    }
    // Existing-controller imports update calibration, never its ID or any partner.
    BridgeConfig replacement; replacement.address = 0x112233445503ULL;
    replacement.calibration.left_min = 11;
    const auto import_path = directory / "updated.ini";
    save_config(import_path, replacement); NSO::ImportBridgeSettings(import_path.string());
    const auto saved = load_config(directory / "NSOGameCube/Controller3.ini");
    if (saved.address != replacement.address || saved.calibration.left_min != 11)
      throw std::runtime_error("Existing-controller calibration import was lost");
    replacement.address = 0x112233445505ULL;
    save_config(import_path, replacement);
    bool rejected = false;
    try { NSO::ImportBridgeSettings(import_path.string()); }
    catch (const std::exception&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Fifth controller replaced a permanent ID");
    backend.reset();
    backend = NSO::CreateInputBackend(&g_controller_interface);
    for (int id = 3; id >= 0; --id)
      if (NSO::GetStatus().controllers[id].address != identities[id])
        throw std::runtime_error("Actual service changed controller IDs after restart");
    backend.reset();
    std::cout << "PASS: actual native service, four persistent IDs, re-imported calibration, fifth-device rejection, restart persistence and worker shutdown (fake controller addresses; no real connections).\n";
    return 0;
  }
  catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
