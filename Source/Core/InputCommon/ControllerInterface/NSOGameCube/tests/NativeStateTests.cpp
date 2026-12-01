#include "InputCommon/ControllerInterface/NSOGameCube/NativeState.h"
#include "InputCommon/ControllerInterface/NSOGameCube/Bridge/config.hpp"
#include <fstream>
#include <iostream>
using namespace ciface::NSOGameCube;
namespace {
int checks=0;
void require(bool value,const char* why){++checks;if(!value)throw std::runtime_error(why);}
template<class F>void rejects(F&& f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}require(failed,"invalid registry accepted");}
const InputSpec& named(const char* name){for(const auto& spec:INPUTS)if(std::string(spec.name)==name)return spec;throw std::runtime_error("mapping input missing");}
void ids(){
  std::array<std::uint64_t,4> registry{};
  const std::array<std::uint64_t,4> pads{0x112233445501,0x112233445502,0x112233445503,0x112233445504};
  for(int id=0;id<4;++id){require(FindOrAllocateId(registry,pads[id])==id,"new controller ID");registry[id]=pads[id];}
  ValidateIds(registry);
  // Every connection permutation must preserve all four registrations.
  std::array<int,4> order{0,1,2,3};
  do{for(int id:order)require(FindOrAllocateId(registry,pads[id])==id,"ID changed with reconnect order");}while(std::next_permutation(order.begin(),order.end()));
  require(!FindOrAllocateId(registry,0x112233445505),"fifth controller replaced an ID");
  rejects([&]{FindOrAllocateId(registry,0);});
  auto duplicate=registry;duplicate[3]=duplicate[0];rejects([&]{ValidateIds(duplicate);});
  std::array<BridgeConfig,4> configs;
  for(int id=0;id<4;++id){configs[id].address=pads[id];configs[id].calibration.axes[0].center=2048+id;
    const auto path=std::filesystem::current_path()/("nso-native-test-"+std::to_string(id)+".ini");save_config(path,configs[id]);
    const auto loaded=load_config(path);require(loaded.address==pads[id]&&loaded.calibration.axes[0].center==2048+id,"per-controller settings round trip");std::filesystem::remove(path);}
}
void input_and_motor(){
  nso::Calibration calibration;
  for(int left=0;left<256;++left)for(int right=0;right<256;++right){
    nso::RawState raw;raw.left=std::uint8_t(left);raw.right=std::uint8_t(right);
    auto mapped=nso::map(raw,calibration);
    require(InputValue(mapped,raw,named("L-Analog"))==mapped.left/255.0,"native L analog");
    require(InputValue(mapped,raw,named("R-Analog"))==mapped.right/255.0,"native R analog");
    require(InputValue(mapped,raw,named("L"))==0&&InputValue(mapped,raw,named("R"))==0,"analog synthesized a click");
  }
  for(int left=0;left<4;++left)for(int right=0;right<4;++right){
    nso::RawState raw;raw.buttons=((left&1)?0x1000:0)|((left&2)?0x2000:0)|((right&1)?0x10:0)|((right&2)?0x20:0);
    const auto mapped=nso::map(raw,calibration);
    require(InputValue(mapped,raw,named("L"))==double(bool(left&1)),"L click swapped");
    require(InputValue(mapped,raw,named("R"))==double(bool(right&1)),"R click swapped");
    require(InputValue(mapped,raw,named("ZL"))==double(bool(left&2)),"ZL swapped");
    require(InputValue(mapped,raw,named("Z"))==double(bool(right&2)),"Z swapped");
  }
  std::array<BridgeState,4> states;
  for(int target=0;target<4;++target){
    SetMotor(states[target],1.0);
    for(int other=0;other<4;++other)require(states[other].large_motor==(other==target?255:0),"rumble leaked to another controller");
    SetMotor(states[target],0.0);
  }
  states[2].disconnected=true;SetMotor(states[2],1);require(states[2].large_motor==0,"disconnected controller accepted motor output");
  require(nso::rumble_command(true)[8]==1&&nso::rumble_command(false)[8]==0,"verified motor packets changed");
}
}
int main(){try{ids();input_and_motor();std::cout<<checks<<" native NSO checks passed: all reconnect orders, per-device persistence, exhaustive triggers, separate clicks and four isolated motor channels.\n";return 0;}catch(const std::exception& e){std::cerr<<"Check "<<checks<<": "<<e.what()<<'\n';return 1;}}
