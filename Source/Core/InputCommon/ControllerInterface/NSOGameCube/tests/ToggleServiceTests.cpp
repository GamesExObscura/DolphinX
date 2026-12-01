// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#include "InputCommon/ControllerInterface/NSOGameCube/NSOGameCube.h"
#include "InputCommon/ControllerInterface/NSOGameCube/Bridge/config.hpp"
#include "InputCommon/ControllerInterface/NSOGameCube/Bridge/pairing.hpp"
#include "InputCommon/ControllerInterface/NSOGameCube/Settings.h"
#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "Common/FileUtil.h"
#include <Windows.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <locale>
#include <thread>
namespace NSO=ciface::NSOGameCube;
using namespace std::chrono_literals;
namespace {
void require(bool b,const char* message){if(!b)throw std::runtime_error(message);}
template<class F>void until(F predicate){const auto end=std::chrono::steady_clock::now()+4s;while(!predicate()){if(std::chrono::steady_clock::now()>end)throw std::runtime_error("Lifecycle test timed out");std::this_thread::sleep_for(10ms);}}
std::string bytes(const std::filesystem::path& p){std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
struct Grouped:std::numpunct<char>{char do_thousands_sep()const override{return ',';}std::string do_grouping()const override{return "\3";}};
void tests(){
    const auto folder=std::filesystem::current_path()/("nso-toggle-service-"+std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(folder/"NSOGameCube");
    File::SetUserPath(D_CONFIG_IDX,folder.string()+"/");
    auto previous=std::locale::global(std::locale(std::locale::classic(),new Grouped));
    for(int id=0;id<4;++id){
        const auto path=folder/"NSOGameCube"/("Controller"+std::to_string(id+1)+".ini");
        std::ofstream f(path);f<<"address="<<std::hex<<(0x112233445501ULL+id)<<std::dec
            <<"\naxis0_center="<<(2048+id)<<"\naxis0_high="<<4095<<"\ndeadzone=0.04\n";
    }
    std::locale::global(previous);
    const auto keyfile=folder/"NSOGameCube/Controller1.ini.pairing";
    nso::PairingRecord pairing;pairing.controller=0x112233445501;pairing.host=0xaabbccddee11;pairing.committed=true;pairing.key[0]=42;
    nso::save_pairing(keyfile,pairing);const auto protected_before=bytes(keyfile);
    std::atomic_int scans=0;
    const NSO::DiscoveryScanner scan=[&](int,const std::atomic_bool& stop,bool,std::uint64_t){
        ++scans;for(int i=0;i<5&&!stop;++i)std::this_thread::sleep_for(2ms);
        return std::vector<std::uint64_t>{};
    };
    auto backend=NSO::CreateInputBackend(&g_controller_interface,scan);
    require(NSO::GetStatus().enabled,"Existing controller installation was not enabled on migration");
    for(int id=0;id<4;++id){
        const auto info=NSO::GetStatus().controllers[id];
        require(info.id==id&&!info.address.empty(),"Locale recovery changed or lost a permanent controller ID");
        const auto path=folder/"NSOGameCube"/("Controller"+std::to_string(id+1)+".ini");
        bool legacy=true;const auto cfg=load_config(path,&legacy);
        require(!legacy&&cfg.address==0x112233445501ULL+id&&cfg.calibration.axes[0].center==2048+id,"Controller migration lost calibration or remained locale-dependent");
        auto backup=path;backup+=".pre-locale-fix.bak";require(std::filesystem::exists(backup),"Legacy file was not backed up");
    }
    require(NSO::GetStatus().controllers[0].registered,"Saved registration is incorrectly reported as lost while asleep");
    backend->PopulateDevices();until([&]{return scans.load()>0&&NSO::GetStatus().active;});
    NSO::SetEnabled(false);until([&]{return !NSO::GetStatus().active&&!NSO::GetStatus().scanning;});
    const auto stopped=scans.load();std::this_thread::sleep_for(100ms);
    require(scans==stopped,"Unchecked bridge continues scanning");
    require(NSO::LoadEnabled(folder/"NSOGameCube/Bridge.ini")==false,"OFF checkbox was not saved immediately");
    require(bytes(keyfile)==protected_before,"Turning off or migration changed the protected pairing key");
    backend.reset();backend=NSO::CreateInputBackend(&g_controller_interface,scan);
    require(!NSO::GetStatus().enabled,"OFF state was lost on restart");
    backend->PopulateDevices();std::this_thread::sleep_for(100ms);require(scans==stopped,"Disabled restart starts Bluetooth discovery");
    NSO::SetEnabled(true);until([&]{return NSO::GetStatus().active&&scans>stopped;});
    backend.reset();backend=NSO::CreateInputBackend(&g_controller_interface,scan);
    require(NSO::GetStatus().enabled,"ON state was lost when the previous service shut down");
    require(NSO::GetStatus().controllers[0].registered,"Restart lost a persisted pairing record");
    // Rapid toggles must settle to the final state without stranding stopped workers.
    backend->PopulateDevices();for(int i=0;i<6;++i){NSO::SetEnabled(false);NSO::SetEnabled(true);}
    until([&]{return NSO::GetStatus().active;});NSO::SetEnabled(false);until([&]{return !NSO::GetStatus().active;});
    require(bytes(keyfile)==protected_before,"Repeated toggles changed the protected pairing record");
    backend.reset();
    // A brand-new installation discovers automatically from its checkbox alone.
    const auto fresh=folder/"fresh";std::filesystem::create_directories(fresh);File::SetUserPath(D_CONFIG_IDX,fresh.string()+"/");
    const NSO::DiscoveryScanner discover=[](int,const std::atomic_bool& stop,bool,std::uint64_t target){
        for(int i=0;i<5&&!stop;++i)std::this_thread::sleep_for(2ms);
        return target||stop?std::vector<std::uint64_t>{}:std::vector<std::uint64_t>{0x223344556601};
    };
    backend=NSO::CreateInputBackend(&g_controller_interface,discover);backend->PopulateDevices();
    require(!NSO::GetStatus().enabled,"New installation unexpectedly enabled itself");
    NSO::SetEnabled(true);until([&]{return !NSO::GetStatus().controllers[0].address.empty();});
    require(load_config(fresh/"NSOGameCube/Controller1.ini").address==0x223344556601,"Automatic discovery did not save the controller identity");
    backend.reset();backend=NSO::CreateInputBackend(&g_controller_interface,discover);
    require(NSO::GetStatus().enabled&&!NSO::GetStatus().controllers[0].address.empty(),"Newly discovered controller or enabled preference vanished on restart");
    backend.reset();
}
}
int main(int argc,char** argv){try{
    if(argc==3&&std::string_view(argv[1])=="--repair-profile"){
        File::SetUserPath(D_CONFIG_IDX,std::string(argv[2])+"/");
        auto backend=NSO::CreateInputBackend(&g_controller_interface);const auto state=NSO::GetStatus();
        int saved=0,registered=0;for(const auto& pad:state.controllers){saved+=!pad.address.empty();registered+=pad.registered;}
        require(saved>0,"No saved controller could be recovered");
        std::cout<<"Recovered saved controllers="<<saved<<", readable committed pairing records="<<registered<<", enabled="<<state.enabled<<"; no Bluetooth connection attempted.\n";
        return 0;
    }
    tests();std::cout<<"PASS: actual service restores locale-damaged controllers, preserves pairing bytes, persists ON/OFF across restarts, stops scanning when disabled, handles rapid toggles and discovers new controllers automatically (fake radio IO).\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
