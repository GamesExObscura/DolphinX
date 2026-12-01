// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#include "InputCommon/ControllerInterface/NSOGameCube/Settings.h"
#include <Windows.h>
#include <fstream>
#include <locale>
#include <stdexcept>
namespace ciface::NSOGameCube {
std::optional<bool> LoadEnabled(const std::filesystem::path& file) {
    if(!std::filesystem::exists(file)) return {};
    std::ifstream f(file);f.imbue(std::locale::classic());
    if(!f) throw std::runtime_error("Cannot read the saved NSO enable setting.");
    std::string line;
    while(std::getline(f,line)) {
        if(!line.empty()&&line.back()=='\r') line.pop_back();
        if(line=="enabled=1") return true;
        if(line=="enabled=0") return false;
    }
    throw std::runtime_error("Invalid saved NSO enable setting; choose the checkbox state to save it again.");
}
void SaveEnabled(const std::filesystem::path& file,bool enabled) {
    std::filesystem::create_directories(file.parent_path());
    auto temp=file;temp+=".tmp";
    std::ofstream f(temp,std::ios::trunc);f.imbue(std::locale::classic());
    if(!f) throw std::runtime_error("Cannot save the NSO enable setting in Dolphin's user folder.");
    f<<"# NSO support preference; controller identities and keys are stored separately\nenabled="<<(enabled?1:0)<<'\n';
    f.close();if(!f) throw std::runtime_error("Could not finish saving the NSO enable setting.");
    if(!MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Could not replace the NSO enable setting.");
}
}
