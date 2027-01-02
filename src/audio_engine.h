#pragma once

#include "dsp_engine.h"

#include <windows.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace audio {

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool isLoopback = false; // True when capturing playback endpoint via WASAPI loopback
};

enum class TestSignal : int {
    Off = 0,
    SplitBassTreble = 1, // Simultaneous 85 Hz bass + 3.2 kHz treble (proves L=Bass / R=Treble!)
    PinkNoise = 2,
    SineSweep = 3
};

class AudioEngine {
public:
    explicit AudioEngine(dsp::DspEngine& dsp);
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    static std::vector<AudioDeviceInfo> enumerateInputDevices();
    static std::vector<AudioDeviceInfo> enumerateOutputDevices();

    // Start live processing. If testSignal != Off, input is generated internally.
    bool start(
        const AudioDeviceInfo& inputDevice,
        const AudioDeviceInfo& outputDevice,
        std::wstring& outError
    );

    void stop();
    bool isRunning() const { return running_.load(std::memory_order_relaxed); }

    void setTestSignal(TestSignal sig) { testSignal_.store(static_cast<int>(sig), std::memory_order_relaxed); }
    TestSignal getTestSignal() const { return static_cast<TestSignal>(testSignal_.load(std::memory_order_relaxed)); }

    std::wstring lastStatus() const;

private:
    void audioThreadFunc(AudioDeviceInfo inputDev, AudioDeviceInfo outputDev);
    void generateTestFrames(float* stereoFrames, size_t numFrames, double sampleRate);
    void setStatus(std::wstring text);

    dsp::DspEngine& dsp_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<int> testSignal_{static_cast<int>(TestSignal::Off)};
    HANDLE stopWakeEvent_ = nullptr;
    std::thread thread_;

    mutable std::mutex statusMutex_;
    std::wstring statusText_ = L"Stopped";
    std::atomic<bool> statusDirty_{false};

    // Test tone generator state (audio thread only)
    double phaseLow_ = 0.0;
    double phaseHigh_ = 0.0;
    double phaseSweep_ = 0.0;
    double sweepFreq_ = 40.0;
    double pinkB0_ = 0.0, pinkB1_ = 0.0, pinkB2_ = 0.0, pinkB3_ = 0.0, pinkB4_ = 0.0, pinkB5_ = 0.0, pinkB6_ = 0.0;
    uint32_t rngState_ = 0x12345678u;
};

} // namespace audio
