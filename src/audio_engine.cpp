#include "audio_engine.h"

#include <windows.h>
#include <initguid.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace audio {

namespace {
constexpr double kPi = 3.14159265358979323846;

std::wstring getDeviceFriendlyName(IMMDevice* device) {
    ComPtr<IPropertyStore> props;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &props))) {
        return L"Unknown Audio Device";
    }
    PROPVARIANT varName;
    PropVariantInit(&varName);
    std::wstring name = L"Unknown Audio Device";
    if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &varName)) && varName.vt == VT_LPWSTR && varName.pwszVal) {
        name = varName.pwszVal;
    }
    PropVariantClear(&varName);
    return name;
}

WAVEFORMATEX makeStereoFloatFormat(DWORD sampleRate) {
    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = sampleRate;
    wfx.wBitsPerSample = 32;
    wfx.nBlockAlign = (wfx.nChannels * wfx.wBitsPerSample) / 8;
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;
    wfx.cbSize = 0;
    return wfx;
}

// Simple lock-free SPSC stereo float ring buffer
class StereoRingBuffer {
public:
    explicit StereoRingBuffer(size_t capacityFrames)
        : cap_(capacityFrames), buf_(capacityFrames * 2, 0.0f) {}

    void push(const float* stereoIn, size_t frames) {
        size_t w = writePos_.load(std::memory_order_relaxed);
        size_t r = readPos_.load(std::memory_order_acquire);
        size_t avail = cap_ - (w - r);
        size_t toWrite = std::min(frames, avail);
        for (size_t i = 0; i < toWrite; ++i) {
            size_t idx = ((w + i) % cap_) * 2;
            buf_[idx] = stereoIn[i * 2];
            buf_[idx + 1] = stereoIn[i * 2 + 1];
        }
        writePos_.store(w + toWrite, std::memory_order_release);
    }

    size_t pop(float* stereoOut, size_t frames) {
        size_t r = readPos_.load(std::memory_order_relaxed);
        size_t w = writePos_.load(std::memory_order_acquire);
        size_t avail = w - r;
        size_t toRead = std::min(frames, avail);
        for (size_t i = 0; i < toRead; ++i) {
            size_t idx = ((r + i) % cap_) * 2;
            stereoOut[i * 2] = buf_[idx];
            stereoOut[i * 2 + 1] = buf_[idx + 1];
        }
        // Zero-fill underrun frames cleanly
        for (size_t i = toRead; i < frames; ++i) {
            stereoOut[i * 2] = 0.0f;
            stereoOut[i * 2 + 1] = 0.0f;
        }
        readPos_.store(r + toRead, std::memory_order_release);
        return toRead;
    }

    size_t available() const {
        return writePos_.load(std::memory_order_acquire) - readPos_.load(std::memory_order_acquire);
    }

private:
    size_t cap_;
    std::vector<float> buf_;
    std::atomic<size_t> writePos_{0};
    std::atomic<size_t> readPos_{0};
};

std::wstring getDeviceId(IMMDevice* device) {
    LPWSTR rawId = nullptr;
    if (SUCCEEDED(device->GetId(&rawId)) && rawId) {
        std::wstring res(rawId);
        CoTaskMemFree(rawId);
        return res;
    }
    return L"";
}

} // namespace

AudioEngine::AudioEngine(dsp::DspEngine& dsp) : dsp_(dsp) {}

AudioEngine::~AudioEngine() {
    stop();
}

std::vector<AudioDeviceInfo> AudioEngine::enumerateOutputDevices() {
    std::vector<AudioDeviceInfo> result;
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool uninit = SUCCEEDED(hr);

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
        if (uninit) CoUninitialize();
        return result;
    }

    ComPtr<IMMDeviceCollection> collection;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection))) {
        UINT count = 0;
        collection->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> dev;
            if (SUCCEEDED(collection->Item(i, &dev))) {
                AudioDeviceInfo info;
                info.id = getDeviceId(dev.Get());
                info.name = getDeviceFriendlyName(dev.Get());
                info.isLoopback = false;
                result.push_back(std::move(info));
            }
        }
    }

    if (uninit) CoUninitialize();
    return result;
}

std::vector<AudioDeviceInfo> AudioEngine::enumerateInputDevices() {
    std::vector<AudioDeviceInfo> result;

    // Built-in test generator option first so user can always verify L/R split easily
    result.push_back({ L"__TEST_TONE__", L"[Built-in] Test Generator (No Input Needed)", false });

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool uninit = SUCCEEDED(hr);

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
        if (uninit) CoUninitialize();
        return result;
    }

    // Standard capture devices (Stereo Mix, VB-Cable Output, Mic, Line-In)
    ComPtr<IMMDeviceCollection> capColl;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &capColl))) {
        UINT count = 0;
        capColl->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> dev;
            if (SUCCEEDED(capColl->Item(i, &dev))) {
                AudioDeviceInfo info;
                info.id = getDeviceId(dev.Get());
                info.name = L"[Input] " + getDeviceFriendlyName(dev.Get());
                info.isLoopback = false;
                result.push_back(std::move(info));
            }
        }
    }

    // Loopback capture from any render device
    ComPtr<IMMDeviceCollection> renColl;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &renColl))) {
        UINT count = 0;
        renColl->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> dev;
            if (SUCCEEDED(renColl->Item(i, &dev))) {
                AudioDeviceInfo info;
                info.id = getDeviceId(dev.Get());
                info.name = L"[Loopback] " + getDeviceFriendlyName(dev.Get());
                info.isLoopback = true;
                result.push_back(std::move(info));
            }
        }
    }

    if (uninit) CoUninitialize();
    return result;
}

bool AudioEngine::start(
    const AudioDeviceInfo& inputDevice,
    const AudioDeviceInfo& outputDevice,
    std::wstring& outError
) {
    stop();

    if (outputDevice.id.empty()) {
        outError = L"Please select an output speaker or headphone device.";
        return false;
    }

    bool usingBuiltInTone = (inputDevice.id == L"__TEST_TONE__");
    if (!usingBuiltInTone && inputDevice.isLoopback && inputDevice.id == outputDevice.id) {
        outError = L"Feedback loop prevented!\n\n"
                   L"You selected Loopback on the SAME device as Output.\n"
                   L"Choose one of these:\n"
                   L"• Pick a different Loopback/Input device (e.g., Stereo Mix or VB-Cable) -> Output: USB Speaker\n"
                   L"• Or select [Built-in] Test Generator to verify L=Bass / R=Treble\n"
                   L"• Or click 'Apply / Export Equalizer APO' for direct zero-latency processing on this USB speaker.";
        return false;
    }

    if (usingBuiltInTone && testSignal_.load() == static_cast<int>(TestSignal::Off)) {
        outError = L"Test Tone is set to 'Off'.\n\n"
                   L"• To test L=Bass / R=Treble, change 'Test Tone' to 'Bass + Treble Split' (gentle volume).\n"
                   L"• To process real music/audio, pick a Loopback or Input device (like Stereo Mix / VB-Cable),\n"
                   L"  or click 'Export APO Config' for system-wide processing directly on your USB speaker.";
        return false;
    }

    stopWakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!stopWakeEvent_) {
        outError = L"Could not create the audio engine stop event.";
        return false;
    }

    stopRequested_.store(false, std::memory_order_relaxed);
    running_.store(true, std::memory_order_relaxed);
    dsp_.resetState();

    thread_ = std::thread(&AudioEngine::audioThreadFunc, this, inputDevice, outputDevice);
    return true;
}

void AudioEngine::stop() {
    stopRequested_.store(true, std::memory_order_relaxed);
    if (stopWakeEvent_) {
        SetEvent(stopWakeEvent_);
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    running_.store(false, std::memory_order_relaxed);
    if (stopWakeEvent_) {
        CloseHandle(stopWakeEvent_);
        stopWakeEvent_ = nullptr;
    }
    setStatus(L"Stopped");
}

std::wstring AudioEngine::lastStatus() const {
    std::lock_guard<std::mutex> lock(statusMutex_);
    return statusText_;
}

void AudioEngine::setStatus(std::wstring text) {
    std::lock_guard<std::mutex> lock(statusMutex_);
    statusText_ = std::move(text);
}

void AudioEngine::generateTestFrames(float* stereoFrames, size_t numFrames, double sampleRate) {
    TestSignal sig = static_cast<TestSignal>(testSignal_.load(std::memory_order_relaxed));
    for (size_t i = 0; i < numFrames; ++i) {
        float sample = 0.0f;
        switch (sig) {
            case TestSignal::SplitBassTreble: {
                // Combine deep 85 Hz bass + crisp 3.2 kHz treble in BOTH channels
                // With L=Bass Low-Pass and R=Treble High-Pass, the Left speaker plays ONLY bass
                // and the Right speaker plays ONLY treble!
                double sLow = 0.16 * std::sin(phaseLow_);
                double sHigh = 0.09 * std::sin(phaseHigh_);
                sample = static_cast<float>(sLow + sHigh);
                phaseLow_ += 2.0 * kPi * 85.0 / sampleRate;
                phaseHigh_ += 2.0 * kPi * 3200.0 / sampleRate;
                if (phaseLow_ > 2.0 * kPi) phaseLow_ -= 2.0 * kPi;
                if (phaseHigh_ > 2.0 * kPi) phaseHigh_ -= 2.0 * kPi;
                break;
            }
            case TestSignal::PinkNoise: {
                // Paul Kellet's refined pink noise filter
                rngState_ = rngState_ * 1664525u + 1013904223u;
                double white = (static_cast<double>(rngState_) / 2147483648.0) - 1.0;
                pinkB0_ = 0.99886 * pinkB0_ + white * 0.0555179;
                pinkB1_ = 0.99332 * pinkB1_ + white * 0.0750759;
                pinkB2_ = 0.96900 * pinkB2_ + white * 0.1538520;
                pinkB3_ = 0.86650 * pinkB3_ + white * 0.3104856;
                pinkB4_ = 0.55000 * pinkB4_ + white * 0.5329522;
                pinkB5_ = -0.7616 * pinkB5_ - white * 0.0168980;
                double pink = (pinkB0_ + pinkB1_ + pinkB2_ + pinkB3_ + pinkB4_ + pinkB5_ + pinkB6_ + white * 0.5362) * 0.03;
                pinkB6_ = white * 0.115926;
                sample = static_cast<float>(pink);
                break;
            }
            case TestSignal::SineSweep: {
                sample = static_cast<float>(0.14 * std::sin(phaseSweep_));
                phaseSweep_ += 2.0 * kPi * sweepFreq_ / sampleRate;
                if (phaseSweep_ > 2.0 * kPi) phaseSweep_ -= 2.0 * kPi;
                sweepFreq_ *= 1.00008;
                if (sweepFreq_ > 8000.0) sweepFreq_ = 40.0;
                break;
            }
            case TestSignal::Off:
            default:
                sample = 0.0f;
                break;
        }
        stereoFrames[i * 2] = sample;
        stereoFrames[i * 2 + 1] = sample;
    }
}

void AudioEngine::audioThreadFunc(AudioDeviceInfo inputDev, AudioDeviceInfo outputDev) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    DWORD taskIdx = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);

    HANDLE renderEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE captureEvent = nullptr;

    auto cleanup = [&]() {
        if (captureEvent) CloseHandle(captureEvent);
        if (renderEvent) CloseHandle(renderEvent);
        if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
        running_.store(false, std::memory_order_relaxed);
        CoUninitialize();
    };

    if (!renderEvent) {
        setStatus(L"Error: Could not create output audio event");
        cleanup();
        return;
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
        setStatus(L"Error: Failed to create MMDeviceEnumerator");
        cleanup();
        return;
    }

    // Open Render (Output) Device
    ComPtr<IMMDevice> renderDev;
    if (FAILED(enumerator->GetDevice(outputDev.id.c_str(), &renderDev))) {
        setStatus(L"Error: Could not open output device");
        cleanup();
        return;
    }

    ComPtr<IAudioClient> renderClient;
    if (FAILED(renderDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(renderClient.GetAddressOf())))) {
        setStatus(L"Error: Could not activate output IAudioClient");
        cleanup();
        return;
    }

    WAVEFORMATEX* outputMixFormat = nullptr;
    if (FAILED(renderClient->GetMixFormat(&outputMixFormat)) || !outputMixFormat) {
        setStatus(L"Error: Could not read the selected output device format");
        cleanup();
        return;
    }
    DWORD kSampleRate = outputMixFormat->nSamplesPerSec;
    CoTaskMemFree(outputMixFormat);
    if (kSampleRate == 0) {
        setStatus(L"Error: The selected output device reported an invalid sample rate");
        cleanup();
        return;
    }
    dsp_.setSampleRate(static_cast<double>(kSampleRate));

    WAVEFORMATEX wfx = makeStereoFloatFormat(kSampleRate);
    REFERENCE_TIME bufferDuration = 200000;
    DWORD renderFlags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                        AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY |
                        AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
    if (FAILED(renderClient->Initialize(AUDCLNT_SHAREMODE_SHARED, renderFlags, bufferDuration, 0, &wfx, nullptr))) {
        setStatus(L"Error: Failed to initialize output audio stream. Check that the selected speaker is connected and enabled.");
        cleanup();
        return;
    }
    if (FAILED(renderClient->SetEventHandle(renderEvent))) {
        setStatus(L"Error: Could not attach the output audio event");
        cleanup();
        return;
    }

    UINT32 renderBufFrames = 0;
    renderClient->GetBufferSize(&renderBufFrames);

    ComPtr<IAudioRenderClient> renderSvc;
    if (FAILED(renderClient->GetService(IID_PPV_ARGS(&renderSvc)))) {
        setStatus(L"Error: Could not get IAudioRenderClient");
        cleanup();
        return;
    }

    // Open Capture (Input) Device if not using built-in test tone
    bool useToneOnly = (inputDev.id == L"__TEST_TONE__");
    ComPtr<IAudioClient> capClient;
    ComPtr<IAudioCaptureClient> capSvc;
    StereoRingBuffer ring(kSampleRate / 5); // 200 ms absorbs short scheduling and Bluetooth clock jitter

    if (!useToneOnly) {
        ComPtr<IMMDevice> captureDev;
        if (FAILED(enumerator->GetDevice(inputDev.id.c_str(), &captureDev))) {
            setStatus(L"Error: Could not open input device");
            cleanup();
            return;
        }
        if (FAILED(captureDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(capClient.GetAddressOf())))) {
            setStatus(L"Error: Could not activate input IAudioClient");
            cleanup();
            return;
        }

        DWORD capFlags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if (inputDev.isLoopback) {
            capFlags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
        }
        captureEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!captureEvent) {
            setStatus(L"Error: Could not create input audio event");
            cleanup();
            return;
        }
        capFlags |= AUDCLNT_STREAMFLAGS_EVENTCALLBACK;

        if (FAILED(capClient->Initialize(AUDCLNT_SHAREMODE_SHARED, capFlags, bufferDuration, 0, &wfx, nullptr))) {
            setStatus(L"Error: Failed to initialize input/loopback stream");
            cleanup();
            return;
        }
        if (FAILED(capClient->SetEventHandle(captureEvent))) {
            setStatus(L"Error: Could not attach the input audio event");
            cleanup();
            return;
        }
        if (FAILED(capClient->GetService(IID_PPV_ARGS(&capSvc)))) {
            setStatus(L"Error: Could not get IAudioCaptureClient");
            cleanup();
            return;
        }
        if (FAILED(capClient->Start())) {
            setStatus(L"Error: Could not start input/loopback stream");
            cleanup();
            return;
        }
    }

    if (FAILED(renderClient->Start())) {
        setStatus(L"Error: Could not start output stream");
        cleanup();
        return;
    }
    setStatus(useToneOnly
        ? L"Running • Test Generator → " + outputDev.name
        : L"Running • Live DSP → " + outputDev.name);

    std::vector<float> workBuf(renderBufFrames * 2, 0.0f);

    HANDLE waitEvents[3] = { stopWakeEvent_, renderEvent, captureEvent };
    DWORD waitCount = captureEvent ? 3 : 2;
    while (!stopRequested_.load(std::memory_order_relaxed)) {
        DWORD waitResult = WaitForMultipleObjects(waitCount, waitEvents, FALSE, INFINITE);
        if (waitResult == WAIT_OBJECT_0 || stopRequested_.load(std::memory_order_relaxed)) {
            break;
        }
        if (waitResult == WAIT_FAILED) {
            setStatus(L"Error: Waiting for audio events failed");
            break;
        }
        bool renderReady = waitResult == WAIT_OBJECT_0 + 1;

        // Drain capture packets into ring buffer
        if (capSvc) {
            UINT32 pktLen = 0;
            while (SUCCEEDED(capSvc->GetNextPacketSize(&pktLen)) && pktLen > 0) {
                BYTE* data = nullptr;
                UINT32 framesAvail = 0;
                DWORD flags = 0;
                if (SUCCEEDED(capSvc->GetBuffer(&data, &framesAvail, &flags, nullptr, nullptr))) {
                    if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                        std::vector<float> zeros(framesAvail * 2, 0.0f);
                        ring.push(zeros.data(), framesAvail);
                    } else if (data && framesAvail > 0) {
                        ring.push(reinterpret_cast<const float*>(data), framesAvail);
                    }
                    capSvc->ReleaseBuffer(framesAvail);
                } else {
                    break;
                }
            }
        }

        // Write processed audio to render buffer
        UINT32 padding = 0;
        if (renderReady && SUCCEEDED(renderClient->GetCurrentPadding(&padding))) {
            UINT32 framesToWrite = (renderBufFrames > padding) ? (renderBufFrames - padding) : 0;
            if (framesToWrite > 0) {
                BYTE* outData = nullptr;
                if (SUCCEEDED(renderSvc->GetBuffer(framesToWrite, &outData)) && outData) {
                    if (workBuf.size() < static_cast<size_t>(framesToWrite) * 2) {
                        workBuf.resize(static_cast<size_t>(framesToWrite) * 2);
                    }

                    bool toneActive = (testSignal_.load(std::memory_order_relaxed) != static_cast<int>(TestSignal::Off));
                    if (useToneOnly) {
                        generateTestFrames(workBuf.data(), framesToWrite, static_cast<double>(kSampleRate));
                    } else if (toneActive) {
                        generateTestFrames(workBuf.data(), framesToWrite, static_cast<double>(kSampleRate));
                    } else {
                        ring.pop(workBuf.data(), framesToWrite);
                    }

                    dsp_.processBuffer(workBuf.data(), framesToWrite);
                    std::copy_n(workBuf.data(), static_cast<size_t>(framesToWrite) * 2, reinterpret_cast<float*>(outData));
                    renderSvc->ReleaseBuffer(framesToWrite, 0);
                }
            }
        }
    }

    renderClient->Stop();
    if (capClient) capClient->Stop();
    if (stopRequested_.load(std::memory_order_relaxed)) {
        setStatus(L"Stopped");
    }
    cleanup();
}

} // namespace audio
