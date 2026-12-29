#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace bt {

struct BtDeviceInfo {
    std::wstring id;
    std::wstring name;
};

class BluetoothReceiver {
public:
    BluetoothReceiver();
    ~BluetoothReceiver();

    BluetoothReceiver(const BluetoothReceiver&) = delete;
    BluetoothReceiver& operator=(const BluetoothReceiver&) = delete;

    // Enumerate paired Bluetooth devices that support Audio Playback Connection (A2DP Sink)
    std::vector<BtDeviceInfo> scanDevices();

    // Connect / disconnect selected phone (non-blocking worker thread)
    void connectAsync(const BtDeviceInfo& device, std::function<void()> onStateChanged = nullptr);
    void disconnect();

    bool isConnected() const { return connected_.load(std::memory_order_relaxed); }
    bool isBusy() const { return busy_.load(std::memory_order_relaxed); }
    std::wstring statusText() const;

    // Open Windows Bluetooth Settings so user can pair a new mobile phone
    static void openBluetoothSettings();

private:
    struct Impl;
    Impl* impl_ = nullptr;

    std::atomic<bool> connected_{false};
    std::atomic<bool> busy_{false};
    mutable std::mutex statusMutex_;
    std::wstring status_ = L"BT: Idle • Select a paired phone to connect";
};

} // namespace bt
