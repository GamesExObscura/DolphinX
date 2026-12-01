#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nso {
using PairKey=std::array<std::uint8_t,16>;
struct PairingRecord {
    std::uint64_t controller{},host{};
    PairKey key{};
    bool committed=false;
    bool operator==(const PairingRecord&) const=default;
};
using PairExchange=std::function<std::vector<std::uint8_t>(const std::vector<std::uint8_t>&)>;
using PairSave=std::function<void(const PairingRecord&)>;
using PairRandom=std::function<PairKey()>;
std::vector<std::uint8_t> pairing_packet(std::uint8_t sub,std::span<const std::uint8_t> data);
PairKey pairing_confirmation(const PairKey& key,const PairKey& challenge);
PairKey pairing_random();
// Save a recoverable pending record BEFORE asking the controller to commit.
PairingRecord register_host(std::uint64_t controller,std::uint64_t host,
    const PairExchange& exchange,const PairSave& save,const PairRandom& random=pairing_random);
std::optional<PairingRecord> load_pairing(const std::filesystem::path& path);
void save_pairing(const std::filesystem::path& path,const PairingRecord& record);
enum class PairingAction { create, reuse, pending };
PairingAction pairing_action(const std::optional<PairingRecord>& record,std::uint64_t controller,std::uint64_t host);
// Used by scanning: a reconnect can never silently select a different pad.
bool reconnect_target(std::uint64_t remembered,std::uint64_t advertised);
}
