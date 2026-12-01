#pragma once
#include "nso/core.hpp"
#include <filesystem>
#include <string>
struct BridgeConfig {
    nso::Calibration calibration;
    std::uint64_t address{};
    bool direct_rumble=false;
    bool auto_connect=true;
    bool monitor_output=false;
};
BridgeConfig load_config(const std::filesystem::path& path,bool* legacy_format=nullptr);
void save_config(const std::filesystem::path& path,const BridgeConfig& config);
