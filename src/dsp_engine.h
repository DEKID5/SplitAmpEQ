#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace dsp {

constexpr int kNumEqBands = 10;
constexpr std::array<double, kNumEqBands> kEqFreqs = {
    31.0, 62.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0
};
constexpr std::array<const wchar_t*, kNumEqBands> kEqLabels = {
    L"31", L"62", L"125", L"250", L"500", L"1k", L"2k", L"4k", L"8k", L"16k"
};

enum class InputRoute : int {
    Stereo = 0,
    MonoSum = 1,
    LeftOnly = 2,
    RightOnly = 3
};

enum class ChannelRole : int {
    FullRange = 0,
    BassLowPass = 1,     // LR4 24 dB/oct Low-Pass
    MidBandPass = 2,     // LR4 High-Pass + Low-Pass
    TrebleHighPass = 3   // LR4 24 dB/oct High-Pass
};

struct ChannelConfig {
    InputRoute route = InputRoute::MonoSum;
    ChannelRole role = ChannelRole::FullRange;
    double crossoverLowHz = 250.0;   // Used by Bass LP (cutoff), Mid BP (low cut), Treble HP (cutoff)
    double crossoverHighHz = 2500.0; // Used by Mid BP (high cut)
    double gainDb = 0.0;             // Per-channel amplifier trim (-18 to +12 dB)
    bool muted = false;
    bool invertPhase = false;
    std::array<double, kNumEqBands> eqGainDb{}; // -12 to +12 dB per band
};

struct DspParams {
    double masterPreampDb = 0.0;     // -12 to +18 dB
    double bassBoostDb = 0.0;        // 0 to +12 dB low-shelf at 90 Hz
    bool limiterEnabled = true;      // Soft-knee limiter to prevent USB speaker clipping
    bool bypass = false;
    bool linkEq = false;

    // 3D Surround Sound / Stereo Immersion
    bool surroundEnabled = false;
    double surroundWidth = 0.55;     // 0.0 to 1.0 (Mid/Side stereo widener)
    double surroundDepth = 0.35;     // 0.0 to 1.0 (Haas micro-delay room ambience)

    ChannelConfig left;
    ChannelConfig right;

    static DspParams MakeSplitBassTreble();
    static DspParams MakeSwappedTrebleBass();
    static DspParams MakeRichUsbStereo();
    static DspParams MakeFlat();
};

// Direct Form II Transposed Biquad filter
struct Biquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0;
    double a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;

    void reset() { z1 = 0.0; z2 = 0.0; }
    void setIdentity() { b0 = 1.0; b1 = 0.0; b2 = 0.0; a1 = 0.0; a2 = 0.0; }

    void setLowPassButterworth(double sampleRate, double freqHz);
    void setHighPassButterworth(double sampleRate, double freqHz);
    void setPeakingEQ(double sampleRate, double freqHz, double Q, double gainDb);
    void setLowShelf(double sampleRate, double freqHz, double slope, double gainDb);
    void setHighShelf(double sampleRate, double freqHz, double slope, double gainDb);

    inline float process(float x) {
        double out = b0 * static_cast<double>(x) + z1;
        z1 = b1 * static_cast<double>(x) - a1 * out + z2;
        z2 = b2 * static_cast<double>(x) - a2 * out;
        return static_cast<float>(out);
    }

    double magnitudeAt(double sampleRate, double freqHz) const;
};

struct ChannelState {
    // Two cascaded 2nd-order Butterworth sections = Linkwitz-Riley 4th-order (24 dB/oct)
    Biquad subsonic1, subsonic2;   // 32 Hz LR4 High-Pass (subwoofer protection for 5V amps)
    Biquad xoverLow1, xoverLow2;
    Biquad xoverHigh1, xoverHigh2;
    Biquad bassShelf;
    std::array<Biquad, kNumEqBands> eq;
    double linearGain = 1.0;

    void reset();
    void updateCoefficients(double sampleRate, const ChannelConfig& cfg, double bassBoostDb);
    float processSample(float x, const ChannelConfig& cfg);
    double totalMagnitudeDb(double sampleRate, double freqHz, const ChannelConfig& cfg, double bassBoostDb) const;
};

struct MeterSnapshot {
    float peakLeft = 0.0f;
    float peakRight = 0.0f;
    float rmsLeft = 0.0f;
    float rmsRight = 0.0f;
    bool clippedLeft = false;
    bool clippedRight = false;
};

class DspEngine {
public:
    static constexpr double kSubsonicCutoffHz = 32.0;    // 4th-order LR4 high-pass on subwoofer path
    static constexpr float kLimiterCeiling = 0.94406088f; // -0.5 dBFS brickwall ceiling for 5V Class-D amps

    DspEngine();

    void setSampleRate(double sampleRate);
    double getSampleRate() const { return sampleRate_.load(std::memory_order_relaxed); }

    void setParams(const DspParams& params);
    DspParams getParams() const;

    // Real-time stereo interleaved float32 processing
    void processBuffer(float* stereoFrames, size_t numFrames);

    // Fetch and reset peak meters for UI rendering
    MeterSnapshot consumeMeters();

    // Calculate combined magnitude response (dB) for drawing the live EQ graph
    void computeFrequencyResponse(
        int channelIndex, // 0 = Left, 1 = Right
        const double* freqs,
        double* outDb,
        size_t count
    ) const;

    void resetState();

private:
    static float softLimit(float x, bool& clipped);

    std::atomic<double> sampleRate_{48000.0};

    // Active params updated safely via version counter / critical copy
    DspParams params_;
    std::atomic<uint32_t> pendingVersion_{0};
    uint32_t appliedVersion_ = 0;

    // Double-buffered params for lock-free audio thread updates
    DspParams staging_[2];
    std::atomic<int> stagingIndex_{0};

    ChannelState leftState_;
    ChannelState rightState_;
    double masterLinearGain_ = 1.0;

    // Surround sound delay lines (Haas stereo ambience)
    std::vector<float> delayBufL_;
    std::vector<float> delayBufR_;
    size_t delayPos_ = 0;
    size_t delayFramesL_ = 624; // ~13 ms @ 48 kHz
    size_t delayFramesR_ = 912; // ~19 ms @ 48 kHz
    Biquad ambientLpL_;
    Biquad ambientLpR_;
    Biquad ambientHpL_;
    Biquad ambientHpR_;

    // Atomic meters (written by audio thread, read/reset by UI thread)
    std::atomic<float> peakL_{0.0f};
    std::atomic<float> peakR_{0.0f};
    std::atomic<float> rmsL_{0.0f};
    std::atomic<float> rmsR_{0.0f};
    std::atomic<bool> clipL_{false};
    std::atomic<bool> clipR_{false};
};

} // namespace dsp
