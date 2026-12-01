// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#include "InputCommon/ControllerInterface/NSOGameCube/NSOGameCube.h"
#include <Windows.h>
#include <winrt/base.h>
#include <chrono>
#include <filesystem>
#include <thread>
#include "Common/FileUtil.h"
#include "Common/Logging/Log.h"
#include "Common/StringUtil.h"
#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/ControllerInterface/NSOGameCube/Bridge/config.hpp"
#include "InputCommon/ControllerInterface/NSOGameCube/Bridge/pairing.hpp"
#include "InputCommon/ControllerInterface/NSOGameCube/NativeState.h"
#include "InputCommon/ControllerInterface/NSOGameCube/Settings.h"

using namespace std::chrono_literals;
namespace ciface::NSOGameCube
{
namespace
{
struct Session
{
  std::shared_ptr<BridgeState> bridge = std::make_shared<BridgeState>();
  std::atomic<ULONGLONG> test_until = 0;
};
struct CachedInput
{
  std::mutex mutex;
  nso::RawState raw{};
  nso::XboxState mapped{};
};
class Device final : public Core::Device
{
  class Input final : public Core::Device::Input
  {
  public:
    Input(std::shared_ptr<CachedInput> state, InputSpec spec) : m_state(std::move(state)), m_spec(spec) {}
    std::string GetName() const override { return m_spec.name; }
    ControlState GetState() const override
    {
      std::lock_guard lock(m_state->mutex);
      return InputValue(m_state->mapped, m_state->raw, m_spec);
    }
  private:
    std::shared_ptr<CachedInput> m_state;
    InputSpec m_spec;
  };
  class Motor final : public Core::Device::Output
  {
  public:
    explicit Motor(std::shared_ptr<Session> session) : m_session(std::move(session)) {}
    std::string GetName() const override { return "Motor"; }
    void SetState(ControlState state) override { SetMotor(*m_session->bridge, state); }
  private:
    std::shared_ptr<Session> m_session;
  };
public:
  Device(int id, BridgeConfig config, std::shared_ptr<Session> session)
      : m_id(id), m_config(std::move(config)), m_session(std::move(session))
  {
    SetId(id);
    for (const auto& input : INPUTS)
      AddInput(new Input(m_cached, input));
    AddOutput(new Motor(m_session));
  }
  std::string GetName() const override { return "NSO GameCube " + std::to_string(m_id + 1); }
  std::string GetSource() const override { return "NSO GameCube"; }
  std::optional<int> GetPreferredId() const override { return m_id; }
  PhysicalId GetPhysicalId() const override { return {address_text(m_config.address), ""}; }
  int GetSortPriority() const override { return -10; }
  void UpdateCalibration(const nso::Calibration& calibration)
  {
    std::lock_guard lock(m_calibration_mutex);
    m_config.calibration = calibration;
  }
  Core::DeviceRemoval UpdateInput() override
  {
    nso::RawState raw{};
    bool fresh = false;
    {
      std::lock_guard lock(m_session->bridge->mutex);
      const auto& state = *m_session->bridge;
      fresh = state.raw && !state.disconnected && !state.closing &&
              std::chrono::steady_clock::now() - state.received < 500ms;
      if (fresh)
        raw = *state.raw;
    }
    std::lock_guard lock(m_cached->mutex);
    m_cached->raw = raw;
    nso::Calibration calibration;
    { std::lock_guard calibration_lock(m_calibration_mutex); calibration = m_config.calibration; }
    m_cached->mapped = fresh ? nso::map(raw, calibration) : nso::XboxState{};
    return Core::DeviceRemoval::Keep;
  }
private:
  int m_id;
  BridgeConfig m_config;
  std::mutex m_calibration_mutex;
  std::shared_ptr<Session> m_session;
  std::shared_ptr<CachedInput> m_cached = std::make_shared<CachedInput>();
};

// The tested bridge's motor algorithm: notification-driven, refreshed sample,
// independent of input polling and the Qt/emulation threads.
class RumbleWorker
{
public:
  RumbleWorker(BleConnection& ble, std::shared_ptr<Session> session, bool direct)
      : m_state(session->bridge), m_thread([&ble, session, direct](std::stop_token stop) {
    bool apartment = false;
    bool sent = false, have_sent = false, failed = false;
    std::uint64_t seen = 0, failed_version = 0;
    auto last_send = std::chrono::steady_clock::time_point{};
    auto retry_after = last_send;
    try
    {
      winrt::init_apartment(winrt::apartment_type::multi_threaded);
      apartment = true;
      while (!stop.stop_requested())
      {
        bool desired;
        {
          std::unique_lock lock(session->bridge->mutex);
          auto& state = *session->bridge;
          state.changed.wait_for(lock, 200ms, [&] {
            return stop.stop_requested() || state.feedback_version != seen || state.disconnected;
          });
          seen = state.feedback_version;
          if (state.disconnected || stop.stop_requested())
            break;
          const bool fresh = state.raw && std::chrono::steady_clock::now() - state.received < 500ms;
          desired = fresh && (GetTickCount64() < session->test_until.load() ||
                              state.large_motor != 0 || state.small_motor != 0);
        }
        const auto now = std::chrono::steady_clock::now();
        if (!have_sent || desired != sent || (desired && now - last_send >= 400ms))
        {
          if (failed && (seen == failed_version || now < retry_after))
            continue;
          try
          {
            ble.rumble(desired, direct);
            sent = desired;
            have_sent = true;
            last_send = now;
            failed = false;
          }
          catch (...)
          {
            failed = true;
            failed_version = seen;
            have_sent = false;
            retry_after = now + 1s;
            WARN_LOG_FMT(CONTROLLERINTERFACE, "NSO GameCube motor write failed; input remains active");
          }
        }
      }
    }
    catch (...)
    {
      WARN_LOG_FMT(CONTROLLERINTERFACE, "NSO GameCube motor worker stopped");
    }
    if (apartment)
    {
      try { ble.rumble(false, direct); } catch (...) {}
      winrt::uninit_apartment();
    }
  }) {}
  ~RumbleWorker()
  {
    m_thread.request_stop();
    m_state->changed.notify_all();
    if (m_thread.joinable())
      m_thread.join();
  }
private:
  std::shared_ptr<BridgeState> m_state;
  std::jthread m_thread;
};

struct Slot
{
  mutable std::mutex mutex;
  BridgeConfig config;
  std::shared_ptr<Device> device;
  std::shared_ptr<Session> session;
  std::string status = "Not remembered";
  bool registered = false;
  std::atomic_bool stop = false, pair_requested = false;
  std::jthread worker;
};
class Service
{
public:
  Service(ControllerInterface* ci, DiscoveryScanner scanner)
      : m_ciface(*ci), m_scan(scanner ? std::move(scanner) : DiscoveryScanner{scan_controllers})
  {
    m_directory = std::filesystem::path(UTF8ToWString(File::GetUserPath(D_CONFIG_IDX))) / L"NSOGameCube";
    std::array<std::uint64_t, 4> addresses{};
    for (int id = 0; id < 4; ++id)
    {
      try
      {
        bool legacy = false;
        const auto path = ConfigPath(id);
        auto config = load_config(path, &legacy);
        auto pairing_path = path; pairing_path += ".pairing";
        try
        {
          const auto pairing = nso::load_pairing(pairing_path);
          if (pairing)
          {
            if (!config.address && !std::filesystem::exists(path))
              config.address = pairing->controller;
            m_slots[id].registered = pairing->committed && pairing->controller == config.address;
          }
        }
        catch (const std::exception& e)
        {
          // A missing/unavailable key must not erase the remembered physical identity.
          m_slots[id].status = e.what();
        }
        m_slots[id].config = config;
        addresses[id] = config.address;
        if (config.address)
        {
          m_slots[id].status = "Remembered; waiting for a controller button press";
          if (legacy || !std::filesystem::exists(path))
          {
            try
            {
              if (legacy)
              {
                auto backup = path; backup += ".pre-locale-fix.bak";
                std::filesystem::copy_file(path, backup, std::filesystem::copy_options::skip_existing);
              }
              save_config(path, config);
            }
            catch (const std::exception& e) { Message(e.what()); }
          }
        }
      }
      catch (const std::exception& e)
      {
        m_slots[id].status = e.what();
        m_valid = false;
        Message(e.what());
      }
    }
    try { ValidateIds(addresses); }
    catch (const std::exception& e) { m_valid = false; Message(e.what()); }
    const bool had_controllers = std::ranges::any_of(addresses, [](auto a) { return a != 0; });
    try
    {
      const auto saved = LoadEnabled(PreferencePath());
      m_enabled = saved.value_or(had_controllers);
      // Existing installations keep their previous automatic-connect behavior.
      if (!saved && had_controllers && m_valid)
        SaveEnabled(PreferencePath(), true);
    }
    catch (const std::exception& e)
    {
      m_enabled = had_controllers;
      Message(e.what());
    }
  }
  ~Service() { Stop(); }
  void Stop()
  {
    if (m_stop.exchange(true))
      return;
    m_cancel_scan = true;
    RequestCancellation();
    m_control_changed.notify_all();
    if (m_control.joinable())
      m_control.join();
    StopWorkers();
    // Shutdown never writes enabled=false: the saved checkbox survives reboot.
  }
  void SetEnabled(bool enabled)
  {
    std::lock_guard preference(m_preference_mutex);
    if (m_stop)
      throw std::runtime_error("NSO support is shutting down.");
    SaveEnabled(PreferencePath(), enabled); // Persist before reporting a successful toggle.
    m_enabled = enabled;
    ++m_generation;
    m_cancel_scan = true;
    if (!enabled)
      RequestCancellation();
    Message({});
    Populate();
    m_control_changed.notify_all();
  }
  void Populate()
  {
    if (m_stop)
      return;
    {
      std::lock_guard control(m_control_mutex);
      if (!m_control.joinable())
        m_control = std::jthread([this] { ControlLoop(); });
    }
    // No worker joins or lifecycle mutexes while Dolphin holds its population lock.
    Publish();
  }
  void Import(const std::string& filename)
  {
    const auto path = std::filesystem::path(UTF8ToWString(filename));
    const auto config = load_config(path);
    if (!config.address)
      throw std::runtime_error("The settings do not contain a controller address.");
    auto pairing_path = path; pairing_path += ".pairing";
    const auto pairing = nso::load_pairing(pairing_path);
    if (pairing && pairing->controller != config.address)
      throw std::runtime_error("The pairing record and settings identify different controllers.");
    Add(config, pairing, true);
  }
  Status Snapshot() const
  {
    Status result;
    result.available = true;
    result.enabled = m_enabled;
    result.active = m_active;
    result.scanning = m_scanning;
    { std::lock_guard lock(m_message_mutex); result.message = m_message; }
    for (int id = 0; id < 4; ++id)
    {
      const auto& slot = m_slots[id];
      std::lock_guard lock(slot.mutex);
      auto& out = result.controllers[id];
      out.id = id;
      if (slot.config.address)
        out.address = address_text(slot.config.address);
      out.status = slot.status;
      out.connected = result.enabled && bool(slot.device);
      out.registered = slot.registered;
      if (slot.session)
      {
        std::lock_guard input(slot.session->bridge->mutex);
        if (slot.session->bridge->raw && !slot.session->bridge->disconnected &&
            std::chrono::steady_clock::now() - slot.session->bridge->received < 500ms)
        {
          const auto mapped = nso::map(*slot.session->bridge->raw, slot.config.calibration);
          out.left = mapped.left / 255.0; out.right = mapped.right / 255.0;
          out.left_click = (mapped.buttons & 0x40) != 0;
          out.right_click = (mapped.buttons & 0x80) != 0;
        }
      }
    }
    return result;
  }
  std::shared_ptr<Device> Get(int id) const
  {
    if (id < 0 || id >= 4 || !m_enabled)
      return {};
    std::lock_guard lock(m_slots[id].mutex);
    return m_slots[id].device;
  }
  void Test(int id)
  {
    if (id < 0 || id >= 4 || !m_enabled)
      return;
    std::lock_guard lock(m_slots[id].mutex);
    if (const auto session = m_slots[id].session)
    {
      session->test_until = GetTickCount64() + 600;
      std::lock_guard input(session->bridge->mutex);
      ++session->bridge->feedback_version; session->bridge->changed.notify_all();
    }
  }
  void Pair(int id)
  {
    if (id >= 0 && id < 4 && m_enabled)
      m_slots[id].pair_requested = true;
  }
private:
  std::filesystem::path ConfigPath(int id) const { return m_directory / ("Controller" + std::to_string(id + 1) + ".ini"); }
  std::filesystem::path PreferencePath() const { return m_directory / "Bridge.ini"; }
  void Message(std::string message)
  {
    std::lock_guard lock(m_message_mutex); m_message = std::move(message);
  }
  void RequestCancellation()
  {
    for (auto& slot : m_slots)
    {
      slot.stop = true;
      std::lock_guard lock(slot.mutex);
      if (slot.session)
      {
        std::lock_guard input(slot.session->bridge->mutex);
        slot.session->bridge->closing = slot.session->bridge->disconnected = true;
        slot.session->bridge->large_motor = slot.session->bridge->small_motor = 0;
        ++slot.session->bridge->feedback_version;
        slot.session->bridge->changed.notify_all();
      }
    }
  }
  void StopWorkers()
  {
    RequestCancellation();
    // Deliberately do not hold the jobs or Dolphin device/population locks here.
    for (auto& slot : m_slots)
      if (slot.worker.joinable())
        slot.worker.join();
  }
  void ControlLoop()
  {
    bool apartment = false;
    try
    {
      winrt::init_apartment(winrt::apartment_type::multi_threaded); apartment = true;
      while (!m_stop)
      {
        {
          std::unique_lock control(m_control_mutex);
          m_control_changed.wait(control, [&] { return m_stop || m_enabled.load(); });
        }
        if (m_stop)
          break;
        if (!m_valid)
        {
          std::unique_lock control(m_control_mutex);
          m_control_changed.wait_for(control, 1s, [&] { return m_stop || !m_enabled; });
          continue;
        }
        const auto generation = m_generation.load();
        m_cancel_scan = false;
        if (!m_enabled || generation != m_generation)
          continue;
        m_active = true;
        while (!m_stop && m_enabled && generation == m_generation)
        {
          StartSaved();
          try
          {
            m_scanning = true;
            const auto found = m_scan(2, m_cancel_scan, true, 0);
            m_scanning = false;
            if (m_stop || !m_enabled || generation != m_generation)
              break;
            Message({});
            for (const auto address : found)
            {
              if (!m_enabled || generation != m_generation)
                break;
              BridgeConfig config; config.address = address;
              Add(config, {});
            }
            StartSaved();
          }
          catch (const std::exception& e) { m_scanning = false; Message(e.what()); }
          catch (const winrt::hresult_error& e) { m_scanning = false; Message(winrt::to_string(e.message())); }
          std::unique_lock control(m_control_mutex);
          m_control_changed.wait_for(control, 500ms, [&] {
            return m_stop || !m_enabled || generation != m_generation;
          });
        }
        StopWorkers();
        m_active = false; m_scanning = false;
      }
    }
    catch (const std::exception& e) { Message(e.what()); }
    catch (const winrt::hresult_error& e) { Message(winrt::to_string(e.message())); }
    StopWorkers(); m_active = false; m_scanning = false;
    if (apartment) winrt::uninit_apartment();
  }
  void Add(const BridgeConfig& config, const std::optional<nso::PairingRecord>& pairing,
           bool import_settings = false)
  {
    std::lock_guard jobs(m_jobs);
    std::array<std::uint64_t, 4> addresses{};
    for (int id = 0; id < 4; ++id)
    {
      std::lock_guard lock(m_slots[id].mutex); addresses[id] = m_slots[id].config.address;
    }
    const auto id = FindOrAllocateId(addresses, config.address);
    if (!id) throw std::runtime_error("Four NSO controller IDs are already remembered; none were replaced.");
    if (addresses[*id] && !import_settings) return;
    std::filesystem::create_directories(m_directory);
    auto pairing_path = ConfigPath(*id); pairing_path += ".pairing";
    if (pairing && !std::filesystem::exists(pairing_path)) nso::save_pairing(pairing_path, *pairing);
    save_config(ConfigPath(*id), config);
    {
      std::lock_guard lock(m_slots[*id].mutex);
      m_slots[*id].config = config;
      if (pairing) m_slots[*id].registered = pairing->committed;
      if (m_slots[*id].device) m_slots[*id].device->UpdateCalibration(config.calibration);
      else m_slots[*id].status = "Remembered; waiting for a controller button press";
    }
    m_control_changed.notify_all();
  }
  void StartSaved()
  {
    for (int id = 0; id < 4; ++id)
    {
      auto& slot = m_slots[id];
      std::lock_guard lock(slot.mutex);
      if (!slot.config.address || slot.worker.joinable() || m_stop || !m_enabled)
        continue;
      slot.stop = false;
      slot.worker = std::jthread([this, id] { Run(id); });
    }
  }
  void Publish()
  {
    if (!m_enabled)
      return;
    m_ciface.PlatformPopulateDevices([this] {
      for (int id = 0; id < 4; ++id)
      {
        const auto device = Get(id);
        if (!device) continue;
        const auto all = m_ciface.GetAllDevices();
        if (std::ranges::find(all, device) == all.end()) m_ciface.AddDevice(device);
      }
    });
  }
  void Run(int id)
  {
    auto& slot = m_slots[id]; bool apartment = false;
    try
    {
      winrt::init_apartment(winrt::apartment_type::multi_threaded); apartment = true;
      while (!slot.stop)
      {
        BridgeConfig config;
        { std::lock_guard lock(slot.mutex); config = slot.config; }
        std::shared_ptr<Device> device;
        try
        {
          if (m_scan(10, slot.stop, false, config.address).empty() || slot.stop)
            continue;
          { std::lock_guard lock(slot.mutex); slot.status = "Connecting"; }
          auto session = std::make_shared<Session>();
          auto path = ConfigPath(id); path += ".pairing";
          BleConnection ble(config.address, session->bridge, false, slot.stop, path);
          {
            std::unique_lock lock(session->bridge->mutex);
            const auto deadline = std::chrono::steady_clock::now() + 3s;
            while (!slot.stop && !session->bridge->raw && !session->bridge->disconnected &&
                   std::chrono::steady_clock::now() < deadline) session->bridge->changed.wait_for(lock, 50ms);
            if (!session->bridge->raw || session->bridge->disconnected || slot.stop)
              throw std::runtime_error("No valid NSO GameCube reports after initialization");
          }
          device = std::make_shared<Device>(id, config, session);
          {
            std::lock_guard lock(slot.mutex); slot.session = session; slot.device = device;
            slot.registered = ble.registration_saved();
            slot.status = slot.registered ? "Connected; registration saved" : "Connected; initial pairing needs attention";
          }
          Publish();
          RumbleWorker rumble(ble, session, config.direct_rumble);
          while (!slot.stop)
          {
            {
              std::unique_lock lock(session->bridge->mutex); session->bridge->changed.wait_for(lock, 100ms);
              if (session->bridge->disconnected || std::chrono::steady_clock::now() - session->bridge->received > 3s)
                throw std::runtime_error("Disconnected; waiting for a controller button press");
            }
            if (slot.pair_requested.exchange(false))
            {
              try { ble.remember(true); }
              catch (const std::exception& e) { Message(e.what()); }
              catch (const winrt::hresult_error& e) { Message(winrt::to_string(e.message())); }
              std::lock_guard lock(slot.mutex); slot.registered = ble.registration_saved();
            }
          }
        }
        catch (const std::exception& e) { std::lock_guard lock(slot.mutex); slot.status = e.what(); }
        catch (const winrt::hresult_error& e) { std::lock_guard lock(slot.mutex); slot.status = winrt::to_string(e.message()); }
        {
          std::lock_guard lock(slot.mutex);
          if (slot.session)
          {
            std::lock_guard input(slot.session->bridge->mutex);
            slot.session->bridge->disconnected = true;
            slot.session->bridge->large_motor = slot.session->bridge->small_motor = 0;
          }
          slot.device.reset(); slot.session.reset();
        }
        if (device) m_ciface.RemoveDevice([&](const Core::Device* other) { return other == device.get(); });
        for (int i = 0; i < 8 && !slot.stop; ++i) std::this_thread::sleep_for(250ms);
      }
    }
    catch (const std::exception& e) { std::lock_guard lock(slot.mutex); slot.status = e.what(); }
    catch (const winrt::hresult_error& e) { std::lock_guard lock(slot.mutex); slot.status = winrt::to_string(e.message()); }
    if (apartment) winrt::uninit_apartment();
  }
  ControllerInterface& m_ciface;
  DiscoveryScanner m_scan;
  std::filesystem::path m_directory;
  std::array<Slot, 4> m_slots;
  mutable std::mutex m_message_mutex;
  std::mutex m_jobs, m_control_mutex, m_preference_mutex;
  std::condition_variable m_control_changed;
  std::string m_message;
  bool m_valid = true;
  std::atomic_bool m_stop = false, m_enabled = false, m_active = false, m_scanning = false, m_cancel_scan = false;
  std::atomic<std::uint64_t> m_generation = 0;
  std::jthread m_control;
};

std::mutex s_service_mutex;
std::weak_ptr<Service> s_service;
std::shared_ptr<Service> GetService()
{
  std::lock_guard lock(s_service_mutex);
  return s_service.lock();
}
class InputBackend final : public ciface::InputBackend
{
public:
  InputBackend(ControllerInterface* ci, DiscoveryScanner scanner)
      : ciface::InputBackend(ci), m_service(std::make_shared<Service>(ci, std::move(scanner)))
  {
    std::lock_guard lock(s_service_mutex);
    s_service = m_service;
  }
  ~InputBackend() override
  {
    { std::lock_guard lock(s_service_mutex); s_service.reset(); }
    m_service->Stop();
  }
  void PopulateDevices() override { m_service->Populate(); }
private:
  std::shared_ptr<Service> m_service;
};
}  // namespace
std::unique_ptr<ciface::InputBackend> CreateInputBackend(ControllerInterface* ci, DiscoveryScanner scanner)
{ return std::make_unique<InputBackend>(ci, std::move(scanner)); }
Status GetStatus() { if (const auto service = GetService()) return service->Snapshot(); return {}; }
void SetEnabled(bool enabled) {
  if (const auto service = GetService()) service->SetEnabled(enabled);
  else throw std::runtime_error("The NSO controller backend is not ready.");
}
void ConnectControllers() { SetEnabled(true); }
void TestRumble(int id) { if (const auto service = GetService()) service->Test(id); }
void RetryPairing(int id) { if (const auto service = GetService()) service->Pair(id); }
void ImportBridgeSettings(const std::string& file) { if (const auto service = GetService()) service->Import(file); }
std::shared_ptr<Core::Device> GetDevice(int id) { if (const auto service = GetService()) return service->Get(id); return {}; }
}  // namespace ciface::NSOGameCube
