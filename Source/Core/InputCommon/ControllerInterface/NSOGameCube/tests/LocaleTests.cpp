// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#include "InputCommon/ControllerInterface/NSOGameCube/Bridge/config.hpp"
#include "InputCommon/ControllerInterface/NSOGameCube/Settings.h"
#include <Windows.h>
#include <fstream>
#include <iostream>
#include <locale>
namespace {
int checks=0;
void require(bool v,const char* why){++checks;if(!v)throw std::runtime_error(why);}
struct Punctuation:std::numpunct<char>{
    char thousands,decimal;
    Punctuation(char t,char d):thousands(t),decimal(d){}
    char do_thousands_sep()const override{return thousands;}
    char do_decimal_point()const override{return decimal;}
    std::string do_grouping()const override{return "\3";}
};
struct RestoreLocale{std::locale old=std::locale();~RestoreLocale(){std::locale::global(old);}};
std::string read(const std::filesystem::path& p){std::ifstream f(p);return {std::istreambuf_iterator<char>(f),{}};}
void tests(){
    const auto folder=std::filesystem::current_path()/("nso-locale-test-"+std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(folder);
    const auto file=folder/"controller.ini";
    BridgeConfig config;config.address=0x112233445501;config.calibration.axes[0].center=2051;
    for(const auto punctuation:{std::pair{',','.'},std::pair{'.',','}}){
        RestoreLocale restore;
        std::locale::global(std::locale(std::locale::classic(),new Punctuation(punctuation.first,punctuation.second)));
        // Reproduce the exact old writer behavior, including hex address grouping.
        {std::ofstream f(file);f<<"address="<<std::hex<<config.address<<std::dec
          <<"\naxis0_center="<<2051<<"\naxis0_high="<<4095<<"\ndeadzone="<<.04f<<'\n';}
        bool legacy=false;auto loaded=load_config(file,&legacy);
        require(legacy&&loaded.address==config.address,"legacy grouped address was lost");
        require(loaded.calibration.axes[0].center==2051&&loaded.calibration.axes[0].high==4095,"legacy calibration was lost");
        require(loaded.calibration.deadzone==.04f,"locale decimal point was misread");
        save_config(file,loaded);const auto text=read(file);
        require(text.find("address=112233445501\n")!=std::string::npos,"new writer still groups the address");
        require(text.find("axis0_center=2051\n")!=std::string::npos,"new writer still groups calibration");
        require(text.find("deadzone=0.04\n")!=std::string::npos,"new writer depends on decimal locale");
        legacy=true;require(load_config(file,&legacy).address==config.address&&!legacy,"canonical restart round trip");
        const auto preference=folder/"Bridge.ini";
        ciface::NSOGameCube::SaveEnabled(preference,true);
        require(ciface::NSOGameCube::LoadEnabled(preference)==true,"ON preference did not persist");
        ciface::NSOGameCube::SaveEnabled(preference,false);
        require(ciface::NSOGameCube::LoadEnabled(preference)==false,"OFF preference did not persist");
    }
    for(const char* bad:{"address=11,22,33,44,55,01","axis0_high=40,95","left_max=2,3,0","deadzone=0.0.4","address=112,233,445,50x"}){
        {std::ofstream f(file);f<<bad<<'\n';}
        bool rejected=false;try{load_config(file);}catch(const std::exception&){rejected=true;}
        require(rejected,"ambiguous/corrupt numeric grouping accepted");
    }
}
}
int main(int argc,char** argv){try{
    if(argc==3&&std::string_view(argv[1])=="--check-config"){
        bool legacy=false;const auto c=load_config(std::filesystem::path(argv[2]),&legacy);
        require(c.address!=0,"saved controller address is missing");
        std::cout<<"PASS: saved controller and calibration parse correctly; legacy numeric grouping="<<legacy<<" (identity omitted).\n";return 0;
    }
    tests();std::cout<<checks<<" locale-independent settings/restart checks passed, including recovery of grouped addresses/calibration and ON/OFF preference persistence.\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
