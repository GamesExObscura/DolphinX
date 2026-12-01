#include "nso/core.hpp"
#include <algorithm>
#include <cmath>

namespace nso {
namespace {
std::pair<int,int> unpack(const std::uint8_t* p) {
    return {p[0] | ((p[1]&15)<<8), (p[1]>>4) | (p[2]<<4)};
}
float axis(int raw, const AxisCalibration& c) {
    const int extent = raw >= c.center ? c.high-c.center : c.center-c.low;
    return std::clamp(float(raw-c.center)/float(std::max(extent,1)), -1.0f, 1.0f);
}
std::pair<std::int16_t,std::int16_t> stick(int rx,int ry,const AxisCalibration& cx,
                                         const AxisCalibration& cy,float deadzone) {
    float x=axis(rx,cx), y=axis(ry,cy);
    const float length=std::hypot(x,y);
    if(length<=deadzone) return {std::int16_t(0),std::int16_t(0)};
    // Remove the deadzone continuously while preserving direction and diagonals.
    const float gain=(length-deadzone)/(length*(1.0f-deadzone));
    auto quantize=[](float f) { f=std::clamp(f,-1.0f,1.0f);
        return static_cast<std::int16_t>(std::lround(f*(f<0?32768.0f:32767.0f))); };
    return {quantize(x*gain),quantize(y*gain)};
}
std::uint8_t trigger(int value,int low,int high,bool click) {
    if(click) return 255;
    return static_cast<std::uint8_t>(std::clamp((value-low)*255/std::max(high-low,1),0,255));
}
}
std::optional<RawState> decode(std::span<const std::uint8_t> p,Format format) {
    if(p.size()!=63) return std::nullopt;
    RawState r;
    if(format==Format::gamecube) {
        r.buttons=p[2] | (std::uint32_t(p[3])<<8) | (std::uint32_t(p[4])<<16);
        const auto [lx,ly]=unpack(p.data()+5); const auto [rx,ry]=unpack(p.data()+8);
        r.sticks={lx,ly,rx,ry}; r.left=p[12]; r.right=p[13]; r.battery=(p[1]>>2)&15;
    } else {
        // Common report 0x05 has a different button order and trigger offsets.
        const auto a=p[4], b=p[5], c=p[6];
        if(a&0x04) r.buttons|=0x01; // B
        if(a&0x08) r.buttons|=0x02; // A
        if(a&0x01) r.buttons|=0x04; // Y
        if(a&0x02) r.buttons|=0x08; // X
        if(a&0x40) r.buttons|=0x10; // Z
        if(a&0x80) r.buttons|=0x20; // R click
        if(b&0x02) r.buttons|=0x40; // Start
        if(b&0x04) r.buttons|=0x80; // Right stick
        if(c&0x01) r.buttons|=0x0100;
        if(c&0x04) r.buttons|=0x0200;
        if(c&0x08) r.buttons|=0x0400;
        if(c&0x02) r.buttons|=0x0800;
        if(c&0x40) r.buttons|=0x1000; // ZL
        if(c&0x80) r.buttons|=0x2000; // L click
        if(b&0x01) r.buttons|=0x4000;
        if(b&0x08) r.buttons|=0x8000;
        if(b&0x10) r.buttons|=0x010000;
        if(b&0x20) r.buttons|=0x020000;
        if(b&0x40) r.buttons|=0x100000;
        const auto [lx,ly]=unpack(p.data()+10); const auto [rx,ry]=unpack(p.data()+13);
        r.sticks={lx,ly,rx,ry}; r.left=p[60]; r.right=p[61];
    }
    return r;
}
bool is_gamecube_advertisement(std::uint16_t company,std::span<const std::uint8_t> p) {
    // Windows separates the two-byte company ID from the manufacturer payload.
    return company==0x0553 && p.size()>=7 && p[3]==0x7e && p[4]==0x05 && p[5]==0x73 && p[6]==0x20;
}
XboxState map(const RawState& r,const Calibration& c) {
    XboxState s; const auto b=r.buttons;
    auto bind=[&](bool pressed,std::uint16_t mask) { if(pressed) s.buttons|=mask; };
    bind(b&0x02,0x1000); bind(b&0x01,0x2000); // Match Nintendo A/B/X/Y labels.
    bind(b&0x08,0x4000); bind(b&0x04,0x8000);
    bind(b&0x0800,0x0001); bind(b&0x0100,0x0002);
    bind(b&0x0400,0x0004); bind(b&0x0200,0x0008);
    bind(b&0x40,0x0010); bind(b&(0x4000|0x020000|0x100000),0x0020);
    bind(b&0x010000,0x0400); // Home -> Guide.
    const bool lc=(b&(std::uint32_t(c.left_click)<<8))!=0;
    const bool rc=(b&c.right_click)!=0;
    const auto left_z=std::uint32_t(c.left_click==0x20?0x10:0x20)<<8;
    const auto right_z=c.right_click==0x20?0x10:0x20;
    bind(b&left_z,0x0100); bind(b&right_z,0x0200);
    // Preserve analog travel AND the mechanical clicks for Dolphin.
    bind(lc || (b&0x8000),0x0040); bind(rc || (b&0x80),0x0080);
    s.left=trigger(r.left,c.left_min,c.left_max,lc);
    s.right=trigger(r.right,c.right_min,c.right_max,rc);
    const auto l=stick(r.sticks[0],r.sticks[1],c.axes[0],c.axes[1],c.deadzone);
    const auto rt=stick(r.sticks[2],r.sticks[3],c.axes[2],c.axes[3],c.deadzone);
    s.lx=l.first; s.ly=l.second; s.rx=rt.first; s.ry=rt.second;
    return s;
}
std::array<std::uint8_t,12> rumble_command(bool on) {
    return {0x0a,0x91,0x01,0x02,0x00,0x04,0x00,0x00,std::uint8_t(on),0,0,0};
}
std::array<std::uint8_t,21> direct_rumble(std::uint8_t sequence,bool on) {
    std::array<std::uint8_t,21> p{}; p[1]=0x50|(sequence&15); p[2]=std::uint8_t(on); return p;
}
}
