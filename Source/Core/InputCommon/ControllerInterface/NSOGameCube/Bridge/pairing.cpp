#include <Windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include "pairing.hpp"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace nso {
namespace {
void check(NTSTATUS status) { if(status<0) throw std::runtime_error("Windows pairing cryptography failed."); }
void valid_address(std::uint64_t a) { if(!a||a>0xffffffffffffULL) throw std::runtime_error("Invalid pairing Bluetooth address."); }
std::vector<std::uint8_t> reply(const PairExchange& exchange,std::uint8_t sub,std::span<const std::uint8_t> data,std::size_t size) {
    auto r=exchange(pairing_packet(sub,data));
    if(r.size()!=8+size || r[0]!=0x15 || r[1]!=1 || r[2]!=1 || r[3]!=sub ||
       r[4]!=0x10 || r[5]!=0x78 || r[6]!=0 || r[7]!=0 || r[8]!=1)
        throw std::runtime_error("Pairing response rejected (step "+std::to_string(sub)+"). No successful pairing was assumed.");
    return {r.begin()+8,r.end()};
}
void append_address(std::vector<std::uint8_t>& data,std::uint64_t address) {
    for(int i=0;i<6;++i) data.push_back(std::uint8_t(address>>(8*i)));
}
std::uint64_t read64(const std::uint8_t* p) {
    std::uint64_t a=0; for(int i=0;i<8;++i) a|=std::uint64_t(p[i])<<(8*i); return a;
}
void append64(std::vector<std::uint8_t>& data,std::uint64_t a) {
    for(int i=0;i<8;++i) data.push_back(std::uint8_t(a>>(8*i)));
}
struct LocalBlob {
    DATA_BLOB blob{};
    ~LocalBlob(){ if(blob.pbData) { SecureZeroMemory(blob.pbData,blob.cbData); LocalFree(blob.pbData); } }
};
}
std::vector<std::uint8_t> pairing_packet(std::uint8_t sub,std::span<const std::uint8_t> data) {
    if(sub<1||sub>4||data.size()>255) throw std::runtime_error("Invalid pairing command.");
    std::vector<std::uint8_t> p{0x15,0x91,1,sub,0,std::uint8_t(data.size()),0,0};
    p.insert(p.end(),data.begin(),data.end()); return p;
}
PairKey pairing_random() {
    PairKey result{}; check(BCryptGenRandom(nullptr,result.data(),ULONG(result.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)); return result;
}
PairKey pairing_confirmation(const PairKey& key,const PairKey& challenge) {
    struct Algorithm { BCRYPT_ALG_HANDLE h{}; ~Algorithm(){if(h) BCryptCloseAlgorithmProvider(h,0);} } algorithm;
    check(BCryptOpenAlgorithmProvider(&algorithm.h,BCRYPT_AES_ALGORITHM,nullptr,0));
    check(BCryptSetProperty(algorithm.h,BCRYPT_CHAINING_MODE,reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_ECB)),sizeof(BCRYPT_CHAIN_MODE_ECB),0));
    PairKey reverse_key{},plain{},cipher{};
    std::reverse_copy(key.begin(),key.end(),reverse_key.begin());
    std::reverse_copy(challenge.begin(),challenge.end(),plain.begin());
    struct Key { BCRYPT_KEY_HANDLE h{}; ~Key(){if(h) BCryptDestroyKey(h);} } handle;
    check(BCryptGenerateSymmetricKey(algorithm.h,&handle.h,nullptr,0,reverse_key.data(),ULONG(reverse_key.size()),0));
    ULONG written{};
    check(BCryptEncrypt(handle.h,plain.data(),ULONG(plain.size()),nullptr,nullptr,0,cipher.data(),ULONG(cipher.size()),&written,0));
    SecureZeroMemory(reverse_key.data(),reverse_key.size());
    if(written!=16) throw std::runtime_error("Invalid pairing confirmation length.");
    // Reverse the key and challenge, but keep the AES output order. This matches
    // the published 0x15/02 capture (13 4c 97 ... e9 ed), not just a round trip.
    return cipher;
}
PairingRecord register_host(std::uint64_t controller,std::uint64_t host,const PairExchange& exchange,const PairSave& save,const PairRandom& random) {
    valid_address(controller); valid_address(host);
    // This PC has one real adapter address. Do not fabricate a second adapter.
    std::vector<std::uint8_t> addresses{0,1}; append_address(addresses,host);
    const auto identity=reply(exchange,1,addresses,9);
    std::uint64_t actual=0; for(int i=0;i<6;++i) actual|=std::uint64_t(identity[3+i])<<(8*i);
    if(identity[2]!=1||actual!=controller) throw std::runtime_error("Pairing controller identity did not match the selected pad.");
    auto a1=random(); std::vector<std::uint8_t> material{0}; material.insert(material.end(),a1.begin(),a1.end());
    const auto b1=reply(exchange,4,material,17);
    PairingRecord record{controller,host};
    for(int i=0;i<16;++i) record.key[i]=a1[i]^b1[i+1];
    SecureZeroMemory(a1.data(),a1.size()); SecureZeroMemory(material.data(),material.size());
    const auto challenge=random(); std::vector<std::uint8_t> proof{0}; proof.insert(proof.end(),challenge.begin(),challenge.end());
    const auto response=reply(exchange,2,proof,17);
    const auto expected=pairing_confirmation(record.key,challenge);
    unsigned different=0; for(int i=0;i<16;++i) different|=response[i+1]^expected[i];
    if(different) throw std::runtime_error("Controller pairing key confirmation failed; pairing was not committed.");
    save(record); // Failure here MUST prevent controller flash commit.
    reply(exchange,3,std::array<std::uint8_t,1>{0},1);
    record.committed=true; save(record); return record;
}
PairingAction pairing_action(const std::optional<PairingRecord>& record,std::uint64_t controller,std::uint64_t host) {
    if(!record||record->controller!=controller||record->host!=host) return PairingAction::create;
    return record->committed?PairingAction::reuse:PairingAction::pending;
}
bool reconnect_target(std::uint64_t remembered,std::uint64_t advertised) { return advertised && (!remembered||remembered==advertised); }
void save_pairing(const std::filesystem::path& path,const PairingRecord& r) {
    valid_address(r.controller); valid_address(r.host);
    std::vector<std::uint8_t> plain{'N','S','O','P','A','I','R',1};
    append64(plain,r.controller); append64(plain,r.host); plain.push_back(r.committed?1:0);
    plain.insert(plain.end(),r.key.begin(),r.key.end());
    DATA_BLOB input{ULONG(plain.size()),plain.data()}; LocalBlob sealed;
    const bool ok=CryptProtectData(&input,L"NSO GC Bridge pairing",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&sealed.blob)!=FALSE;
    SecureZeroMemory(plain.data(),plain.size());
    if(!ok) throw std::runtime_error("Could not protect the pairing record for this Windows user.");
    auto temp=path; temp+=".tmp";
    { std::ofstream f(temp,std::ios::binary|std::ios::trunc);
      if(!f) throw std::runtime_error("Pairing folder is not writable; controller pairing was not assumed saved.");
      f.write(reinterpret_cast<const char*>(sealed.blob.pbData),sealed.blob.cbData); f.close();
      if(!f) throw std::runtime_error("Could not finish saving the pairing record."); }
    if(!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Could not replace the pairing record (Windows error "+std::to_string(GetLastError())+").");
}
std::optional<PairingRecord> load_pairing(const std::filesystem::path& path) {
    if(!std::filesystem::exists(path)) return {};
    const auto size=std::filesystem::file_size(path);
    if(size<16||size>4096) throw std::runtime_error("Invalid pairing record. Use Pair / remember to replace it.");
    std::ifstream f(path,std::ios::binary); if(!f) throw std::runtime_error("Cannot read pairing record.");
    std::vector<std::uint8_t> sealed((std::istreambuf_iterator<char>(f)),{});
    DATA_BLOB input{ULONG(sealed.size()),sealed.data()}; LocalBlob plain;
    if(!CryptUnprotectData(&input,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&plain.blob))
        throw std::runtime_error("Pairing record belongs to another Windows user or is damaged. Use Pair / remember.");
    const std::array<std::uint8_t,8> magic{'N','S','O','P','A','I','R',1};
    const auto p=plain.blob.pbData;
    if(plain.blob.cbData!=41||!std::equal(magic.begin(),magic.end(),p)||p[24]>1)
        throw std::runtime_error("Pairing record has an unsupported format.");
    PairingRecord r{read64(p+8),read64(p+16)}; r.committed=p[24]!=0;
    std::copy_n(p+25,16,r.key.begin()); valid_address(r.controller); valid_address(r.host); return r;
}
}
