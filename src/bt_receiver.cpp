#include "bt_receiver.h"

#include <windows.h>
#include <shellapi.h>

#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Audio.h>

#include <map>
#include <thread>

using namespace winrt;
using namespace Windows::Devices::Enumeration;
using namespace Windows::Media::Audio;

namespace bt {

struct BluetoothReceiver::Impl {
    std::mutex connMutex;
    // Keep A2DP Sink connections Start()-ed for all paired devices so Windows
    // actively advertises itself as a Bluetooth Speaker (Audio Sink) to phones!
    std::map<std::wstring, AudioPlaybackConnection> startedConnections;
    std::map<std::wstring, winrt::event_token> stateTokens;
    std::wstring activeId;
    std::wstring activeName;
    std::thread worker;
    std::atomic<bool> disconnectRequested{false};

    void joinWorker() {
        if (worker.joinable()) {
            worker.join();
        }
    }

    void closeAllLocked() {
        for (auto& kv : startedConnections) {
            auto it = stateTokens.find(kv.first);
            if (it != stateTokens.end()) {
                try { kv.second.StateChanged(it->second); } catch (...) {}
            }
            try { kv.second.Close(); } catch (...) {}
        }
        startedConnections.clear();
        stateTokens.clear();
        activeId.clear();
        activeName.clear();
    }

    void ensureStartedLocked(const BtDeviceInfo& dev, std::function<void()> onStateChanged, BluetoothReceiver* self) {
        if (startedConnections.find(dev.id) != startedConnections.end()) {
            return;
        }
        auto conn = AudioPlaybackConnection::TryCreateFromId(dev.id);
        if (!conn) return;

        auto token = conn.StateChanged([self, dev, onStateChanged](AudioPlaybackConnection const& sender, Windows::Foundation::IInspectable const&) {
            auto st = sender.State();
            if (st == AudioPlaybackConnectionState::Opened) {
                self->connected_.store(true, std::memory_order_relaxed);
                {
                    std::lock_guard<std::mutex> lk(self->statusMutex_);
                    self->status_ = L"BT: Connected (Audio) • " + dev.name + L" → EQ Active!";
                }
            } else {
                if (self->impl_ && self->impl_->activeId == dev.id) {
                    self->connected_.store(false, std::memory_order_relaxed);
                    std::lock_guard<std::mutex> lk(self->statusMutex_);
                    self->status_ = L"BT: Disconnected • " + dev.name;
                }
            }
            if (onStateChanged) onStateChanged();
        });

        try {
            // Advertise Windows as an A2DP Audio Sink for this device
            conn.Start();
            startedConnections.insert_or_assign(dev.id, conn);
            stateTokens[dev.id] = token;
        } catch (...) {
            try { conn.StateChanged(token); } catch (...) {}
            try { conn.Close(); } catch (...) {}
        }
    }
};

BluetoothReceiver::BluetoothReceiver() : impl_(new Impl()) {}

BluetoothReceiver::~BluetoothReceiver() {
    disconnect();
    impl_->joinWorker();
    {
        std::lock_guard<std::mutex> lock(impl_->connMutex);
        impl_->closeAllLocked();
    }
    delete impl_;
    impl_ = nullptr;
}

std::wstring BluetoothReceiver::statusText() const {
    std::lock_guard<std::mutex> lock(statusMutex_);
    return status_;
}

std::vector<BtDeviceInfo> BluetoothReceiver::scanDevices() {
    std::vector<BtDeviceInfo> list;
    try {
        init_apartment(apartment_type::multi_threaded);
    } catch (...) {}

    try {
        auto selector = AudioPlaybackConnection::GetDeviceSelector();
        auto devices = DeviceInformation::FindAllAsync(selector).get();
        for (uint32_t i = 0; i < devices.Size(); ++i) {
            auto dev = devices.GetAt(i);
            BtDeviceInfo info;
            info.id = dev.Id().c_str();
            info.name = dev.Name().c_str();
            if (info.name.empty()) info.name = L"Bluetooth Audio Device";
            list.push_back(info);
        }

        // Start A2DP Sink listeners for all paired devices immediately
        // so phones recognize the PC as a Bluetooth audio speaker during pairing/reconnecting.
        std::lock_guard<std::mutex> lock(impl_->connMutex);
        for (const auto& d : list) {
            impl_->ensureStartedLocked(d, nullptr, this);
        }
    } catch (const winrt::hresult_error& e) {
        std::lock_guard<std::mutex> lock(statusMutex_);
        status_ = L"BT Error: " + std::wstring(e.message().c_str());
    } catch (...) {
        std::lock_guard<std::mutex> lock(statusMutex_);
        status_ = L"BT: Unable to scan Bluetooth devices";
    }

    if (!connected_.load() && !busy_.load()) {
        std::lock_guard<std::mutex> lock(statusMutex_);
        if (list.empty()) {
            status_ = L"BT: No paired audio phone • Forget & Re-pair with app open";
        } else {
            status_ = L"BT: Advertising Audio Sink • " + std::to_wstring(list.size()) + L" device(s) ready";
        }
    }
    return list;
}

void BluetoothReceiver::connectAsync(const BtDeviceInfo& device, std::function<void()> onStateChanged) {
    if (device.id.empty()) {
        std::lock_guard<std::mutex> lock(statusMutex_);
        status_ = L"BT: Please select a paired Bluetooth device first";
        return;
    }

    if (busy_.load(std::memory_order_relaxed)) {
        {
            std::lock_guard<std::mutex> lock(statusMutex_);
            status_ = L"BT: A connection request is already in progress";
        }
        if (onStateChanged) onStateChanged();
        return;
    }
    impl_->joinWorker();
    impl_->disconnectRequested.store(false, std::memory_order_relaxed);
    busy_.store(true, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(statusMutex_);
        status_ = L"BT: Opening audio link to " + device.name + L"...";
    }
    if (onStateChanged) onStateChanged();

    impl_->worker = std::thread([this, device, onStateChanged]() {
        try {
            init_apartment(apartment_type::multi_threaded);
        } catch (...) {}

        try {
            AudioPlaybackConnection conn{ nullptr };
            {
                std::lock_guard<std::mutex> lock(impl_->connMutex);
                impl_->ensureStartedLocked(device, onStateChanged, this);
                auto it = impl_->startedConnections.find(device.id);
                if (it != impl_->startedConnections.end()) {
                    conn = it->second;
                    impl_->activeId = device.id;
                    impl_->activeName = device.name;
                }
            }

            if (!conn) {
                throw std::runtime_error("Device does not advertise A2DP audio.");
            }

            // Ensure Start() completed before OpenAsync()
            auto startTask = conn.StartAsync();
            startTask.get();

            auto openResult = conn.OpenAsync().get();
            auto st = openResult.Status();
            if (st == AudioPlaybackConnectionOpenResultStatus::Success) {
                connected_.store(true, std::memory_order_relaxed);
                std::lock_guard<std::mutex> lk(statusMutex_);
                status_ = L"BT: Connected (Audio) • " + device.name + L" → EQ Active!";
            } else {
                connected_.store(false, std::memory_order_relaxed);
                std::wstring reason = L"Open failed";
                if (st == AudioPlaybackConnectionOpenResultStatus::DeniedBySystem) {
                    reason = L"Denied by Windows — forget & re-pair phone with app open";
                } else if (st == AudioPlaybackConnectionOpenResultStatus::RequestTimedOut) {
                    reason = L"Timed out — turn BT ON on phone and bring closer";
                } else {
                    reason = L"No audio profile — forget & re-pair phone with app open";
                }
                std::lock_guard<std::mutex> lk(statusMutex_);
                status_ = L"BT: " + reason;
            }
        } catch (const winrt::hresult_error& e) {
            connected_.store(false, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lk(statusMutex_);
            status_ = L"BT Error: " + std::wstring(e.message().c_str());
        } catch (...) {
            connected_.store(false, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lk(statusMutex_);
            status_ = L"BT: Forget & re-pair phone while SplitAmp EQ is open";
        }

        busy_.store(false, std::memory_order_release);
        if (impl_->disconnectRequested.exchange(false, std::memory_order_acq_rel)) {
            {
                std::lock_guard<std::mutex> lock(impl_->connMutex);
                impl_->closeAllLocked();
            }
            connected_.store(false, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(statusMutex_);
            status_ = L"BT: Disconnected";
        }
        if (onStateChanged) onStateChanged();
    });
}

void BluetoothReceiver::disconnect() {
    if (busy_.load(std::memory_order_acquire)) {
        impl_->disconnectRequested.store(true, std::memory_order_release);
        connected_.store(false, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(statusMutex_);
            status_ = L"BT: Disconnecting...";
        }
        if (!busy_.load(std::memory_order_acquire)) {
            impl_->joinWorker();
            std::lock_guard<std::mutex> lock(impl_->connMutex);
            impl_->closeAllLocked();
        } else {
            return;
        }
    } else {
        impl_->joinWorker();
    }
    {
        std::lock_guard<std::mutex> lock(impl_->connMutex);
        impl_->closeAllLocked();
    }
    connected_.store(false, std::memory_order_relaxed);
    busy_.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(statusMutex_);
        status_ = L"BT: Disconnected";
    }
}

void BluetoothReceiver::openBluetoothSettings() {
    ShellExecuteW(nullptr, L"open", L"ms-settings:bluetooth", nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace bt
