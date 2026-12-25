// One process per connection. stdout is a binary stream of 12-byte frames.
// EOF on stdin requests cleanup, including when the parent exits unexpectedly.
#define NOMINMAX
#include <windows.h>
#include "sync.h"
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Storage.Streams.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <memory>
#include <thread>

using namespace winrt;
using namespace Windows::Devices::Bluetooth;
using namespace Windows::Devices::Bluetooth::Advertisement;
using namespace Windows::Devices::Bluetooth::GenericAttributeProfile;
using namespace Windows::Storage::Streams;
using namespace std::chrono_literals;

constexpr guid serviceId{"438776a4-8746-449d-b5ac-005c4ad85bb5"};
constexpr guid stateId{"438776a5-8746-449d-b5ac-005c4ad85bb5"};
static std::atomic_bool stopping{false};

static void checkStatus(GattCommunicationStatus status) {
    if (status != GattCommunicationStatus::Success)
        throw std::runtime_error("GATT status " + std::to_string(static_cast<int>(status)));
}

static void emitFrame(IBuffer const& value) {
    if (value.Length() != 12) return;
    uint8_t bytes[12];
    DataReader::FromBuffer(value).ReadBytes(bytes);
    if (fwrite(bytes, 1, sizeof bytes, stdout) != sizeof bytes || fflush(stdout))
        stopping = true;
}

static void receive(BluetoothLEDevice const& device) {
    auto gate = std::make_shared<SnapshotGate>();
    auto status = device.ConnectionStatusChanged(auto_revoke, [gate](auto const& d, auto const&) {
        if (d.ConnectionStatus() == BluetoothConnectionStatus::Disconnected) {
            stopping = true;
            gate->close();
        }
    });

    auto services = device.GetGattServicesForUuidAsync(serviceId, BluetoothCacheMode::Uncached).get();
    checkStatus(services.Status());
    auto service = services.Services().GetAt(0);
    auto chars = service.GetCharacteristicsForUuidAsync(stateId, BluetoothCacheMode::Uncached).get();
    checkStatus(chars.Status());
    auto state = chars.Characteristics().GetAt(0);
    auto changed = state.ValueChanged(auto_revoke, [gate](auto const&, auto const& args) {
        try {
            gate->notify([&] { emitFrame(args.CharacteristicValue()); });
        } catch (...) {
            stopping = true;
        }
    });

    using CCCD = GattClientCharacteristicConfigurationDescriptorValue;
    checkStatus(state.WriteClientCharacteristicConfigurationDescriptorAsync(CCCD::Notify).get());
    try {
        while (!stopping) {
            auto revision = gate->beginRead();
            auto read = state.ReadValueAsync(BluetoothCacheMode::Uncached).get();
            checkStatus(read.Status());
            if (gate->finishRead(revision, [&] { emitFrame(read.Value()); })) break;
            fprintf(stderr, "Notification during initial read, reading again\n");
            std::this_thread::sleep_for(50ms);
        }
        while (!stopping && device.ConnectionStatus() == BluetoothConnectionStatus::Connected)
            std::this_thread::sleep_for(100ms);
    } catch (...) {
        gate->close();
        changed.revoke();
        if (device.ConnectionStatus() == BluetoothConnectionStatus::Connected)
            state.WriteClientCharacteristicConfigurationDescriptorAsync(CCCD::None).get();
        throw;
    }
    gate->close();
    changed.revoke();
    if (device.ConnectionStatus() == BluetoothConnectionStatus::Connected) {
        checkStatus(state.WriteClientCharacteristicConfigurationDescriptorAsync(CCCD::None).get());
        fprintf(stderr, "Unsubscribed\n");
    }
    status.revoke();
    service.Close();
}

int main(int argc, char** argv) try {
    if (argc != 2) return 2;
    init_apartment(apartment_type::multi_threaded);
    bool list = std::string(argv[1]) == "--list";
    uint64_t target = list ? 0 : std::stoull(argv[1], nullptr, 16);
    if (!list) {
        _setmode(_fileno(stdout), _O_BINARY);
        std::thread([] {
            char byte;
            DWORD count;
            ReadFile(GetStdHandle(STD_INPUT_HANDLE), &byte, 1, &count, nullptr);
            stopping = true;
        }).detach();
    }

    // Observe the advertisement first so Windows can resolve unpaired devices.
    auto found = std::make_shared<std::atomic<int>>(-1);
    BluetoothLEAdvertisementWatcher watcher;
    watcher.AdvertisementFilter().Advertisement().ServiceUuids().Append(serviceId);
    auto token = watcher.Received(auto_revoke, [=](auto const&, auto const& args) {
        auto address = args.BluetoothAddress();
        if (list) printf("%012llX\n", static_cast<unsigned long long>(address));
        else if (address == target) *found = static_cast<int>(args.BluetoothAddressType());
    });
    watcher.Start();
    for (int i = 0; i < 100 && !stopping && *found < 0; ++i)
        std::this_thread::sleep_for(100ms);
    watcher.Stop();
    token.revoke();
    if (list || stopping) return 0;
    if (*found < 0) throw std::runtime_error("No matching advertisement in 10 seconds");

    auto device = BluetoothLEDevice::FromBluetoothAddressAsync(
        target, static_cast<BluetoothAddressType>(found->load())).get();
    if (!device) throw std::runtime_error("Cannot open BLE device");
    receive(device);
    device.Close();
    return 0;
} catch (hresult_error const& e) {
    fprintf(stderr, "WinRT: %s\n", to_string(e.message()).c_str());
    return 1;
} catch (std::exception const& e) {
    fprintf(stderr, "%s\n", e.what());
    return 1;
}
