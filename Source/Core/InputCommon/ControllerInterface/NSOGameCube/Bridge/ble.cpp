#include "ble.hpp"
#include "pairing.hpp"
#include "async_wait.hpp"
#include <deque>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <thread>

using namespace winrt;
using namespace Windows::Devices::Bluetooth;
using namespace Windows::Devices::Bluetooth::Advertisement;
using namespace Windows::Devices::Bluetooth::GenericAttributeProfile;
using namespace Windows::Storage::Streams;
using namespace std::chrono_literals;
namespace {
const guid service_uuid{L"ab7de9be-89fe-49ad-828f-118f09df7fd0"};
const guid enable_uuid{L"00c5af5d-1964-4e30-8f51-1956f96bd282"};
const guid input_uuid{L"8261cba1-9435-420c-84d6-f0c75a2c8e4d"};
const guid common_uuid{L"ab7de9be-89fe-49ad-828f-118f09df7fd2"};
const guid command_uuid{L"649d4ac9-8eb7-4e6c-af44-1ea54fe5f005"};
const guid response_uuid{L"c765a961-d9d8-4d36-a20a-5315b111836a"};
const guid combined_uuid{L"af95885e-44b3-4a24-9cf0-483cc129469a"};

std::vector<std::uint8_t> bytes(const IBuffer& b) {
    std::vector<std::uint8_t> result(b.Length());
    if(!result.empty()) DataReader::FromBuffer(b).ReadBytes(result);
    return result;
}
IBuffer buffer(std::span<const std::uint8_t> value) {
    DataWriter w; w.WriteBytes(array_view<const std::uint8_t>(value.data(),value.data()+value.size())); return w.DetachBuffer();
}
void write(const GattCharacteristic& c,std::span<const std::uint8_t> p,const std::atomic_bool* stop=nullptr) {
    if(!c) throw std::runtime_error("Required Bluetooth write characteristic is missing.");
    const auto props=c.CharacteristicProperties();
    const auto mode=(props&GattCharacteristicProperties::WriteWithoutResponse)!=GattCharacteristicProperties::None ?
        GattWriteOption::WriteWithoutResponse : GattWriteOption::WriteWithResponse;
    const auto r=wait_result(c.WriteValueWithResultAsync(buffer(p),mode),stop);
    if(r.Status()!=GattCommunicationStatus::Success) throw std::runtime_error("Bluetooth write failed, status "+std::to_string(int(r.Status())));
}
void notify(const GattCharacteristic& c,const std::atomic_bool* stop=nullptr) {
    if(wait_result(c.WriteClientCharacteristicConfigurationDescriptorAsync(GattClientCharacteristicConfigurationDescriptorValue::Notify),stop)!=GattCommunicationStatus::Success)
        throw std::runtime_error("Windows could not enable controller notifications.");
}
std::string scan_error(BluetoothError error) {
    switch(error) {
    case BluetoothError::RadioNotAvailable: return "Bluetooth radio is unavailable. Check the adapter and its Windows driver.";
    case BluetoothError::DisabledByUser: return "Windows refused BLE scanning (DisabledByUser). Check Bluetooth and device/privacy permissions in Windows Settings.";
    case BluetoothError::DisabledByPolicy: return "Bluetooth is disabled by Windows policy.";
    case BluetoothError::NotSupported: return "This Bluetooth adapter or Windows stack does not support BLE scanning.";
    case BluetoothError::ResourceInUse: return "The Bluetooth scanner is busy. Close other controller/scan apps and retry.";
    case BluetoothError::ConsentRequired: return "Windows requires permission to use Bluetooth. Check device and privacy settings.";
    default: return "Bluetooth scan stopped, Windows error "+std::to_string(int(error));
    }
}
}
std::string address_text(std::uint64_t address) {
    std::ostringstream out; out<<std::hex<<std::setfill('0');
    for(int i=5;i>=0;i--) { if(i!=5) out<<':'; out<<std::setw(2)<<((address>>(i*8))&255); }
    return out.str();
}
void diagnose_bluetooth() {
    const auto adapter=wait_result(BluetoothAdapter::GetDefaultAsync());
    if(!adapter) { std::cout<<"Bluetooth: no Windows Bluetooth adapter found.\n"; return; }
    std::cout<<"Bluetooth adapter: "<<address_text(adapter.BluetoothAddress())
             <<"; LE supported: "<<(adapter.IsLowEnergySupported()?"yes":"no")<<'\n';
    try {
        const auto radio=wait_result(adapter.GetRadioAsync());
        if(radio) std::cout<<"Bluetooth radio: "<<(radio.State()==Windows::Devices::Radios::RadioState::On?"on":"off or unavailable")<<'\n';
    } catch(const hresult_error&) { std::cout<<"Bluetooth radio state is unavailable to this process.\n"; }
}
std::vector<std::uint64_t> scan_controllers(int seconds,const std::atomic_bool& stop,bool verbose,std::uint64_t target) {
    if(stop.load()) return {};
    struct Scan { std::mutex mutex; std::condition_variable changed; std::vector<std::uint64_t> found; std::string error; };
    auto state=std::make_shared<Scan>();
    BluetoothLEAdvertisementWatcher watcher; watcher.ScanningMode(BluetoothLEScanningMode::Active);
    auto received=watcher.Received([state,target](auto const&,const BluetoothLEAdvertisementReceivedEventArgs& args) {
        try {
            for(const auto& item:args.Advertisement().ManufacturerData()) {
                if(nso::reconnect_target(target,args.BluetoothAddress()) && nso::is_gamecube_advertisement(item.CompanyId(),bytes(item.Data()))) {
                    std::lock_guard lock(state->mutex); const auto address=args.BluetoothAddress();
                    if(std::find(state->found.begin(),state->found.end(),address)==state->found.end()) state->found.push_back(address);
                    state->changed.notify_all();
                }
            }
        } catch(...) {} // Malformed advertisements must never unwind a WinRT callback.
    });
    auto stopped=watcher.Stopped([state](auto const&,const BluetoothLEAdvertisementWatcherStoppedEventArgs& args) {
        if(args.Error()!=BluetoothError::Success) { std::lock_guard lock(state->mutex);
            state->error=scan_error(args.Error()); state->changed.notify_all(); }
    });
    watcher.Start();
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(seconds);
    {
        std::unique_lock lock(state->mutex);
        while(!stop && state->error.empty() && std::chrono::steady_clock::now()<deadline) {
            if(!verbose&&!state->found.empty()) break;
            state->changed.wait_for(lock,250ms);
        }
    }
    watcher.Stop(); watcher.Received(received); watcher.Stopped(stopped);
    std::lock_guard lock(state->mutex);
    if(!state->error.empty()) throw std::runtime_error(state->error);
    return state->found;
}
struct BleConnection::Impl {
    std::shared_ptr<BridgeState> state;
    BluetoothLEDevice device{nullptr};
    GattSession session{nullptr};
    BluetoothLEPreferredConnectionParametersRequest preferred{nullptr};
    std::vector<GattDeviceService> services;
    GattCharacteristic input{nullptr},command{nullptr},response{nullptr},combined{nullptr},enable{nullptr};
    event_token input_token{},connection_token{},response_token{};
    bool has_input=false,has_connection=false,has_response=false;
    std::uint8_t sequence{};
    bool verbose_rumble=false;
    bool registered=false;
    const std::atomic_bool* stop{};
    std::uint64_t address{};
    std::filesystem::path pairing_file;
    std::mutex command_mutex;
    struct Responses { std::mutex mutex; std::condition_variable changed; std::vector<std::uint8_t> last; std::deque<std::vector<std::uint8_t>> pairing; };
    std::shared_ptr<Responses> responses=std::make_shared<Responses>();
    explicit Impl(std::shared_ptr<BridgeState> s):state(std::move(s)) {}
    ~Impl() {
        { std::lock_guard lock(state->mutex); state->closing=true; }
        try { if(has_input) input.ValueChanged(input_token); } catch(...) {}
        try { if(has_response) response.ValueChanged(response_token); } catch(...) {}
        try { if(has_connection) device.ConnectionStatusChanged(connection_token); } catch(...) {}
        // Removing the event handlers and closing owned sessions releases the BLE link.
        try { if(session) { session.MaintainConnection(false); session.Close(); } } catch(...) {}
        preferred=nullptr;
        for(auto& s:services) { try { s.Close(); } catch(...) {} }
        try { if(device) device.Close(); } catch(...) {}
    }
    void send(std::uint8_t id,std::uint8_t sub,std::initializer_list<std::uint8_t> data,bool verbose,bool usb=false) {
        std::vector<std::uint8_t> p{id,0x91,std::uint8_t(usb?0:1),sub,0,std::uint8_t(data.size()),0,0};
        p.insert(p.end(),data.begin(),data.end());
        { std::lock_guard lock(responses->mutex); responses->last.clear(); }
        write(command,p,stop);
        if(has_response) {
            std::unique_lock lock(responses->mutex);
            responses->changed.wait_for(lock,600ms,[&] { return responses->last.size()>=8 && responses->last[0]==id && responses->last[3]==sub; });
            if(verbose) std::cout<<"  Command "<<int(id)<<':'<<int(sub)<<": "
                <<(responses->last.empty()?"no ACK (write accepted)":"response received")<<'\n';
        }
    }
};
BleConnection::BleConnection(std::uint64_t address,std::shared_ptr<BridgeState> state,bool verbose,
    const std::atomic_bool& stop,const std::filesystem::path& pairing_file)
    :impl_(std::make_unique<Impl>(std::move(state))) {
    auto& p=*impl_;
    p.verbose_rumble=verbose; p.stop=&stop; p.address=address; p.pairing_file=pairing_file;
    p.device=wait_result(BluetoothLEDevice::FromBluetoothAddressAsync(address),&stop);
    if(!p.device) throw std::runtime_error("Windows cannot open the controller yet. Press a controller button; Dolphin will keep listening.");
    p.session=wait_result(GattSession::FromDeviceIdAsync(p.device.BluetoothDeviceId()),&stop);
    if(p.session) p.session.MaintainConnection(true);
    try {
        if(Windows::Foundation::Metadata::ApiInformation::IsMethodPresent(L"Windows.Devices.Bluetooth.BluetoothLEDevice",L"RequestPreferredConnectionParameters"))
            p.preferred=p.device.RequestPreferredConnectionParameters(BluetoothLEPreferredConnectionParameters::ThroughputOptimized());
    } catch(const hresult_error&) { if(verbose) std::cout<<"  Adapter did not accept the low-latency request.\n"; }
    const auto result=wait_result(p.device.GetGattServicesAsync(BluetoothCacheMode::Uncached),&stop);
    if(result.Status()!=GattCommunicationStatus::Success) throw std::runtime_error("Service discovery failed; close other apps connected to this controller.");
    GattCharacteristic common{nullptr}; bool correct_service=false;
    for(const auto& service:result.Services()) {
        p.services.push_back(service);
        const auto sid=service.Uuid();
        if(sid!=service_uuid && sid!=guid{L"00c5af5d-1964-4e30-8f51-1956f96bd280"}) continue;
        const auto chars=wait_result(service.GetCharacteristicsAsync(BluetoothCacheMode::Uncached),&stop);
        if(chars.Status()!=GattCommunicationStatus::Success) continue;
        for(const auto& c:chars.Characteristics()) {
            const auto id=c.Uuid();
            if(id==input_uuid) { p.input=c; correct_service=true; }
            if(id==common_uuid) common=c;
            if(id==command_uuid) p.command=c;
            if(id==response_uuid) p.response=c;
            if(id==combined_uuid) p.combined=c;
            if(id==enable_uuid) p.enable=c;
        }
    }
    // Require a GameCube-specific characteristic even when using the common report.
    if(!correct_service||!p.command) throw std::runtime_error("Device is not the NSO GameCube controller (required GATT UUIDs missing).");
    const auto shared=p.state;
    p.connection_token=p.device.ConnectionStatusChanged([shared](const BluetoothLEDevice& d,auto const&) {
        try { if(d.ConnectionStatus()==BluetoothConnectionStatus::Disconnected) {
            std::lock_guard lock(shared->mutex); if(!shared->closing) shared->disconnected=true; shared->changed.notify_all(); }
        } catch(...) {}
    }); p.has_connection=true;
    if(p.enable) write(p.enable,std::array<std::uint8_t,2>{1,0},&stop);
    if(p.response) {
        const auto replies=p.responses;
        p.response_token=p.response.ValueChanged([replies](auto const&,const GattValueChangedEventArgs& args) {
            try { auto b=bytes(args.CharacteristicValue()); std::lock_guard lock(replies->mutex);
                if(b.size()>=4&&b[0]==0x15) {
                    if(replies->pairing.size()==16) replies->pairing.pop_front();
                    replies->pairing.push_back(b);
                }
                replies->last=std::move(b); replies->changed.notify_all(); } catch(...) {}
        }); p.has_response=true; notify(p.response,&stop);
    }
    // Preserve the hardware-tested input/rumble initialization. Pairing is a separate, checked transaction.
    p.send(0x02,0x04,{0x40,0x7e,0,0,0,0x30,1,0},verbose);
    try { remember(); }
    catch(const std::exception& e) { std::cerr<<"Remember controller: "<<e.what()<<" Input initialization will continue.\n"; }
    catch(const hresult_error& e) { std::cerr<<"Remember controller: "<<winrt::to_string(e.message())<<" Input initialization will continue.\n"; }
    if(stop) throw std::runtime_error("Connection cancelled.");
    p.send(0x03,0x0d,{1,0,255,255,255,255,255,255},verbose,true);
    p.send(0x07,0x01,{},verbose);
    p.send(0x16,0x01,{},verbose);
    p.send(0x09,0x07,{1,0,0,0,0,0,0,0},verbose);
    // Retain the initialization used by the hardware-tested monitor path.
    p.send(0x0a,0x08,{1,255,255,255,255,255,255,255,255,0x35,0,0x46,0,0,0,0,0,0,0,0},verbose);
    write(p.command,std::array<std::uint8_t,11>{1,0,0,0,0,0,0,0,0,3,0x30},&stop);
    auto subscribe=[&](nso::Format format) {
        p.input_token=p.input.ValueChanged([shared,format](auto const&,const GattValueChangedEventArgs& args) {
            try { const auto raw=nso::decode(bytes(args.CharacteristicValue()),format); if(!raw) return;
                std::lock_guard lock(shared->mutex); if(shared->closing) return;
                shared->raw=*raw; shared->received=std::chrono::steady_clock::now(); ++shared->reports;
                shared->changed.notify_all();
            } catch(...) {}
        }); p.has_input=true; notify(p.input,&stop);
    };
    try { subscribe(nso::Format::gamecube); }
    catch(const std::exception&) {
        if(p.has_input) { p.input.ValueChanged(p.input_token); p.has_input=false; }
        if(!common) throw;
        p.input=common; subscribe(nso::Format::common);
    } catch(const hresult_error&) {
        if(p.has_input) { p.input.ValueChanged(p.input_token); p.has_input=false; }
        if(!common) throw;
        p.input=common; subscribe(nso::Format::common);
    }
    std::cout<<"Input report: "<<(p.input.Uuid()==input_uuid?"GameCube 0x0A":"common 0x05")<<".\n";
    std::cout<<"Rumble output: command endpoint handle 0x"<<std::hex<<p.command.AttributeHandle()<<std::dec
             <<"; "<<(p.has_response?"controller replies enabled":"no command replies available")<<".\n";
    if(verbose&&p.session) std::cout<<"  GATT maximum PDU size: "<<p.session.MaxPduSize()<<'\n';
}
BleConnection::~BleConnection()=default;
void BleConnection::rumble(bool on,bool direct) {
    std::lock_guard serial(impl_->command_mutex);
    if(direct) { if(!impl_->combined) throw std::runtime_error("Direct rumble characteristic missing.");
        write(impl_->combined,nso::direct_rumble(impl_->sequence++,on)); }
    else {
        auto& p=*impl_;
        { std::lock_guard lock(p.responses->mutex); p.responses->last.clear(); }
        write(p.command,nso::rumble_command(on));
        if(p.has_response) {
            std::unique_lock lock(p.responses->mutex);
            const bool replied=p.responses->changed.wait_for(lock,250ms,[&] {
                const auto& r=p.responses->last;
                return r.size()>=8 && r[0]==0x0a && r[1]==1 && r[3]==2;
            });
            if(replied && p.responses->last[5]!=0x78)
                throw std::runtime_error("Controller rejected vibration preset (ACK "+std::to_string(p.responses->last[5])+").");
            if(on || p.verbose_rumble) std::cout<<"Rumble "<<(on?"ON":"OFF")<<": "
                <<(replied?"controller acknowledged preset":"Bluetooth write accepted; no controller acknowledgement")<<".\n";
        } else if(on || p.verbose_rumble) std::cout<<"Rumble "<<(on?"ON":"OFF")<<": Bluetooth write accepted (no reply endpoint).\n";
    }
}

void BleConnection::remember(bool replace) {
    auto& p=*impl_; std::lock_guard serial(p.command_mutex);
    p.registered=false;
    if(p.stop&&p.stop->load()) throw std::runtime_error("Pairing cancelled.");
    const auto adapter=wait_result(BluetoothAdapter::GetDefaultAsync(),p.stop);
    if(!adapter||!adapter.IsLowEnergySupported()) throw std::runtime_error("No Bluetooth LE host adapter available for pairing.");
    const auto host=adapter.BluetoothAddress();
    std::optional<nso::PairingRecord> saved;
    if(!replace) saved=nso::load_pairing(p.pairing_file);
    const auto action=nso::pairing_action(saved,p.address,host);
    if(action==nso::PairingAction::reuse) { p.registered=true; std::cout<<"Remembered controller/adapter pairing loaded; no pairing writes sent.\n"; return; }
    if(action==nso::PairingAction::pending) {
        std::cout<<"Pairing commit was not confirmed. Saved key retained; no automatic rewrite. Use Pair / remember to retry explicitly.\n"; return;
    }
    if(!p.has_response) throw std::runtime_error("Pairing needs controller command replies.");
    std::cout<<"Registering this Bluetooth adapter with the controller...\n";
    const auto exchange=[&](const std::vector<std::uint8_t>& packet) {
        const auto sub=packet[3];
        { std::lock_guard lock(p.responses->mutex); p.responses->pairing.clear(); }
        write(p.command,packet,p.stop);
        const auto end=std::chrono::steady_clock::now()+3s;
        std::unique_lock lock(p.responses->mutex);
        for(;;) {
            if(p.stop&&p.stop->load()) throw std::runtime_error("Pairing cancelled.");
            auto& q=p.responses->pairing;
            const auto found=std::find_if(q.begin(),q.end(),[&](const auto& r){return r.size()>=4&&r[0]==0x15&&r[3]==sub;});
            if(found!=q.end()) { auto r=std::move(*found); q.erase(found); return r; }
            if(std::chrono::steady_clock::now()>=end) throw std::runtime_error("Pairing response timed out; not marked successful. Use Pair / remember to retry.");
            p.responses->changed.wait_for(lock,50ms);
        }
    };
    nso::register_host(p.address,host,exchange,[&](const auto& record){nso::save_pairing(p.pairing_file,record);});
    p.registered=true;
    std::cout<<"Persistent host registration acknowledged and saved. Normal wake/reconnect is ready for hardware testing.\n";
}
bool BleConnection::registration_saved() const { return impl_->registered; }
