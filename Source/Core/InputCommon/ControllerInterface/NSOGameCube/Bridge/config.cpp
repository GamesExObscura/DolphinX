#include "config.hpp"
#include <Windows.h>
#include <charconv>
#include <cmath>
#include <fstream>
#include <locale>
#include <map>
#include <stdexcept>

namespace {
std::string trim(std::string s) {
    const auto first=s.find_first_not_of(" \t\r\n");
    if(first==std::string::npos) return {};
    return s.substr(first,s.find_last_not_of(" \t\r\n")-first+1);
}
// Old Dolphin builds inherited its global locale when saving these files.
// Recover only well-formed groups of three, rather than stripping punctuation
// indiscriminately and potentially changing a controller's physical identity.
std::string ungroup(std::string value,bool& legacy) {
    for(const char separator:{',','.',' ','\xa0'}) {
        if(value.find(separator)==std::string::npos) continue;
        std::size_t begin=(value[0]=='-'||value[0]=='+')?1:0;
        std::string result=value.substr(0,begin);
        bool first=true;
        for(;;) {
            const auto end=value.find(separator,begin);
            const auto count=(end==std::string::npos?value.size():end)-begin;
            if(count==0 || (first?(count>3):(count!=3)))
                throw std::runtime_error("Invalid numeric grouping in NSO settings.");
            const auto part=value.substr(begin,count);
            if(part.find_first_not_of("0123456789abcdefABCDEF")!=std::string::npos)
                throw std::runtime_error("Invalid numeric grouping in NSO settings.");
            result+=part;
            if(end==std::string::npos) break;
            begin=end+1; first=false;
        }
        value=std::move(result);legacy=true;
    }
    return value;
}
template<class T> T number(std::string value,int base,bool& legacy,const std::string& key) {
    if(base==16&&value.size()>2&&value[0]=='0'&&(value[1]=='x'||value[1]=='X')) value.erase(0,2);
    value=ungroup(std::move(value),legacy);
    if(!value.empty()&&value[0]=='+') value.erase(0,1);
    T result{};
    const auto r=std::from_chars(value.data(),value.data()+value.size(),result,base);
    if(r.ec!=std::errc{}||r.ptr!=value.data()+value.size()) throw std::runtime_error("Bad NSO setting: "+key);
    return result;
}
void validate(const BridgeConfig& c) {
    for(const auto& a:c.calibration.axes)
        if(a.low<0||a.high>4095||a.center<=a.low||a.center>=a.high)
            throw std::runtime_error("Invalid stick calibration (need 0 <= low < center < high <= 4095).");
    const auto& k=c.calibration;
    if(k.left_min<0||k.right_min<0||k.left_max>255||k.right_max>255||k.left_min>=k.left_max||k.right_min>=k.right_max)
        throw std::runtime_error("Invalid trigger calibration (need 0 <= min < max <= 255).");
    if(!std::isfinite(k.deadzone)||k.deadzone<0||k.deadzone>0.5f) throw std::runtime_error("Deadzone must be between 0 and 0.5.");
    if((k.left_click!=16&&k.left_click!=32)||(k.right_click!=16&&k.right_click!=32)) throw std::runtime_error("Click masks must be 16 or 32.");
    if(c.address>0xffffffffffffULL) throw std::runtime_error("Bluetooth address exceeds 48 bits.");
}
}
BridgeConfig load_config(const std::filesystem::path& path,bool* legacy_format) {
    if(legacy_format) *legacy_format=false;
    BridgeConfig c;
    if(!std::filesystem::exists(path)) return c;
    std::ifstream f(path);f.imbue(std::locale::classic());
    if(!f) throw std::runtime_error("Cannot read NSO settings file.");
    std::map<std::string,std::string> kv;std::string line;
    while(std::getline(f,line)) {
        const auto comment=line.find('#');if(comment!=std::string::npos) line.resize(comment);
        const auto eq=line.find('=');if(eq==std::string::npos) continue;
        const auto key=trim(line.substr(0,eq));if(!key.empty()) kv[key]=trim(line.substr(eq+1));
    }
    bool legacy=false;
    const auto integer=[&](const std::string& key,int& v){if(kv.contains(key)) v=number<int>(kv[key],10,legacy,key);};
    for(int i=0;i<4;++i) {
        const auto p="axis"+std::to_string(i)+"_";
        integer(p+"low",c.calibration.axes[i].low);integer(p+"center",c.calibration.axes[i].center);integer(p+"high",c.calibration.axes[i].high);
    }
    integer("left_min",c.calibration.left_min);integer("left_max",c.calibration.left_max);
    integer("right_min",c.calibration.right_min);integer("right_max",c.calibration.right_max);
    int lc=c.calibration.left_click,rc=c.calibration.right_click,mode=0,automatic=1,monitor=0;
    integer("left_click_mask",lc);integer("right_click_mask",rc);integer("direct_rumble",mode);
    integer("auto_connect",automatic);integer("monitor_output",monitor);
    if((lc!=16&&lc!=32)||(rc!=16&&rc!=32)||(mode!=0&&mode!=1)||(automatic!=0&&automatic!=1)||(monitor!=0&&monitor!=1))
        throw std::runtime_error("Invalid NSO rumble, click or output setting.");
    c.calibration.left_click=static_cast<std::uint8_t>(lc);c.calibration.right_click=static_cast<std::uint8_t>(rc);
    c.direct_rumble=mode!=0;c.auto_connect=automatic!=0;c.monitor_output=monitor!=0;
    if(kv.contains("deadzone")) {
        auto value=kv["deadzone"];
        if(value.find(',')!=std::string::npos&&value.find('.')==std::string::npos&&value.find(',')==value.rfind(',')) {
            value[value.find(',')]='.';legacy=true;
        }
        const auto parsed=std::from_chars(value.data(),value.data()+value.size(),c.calibration.deadzone);
        if(parsed.ec!=std::errc{}||parsed.ptr!=value.data()+value.size()) throw std::runtime_error("Bad NSO deadzone.");
    }
    if(kv.contains("address")) c.address=number<std::uint64_t>(kv["address"],16,legacy,"address");
    validate(c);if(legacy_format) *legacy_format=legacy;return c;
}
void save_config(const std::filesystem::path& path,const BridgeConfig& c) {
    validate(c);auto temp=path;temp+=".tmp";
    std::ofstream f(temp,std::ios::trunc);f.imbue(std::locale::classic());
    if(!f) throw std::runtime_error("Cannot save NSO controller settings in Dolphin's user folder.");
    f<<"# NSO GameCube - locale-independent controller calibration\naddress="<<std::hex<<c.address<<std::dec<<'\n';
    for(int i=0;i<4;++i) {const auto& a=c.calibration.axes[i];
        f<<"axis"<<i<<"_low="<<a.low<<"\naxis"<<i<<"_center="<<a.center<<"\naxis"<<i<<"_high="<<a.high<<'\n';}
    const auto& k=c.calibration;
    f<<"left_min="<<k.left_min<<"\nleft_max="<<k.left_max<<"\nright_min="<<k.right_min<<"\nright_max="<<k.right_max
     <<"\ndeadzone="<<k.deadzone<<"\nleft_click_mask="<<int(k.left_click)<<"\nright_click_mask="<<int(k.right_click)
     <<"\ndirect_rumble="<<c.direct_rumble<<"\nauto_connect="<<c.auto_connect<<"\nmonitor_output="<<c.monitor_output<<'\n';
    f.close();if(!f) throw std::runtime_error("Could not finish saving NSO controller settings.");
    if(!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Could not replace NSO controller settings (Windows error "+std::to_string(GetLastError())+").");
}
