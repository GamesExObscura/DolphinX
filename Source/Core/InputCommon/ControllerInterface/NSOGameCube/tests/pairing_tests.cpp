#include <Windows.h>
#include "pairing.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
int checks=0;
void require(bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);}
template<class F> void rejects(F&& f,const char* why){bool failed=false;try{f();}catch(const std::exception&){failed=true;}require(failed,why);}
nso::PairKey hex(const char* s){nso::PairKey r{};for(int i=0;i<16;++i)r[i]=std::uint8_t(std::stoul(std::string(s+2*i,2),nullptr,16));return r;}
const auto a1=hex("3503e92982877124bea80c664615834b"),b1=hex("5cf6ee792cdf05e1ba2b6325c41a5f10"),
    a2=hex("6fc6df8ad8fedf15bb8c15e91f320544"),b2=hex("134c97f511b9b6dd4d86fd40f536e9ed");
constexpr std::uint64_t controller=0x98e255c21688,host=0x48f1eb3aeb81;
struct Peer {
    int step=0,random_count=0,commits=0;
    std::vector<nso::PairingRecord> saves;
    std::vector<std::uint8_t> exchange(const std::vector<std::uint8_t>& p){
        const int steps[]{1,4,2,3};require(step<4&&p.size()>=8&&p[3]==steps[step++],"pairing step order");
        require(p[0]==0x15&&p[1]==0x91&&p[2]==1&&p[4]==0&&p[5]==p.size()-8&&p[6]==0&&p[7]==0,"request envelope");
        std::vector<std::uint8_t> r{0x15,1,1,p[3],0x10,0x78,0,0,1};
        switch(p[3]){
        case 1:
            require(p==std::vector<std::uint8_t>({0x15,0x91,1,1,0,8,0,0,0,1,0x81,0xeb,0x3a,0xeb,0xf1,0x48}),"send the real host address once, little endian");
            r.insert(r.end(),{4,1,0x88,0x16,0xc2,0x55,0xe2,0x98});break;
        case 4:require(p.size()==25&&p[8]==0&&std::equal(a1.begin(),a1.end(),p.begin()+9),"random host key transmitted");r.insert(r.end(),b1.begin(),b1.end());break;
        case 2:require(p.size()==25&&p[8]==0&&std::equal(a2.begin(),a2.end(),p.begin()+9),"fresh confirmation challenge transmitted");r.insert(r.end(),b2.begin(),b2.end());break;
        case 3:
            require(p.size()==9&&p[8]==0,"finalize packet");
            require(saves.size()==1&&!saves[0].committed,"local recovery record must precede flash commit");++commits;break;
        }
        return r;
    }
    nso::PairKey random(){require(random_count<2,"unexpected reused/random key request");return random_count++?a2:a1;}
    void save(const nso::PairingRecord& r){saves.push_back(r);}
    nso::PairingRecord run(){return nso::register_host(controller,host,[&](const auto& p){return exchange(p);},[&](const auto& r){save(r);},[&]{return random();});}
};
void crypto(){
    nso::PairKey key{};for(int i=0;i<16;++i)key[i]=a1[i]^b1[i];
    require(nso::pairing_confirmation(key,a2)==b2,"published Nintendo capture must match byte order and AES");
    // NIST AES-128 single-block known answer, adapted only at protocol byte order boundary.
    auto nist_key=hex("000102030405060708090a0b0c0d0e0f"),plain=hex("00112233445566778899aabbccddeeff");
    auto cipher=hex("69c4e0d86a7b0430d8cdb78070b4c55a");
    std::reverse(nist_key.begin(),nist_key.end());std::reverse(plain.begin(),plain.end());
    require(nso::pairing_confirmation(nist_key,plain)==cipher,"NIST AES known answer");
    const auto random1=nso::pairing_random(),random2=nso::pairing_random();require(random1!=random2,"production system RNG returns new material");
}
void transaction(){
    Peer peer;const auto r=peer.run();
    require(r.committed&&r.controller==controller&&r.host==host&&peer.commits==1&&peer.saves.size()==2&&peer.saves[1]==r,"successful pairing transaction");
    for(int fail_step=1;fail_step<=4;++fail_step){
        // Corrupt every response header field, payload marker, length, and proof.
        for(int bad=-2;bad<=8;++bad){Peer p;
            rejects([&]{nso::register_host(controller,host,[&](const auto& request){auto response=p.exchange(request);
                if(p.step==fail_step){if(bad==-2)response.pop_back();else if(bad==-1)response.push_back(0);else response[bad]^=0xff;}return response;
            },[&](const auto& record){p.save(record);},[&]{return p.random();});},"malformed pairing response accepted");
            require(p.saves.empty()||fail_step==4,"invalid response persisted a key");
            require(p.commits==0||fail_step==4,"invalid response reached flash commit");
        }
    }
    for(int step=1;step<=3;++step){Peer p;
        rejects([&]{nso::register_host(controller,host,[&](const auto& request){auto response=p.exchange(request);
            if(p.step==step)response.back()^=1;return response;},[&](const auto& record){p.save(record);},[&]{return p.random();});},"identity/key/challenge mismatch accepted");
        require(p.commits==0&&p.saves.empty(),"bad identity or proof reached persistence");
    }
    {Peer p;rejects([&]{nso::register_host(controller,host,[&](const auto& request){return p.exchange(request);},[&](const auto&){throw std::runtime_error("disk full");},[&]{return p.random();});},"precommit disk failure ignored");require(p.commits==0,"controller committed without saved key");}
    {Peer p;rejects([&]{nso::register_host(controller,host,[&](const auto& request){auto r=p.exchange(request);if(request[3]==3)throw std::runtime_error("connection lost during commit");return r;},[&](const auto& record){p.save(record);},[&]{return p.random();});},"lost commit ACK accepted");require(p.saves.size()==1&&!p.saves[0].committed&&p.commits==1,"lost ACK lost recovery key");require(nso::pairing_action(p.saves[0],controller,host)==nso::PairingAction::pending,"uncertain commit can be silently rewritten");}
    {Peer p;rejects([&]{nso::register_host(controller,host,[&](const auto& request){return p.exchange(request);},[&](const auto& record){if(record.committed)throw std::runtime_error("disk full after ACK");p.save(record);},[&]{return p.random();});},"postcommit disk failure ignored");require(p.saves.size()==1&&p.commits==1&&!p.saves[0].committed,"postcommit disk failure lost pending key");}
    rejects([&]{nso::register_host(0,host,{},{});},"zero controller accepted");
    rejects([&]{nso::register_host(controller,0x1000000000000ULL,{},{});},"oversize host address accepted");
}
void persistence(){
    const auto path=std::filesystem::current_path()/std::filesystem::path("nso-pairing-test-"+std::to_string(GetCurrentProcessId())+".dat");
    struct Cleanup{std::filesystem::path p;~Cleanup(){std::error_code ec;std::filesystem::remove(p,ec);p+=".tmp";std::filesystem::remove(p,ec);}}cleanup{path};
    require(!nso::load_pairing(path),"missing pairing record");
    Peer p;auto record=p.run();record.committed=false;nso::save_pairing(path,record);
    require(nso::load_pairing(path)==record,"DPAPI pending round trip");
    record.committed=true;nso::save_pairing(path,record);require(nso::load_pairing(path)==record,"DPAPI atomic committed replace");
    {std::ifstream f(path,std::ios::binary);const std::vector<std::uint8_t> disk((std::istreambuf_iterator<char>(f)),{});
     require(std::search(disk.begin(),disk.end(),record.key.begin(),record.key.end())==disk.end(),"pairing key written in plaintext");}
    {std::fstream f(path,std::ios::binary|std::ios::in|std::ios::out);f.seekg(-1,std::ios::end);char b{};f.read(&b,1);b^=1;f.seekp(-1,std::ios::end);f.write(&b,1);}
    rejects([&]{nso::load_pairing(path);},"tampered DPAPI record accepted");
    {std::ofstream f(path,std::ios::binary|std::ios::trunc);f<<"invalid";}
    rejects([&]{nso::load_pairing(path);},"truncated pairing record accepted");
}
void lifecycle(){
    Peer p;const auto record=p.run();
    for(int i=0;i<100;++i){require(nso::pairing_action(record,controller,host)==nso::PairingAction::reuse,"reconnect must reuse committed key");require(nso::reconnect_target(controller,controller),"saved pad excluded");require(!nso::reconnect_target(controller,controller+1),"retry selected another controller");}
    require(nso::pairing_action({},controller,host)==nso::PairingAction::create,"first registration skipped");
    require(nso::pairing_action(record,controller,host+1)==nso::PairingAction::create,"changed adapter not detected");
    require(nso::pairing_action(record,controller+1,host)==nso::PairingAction::create,"different controller reused a key");
    require(!nso::reconnect_target(0,0)&&nso::reconnect_target(0,controller),"initial discovery policy");
}
}
int main(){try{crypto();transaction();persistence();lifecycle();std::cout<<checks<<" pairing/reconnect checks passed (simulated controller IO; real Windows cryptography).\n";return 0;}catch(const std::exception& e){std::cerr<<"Check "<<checks<<": "<<e.what()<<'\n';return 1;}}
