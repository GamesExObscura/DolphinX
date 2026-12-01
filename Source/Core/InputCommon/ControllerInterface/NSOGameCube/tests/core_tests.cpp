#include "nso/core.hpp"
#include "config.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

int checks=0;
void require(bool condition,const char* reason) { ++checks; if(!condition) throw std::runtime_error(reason); }
void packed(std::uint8_t* p,int x,int y) { p[0]=std::uint8_t(x); p[1]=std::uint8_t((x>>8)|((y&15)<<4)); p[2]=std::uint8_t(y>>4); }
void protocol() {
    std::array<std::uint8_t,63> report{};
    report[0]=0x30; // A counter value, NOT a Switch 1 report ID.
    report[1]=0x24; report[2]=0x02; report[3]=0x08; report[4]=0x10;
    packed(report.data()+5,0x123,0xabc); packed(report.data()+8,4095,0);
    report[12]=101; report[13]=187;
    const auto decoded=nso::decode(report,nso::Format::gamecube);
    require(decoded.has_value(),"valid report rejected"); const auto r=*decoded;
    require(r.sticks==std::array<int,4>{0x123,0xabc,4095,0},"packed stick axis decoding");
    require(r.left==101&&r.right==187,"analog trigger offsets");
    require(r.buttons==0x100802&&r.battery==9,"button bytes and battery");
    for(int i=0;i<63;i++) require(!nso::decode(std::span(report.data(),i),nso::Format::gamecube),"truncated packet accepted");
    std::array<std::uint8_t,64> with_id{};
    require(!nso::decode(with_id,nso::Format::gamecube),"USB report incorrectly accepted as GATT input");
    std::array<std::uint8_t,63> common{};
    common[4]=0x08; common[5]=0x02; common[6]=0x02;
    packed(common.data()+10,2048,2048); packed(common.data()+13,101,4095);
    common[60]=80; common[61]=200;
    const auto cr=nso::decode(common,nso::Format::common);
    require(cr&&cr->left==80&&cr->right==200&&cr->sticks[2]==101,"common report offsets");
    const auto m=nso::map(*cr,{});
    require((m.buttons&0x1011)==0x1011,"common face/start/D-pad translation");
    std::array<std::uint8_t,7> manufacturer{1,0,3,0x7e,5,0x73,0x20};
    require(nso::is_gamecube_advertisement(0x0553,manufacturer),"NSO advertisement identity");
    require(!nso::is_gamecube_advertisement(0x057e,manufacturer),"incorrect manufacturer company accepted");
    manufacturer[5]=0x69;
    require(!nso::is_gamecube_advertisement(0x0553,manufacturer),"Pro Controller incorrectly accepted");
}
void mapping() {
    nso::Calibration c; c.deadzone=0;
    nso::RawState r; r.left=32; r.right=32;
    require(nso::map(r,c)==nso::XboxState{},"neutral mapping drift");
    r.sticks={0,4095,4095,0}; auto s=nso::map(r,c);
    require(s.lx==-32768&&s.ly==32767&&s.rx==32767&&s.ry==-32768,"full scale or Y polarity");
    r.sticks={2048,2048,2048,2048};
    struct Button { std::uint32_t input; std::uint16_t output; };
    const std::array<Button,17> buttons{{
      {2,0x1000},{1,0x2000},{8,0x4000},{4,0x8000},
      {0x800,1},{0x100,2},{0x400,4},{0x200,8},{0x40,0x10},
      {0x2000,0x100},{0x20,0x200},{0x1000,0x40},{0x10,0x80},
      {0x10000,0x400},{0x20000,0x20},{0x100000,0x20},{0x4000,0x20}}};
    for(const auto [input,output]:buttons) { r.buttons=input;
        require(nso::map(r,c).buttons==output,"button isolation or mapping"); }
    r.buttons=0;
    for(int left=0;left<256;left++) for(int right=0;right<256;right++) {
        r.left=std::uint8_t(left); r.right=std::uint8_t(right); s=nso::map(r,c);
        require(s.left==std::clamp((left-32)*255/198,0,255),"left analog range");
        require(s.right==std::clamp((right-32)*255/198,0,255),"right analog range");
        require(s.buttons==0,"analog travel synthesized an unwanted click");
    }
    r.left=r.right=100; r.buttons=0x1000; s=nso::map(r,c);
    require(s.left==255&&s.right<255&&(s.buttons&0x40),"left trigger click lost");
    c.left_click=c.right_click=32; r.buttons=0x2020; s=nso::map(r,c);
    require(s.left==255&&s.right==255&&s.buttons==0xc0,"alternate shoulder layout calibration");
    r.buttons=0; c.deadzone=.1f; r.sticks={2050,2047,2048,2049}; s=nso::map(r,c);
    require(s.lx==0&&s.ly==0&&s.rx==0&&s.ry==0,"radial deadzone");
    r.sticks={2254,2048,2048,2048}; s=nso::map(r,c);
    require(s.lx<30,"discontinuous deadzone edge");
}
void rumble() {
    const auto off=nso::rumble_command(false),on=nso::rumble_command(true);
    require(off==std::array<std::uint8_t,12>{0xa,0x91,1,2,0,4,0,0,0,0,0,0},"stop rumble packet");
    require(on[8]==1&&on[0]==0x0a,"start rumble packet");
    const auto direct=nso::direct_rumble(31,true);
    require(direct[0]==0&&direct[1]==0x5f&&direct[2]==1&&direct[20]==0,"direct rumble sequence wrap");
}
void settings() {
    const auto file=std::filesystem::current_path()/"nso-test-settings.ini";
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code ec; std::filesystem::remove(path,ec); auto temp=path; temp+=".tmp"; std::filesystem::remove(temp,ec); } } cleanup{file};
    BridgeConfig c; c.address=0x112233445566; c.calibration.axes[0]={500,2050,3500}; c.direct_rumble=true;
    c.calibration.left_click=16; c.auto_connect=false; c.monitor_output=true;
    save_config(file,c); auto loaded=load_config(file);
    require(!loaded.auto_connect&&loaded.monitor_output&&loaded.address==c.address&&loaded.direct_rumble&&loaded.calibration.axes[0].low==500&&loaded.calibration.left_click==16,"settings round trip");
    save_config(file,c); require(load_config(file).address==c.address,"atomic settings replace");
    for(const auto* bad:{"deadzone=nan","deadzone=inf","left_max=1","axis0_center=4095","left_click_mask=272","direct_rumble=2","auto_connect=2","monitor_output=-1","address=fffffffffffff","left_min=12garbage"}) {
        {std::ofstream f(file); f<<bad<<'\n';}
        bool rejected=false; try { (void)load_config(file); } catch(const std::exception&) { rejected=true; }
        require(rejected,"invalid configuration accepted");
    }
}
void shoulder_reports() {
    // Hardware report: L/R click at bit 4; the separate ZL/Z bumper at bit 5.
    // Exercise real decoder -> mapper for both GATT input characteristics.
    for(const auto format:{nso::Format::gamecube,nso::Format::common}) {
        for(int left=0;left<4;++left) for(int right=0;right<4;++right) {
            std::array<std::uint8_t,63> packet{};
            nso::Calibration c; c.deadzone=0;
            if(format==nso::Format::gamecube) {
                packed(packet.data()+5,2048,2048); packed(packet.data()+8,2048,2048);
                packet[3]=std::uint8_t(((left&1)?0x10:0)|((left&2)?0x20:0));
                packet[2]=std::uint8_t(((right&1)?0x10:0)|((right&2)?0x20:0));
                packet[12]=packet[13]=32;
            } else {
                packed(packet.data()+10,2048,2048); packed(packet.data()+13,2048,2048);
                packet[6]=std::uint8_t(((left&1)?0x40:0)|((left&2)?0x80:0));
                packet[4]=std::uint8_t(((right&1)?0x40:0)|((right&2)?0x80:0));
                packet[60]=packet[61]=32;
            }
            const auto raw=nso::decode(packet,format);require(raw.has_value(),"shoulder report decoded");
            const auto mapped=nso::map(*raw,c);
            require(mapped.left==((left&1)?255:0)&&mapped.right==((right&1)?255:0),"Z/ZL cannot synthesize a trigger pull");
            const unsigned buttons=((left&1)?0x40:0)|((right&1)?0x80:0)|((left&2)?0x100:0)|((right&2)?0x200:0);
            require(mapped.buttons==buttons,"independent trigger clicks and bumpers survive decoding");
        }
    }
}
int main() {
    try { protocol(); mapping(); shoulder_reports(); rumble(); settings(); std::cout<<checks<<" checks passed.\n"; return 0; }
    catch(const std::exception& e) { std::cerr<<"Check "<<checks<<": "<<e.what()<<'\n'; return 1; }
}
