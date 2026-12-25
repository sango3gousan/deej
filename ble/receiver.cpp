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
#include <map>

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
    struct Scan {
        std::mutex lock;
        std::map<uint64_t, BluetoothAddressType> matches;
        unsigned packets = 0;
        std::atomic<int> error{-1};
    };
    auto scan = std::make_shared<Scan>();
    BluetoothLEAdvertisementWatcher watcher;
    // The XIAO puts its name in the scan response. Windows may deliver
    // that separately from the packet containing the service UUID.
    watcher.ScanningMode(BluetoothLEScanningMode::Active);
    auto stopped = watcher.Stopped(auto_revoke, [scan](auto const&, auto const& args) {
        scan->error = static_cast<int>(args.Error());
    });
    auto token = watcher.Received(auto_revoke, [=](auto const&, auto const& args) {
        auto address = args.BluetoothAddress();
        std::lock_guard guard(scan->lock);
        ++scan->packets;
        if (!list && address != target) return;
        auto ad = args.Advertisement();
        uint32_t index = 0;
        // Only a discovery hint. receive() requires both exact GATT UUIDs.
        if (ad.ServiceUuids().IndexOf(serviceId, index) || ad.LocalName() == L"deej Wireless")
            scan->matches[address] = args.BluetoothAddressType();
    });
    if (list) fprintf(stderr, "Scanning for deej Wireless (10 seconds)...\n");
    watcher.Start();
    for (int i = 0; i < 100 && !stopping && scan->error < 0; ++i) {
        std::this_thread::sleep_for(100ms);
        std::lock_guard guard(scan->lock);
        if (!list && !scan->matches.empty()) break;
    }
    bool aborted = watcher.Status() == BluetoothLEAdvertisementWatcherStatus::Aborted;
    watcher.Stop();
    token.revoke();
    stopped.revoke();
    if (stopping) return 0;
    if (aborted || scan->error > 0) {
        const char* reason = "Check Bluetooth and adapter";
        const int code = scan->error.load();
        switch (static_cast<BluetoothError>(code)) {
        case BluetoothError::DisabledByUser: reason = "Bluetooth disabled by user"; break;
        case BluetoothError::RadioNotAvailable: reason = "Bluetooth radio unavailable"; break;
        case BluetoothError::DisabledByPolicy: reason = "Bluetooth disabled by policy"; break;
        case BluetoothError::ConsentRequired: reason = "Bluetooth permission required"; break;
        default: break;
        }
        fprintf(stderr, "Windows BLE scan aborted (BluetoothError %d): %s.\n", code, reason);
        return 1;
    }
    BluetoothAddressType type;
    {
        std::lock_guard guard(scan->lock);
        if (!scan->packets)
            throw std::runtime_error("No BLE packets received. Check PC Bluetooth, adapter and antenna.");
        if (scan->matches.empty()) {
            fprintf(stderr, "Received %u BLE packets but no matching deej. Disconnect other clients and check XIAO power.\n",
                    scan->packets);
            return 1;
        }
        if (list) {
            for (auto const& entry : scan->matches)
                printf("%012llX\n", static_cast<unsigned long long>(entry.first));
            return 0;
        }
        type = scan->matches.at(target);
    }

    auto device = BluetoothLEDevice::FromBluetoothAddressAsync(
        target, type).get();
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
