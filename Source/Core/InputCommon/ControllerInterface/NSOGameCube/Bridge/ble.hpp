#pragma once
#include "nso/core.hpp"
#include <atomic>
#include <filesystem>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct BridgeState {
    std::mutex mutex;
    std::condition_variable changed;
    std::optional<nso::RawState> raw;
    std::chrono::steady_clock::time_point received{};
    std::uint64_t reports{};
    bool disconnected=false, closing=false;
    std::uint8_t large_motor{},small_motor{};
    bool test_motor=false;
    std::uint64_t xbox_feedbacks{};
    std::uint64_t feedback_version{};
};
std::string address_text(std::uint64_t address);
std::vector<std::uint64_t> scan_controllers(int seconds,const std::atomic_bool& stop,bool verbose,std::uint64_t target=0);
void diagnose_bluetooth();
class BleConnection {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    BleConnection(std::uint64_t address,std::shared_ptr<BridgeState> state,bool verbose,
        const std::atomic_bool& stop,const std::filesystem::path& pairing_file);
    ~BleConnection();
    BleConnection(const BleConnection&)=delete;
    BleConnection& operator=(const BleConnection&)=delete;
    void rumble(bool on,bool direct);
    void remember(bool replace=false);
    bool registration_saved() const;
};
