#include "dsp_engine.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace dsp {

namespace {
constexpr double kPi = 3.14159265358979323846;

inline double dbToLinear(double db) {
    return std::pow(10.0, db / 20.0);
}

inline double clampFreq(double freqHz, double sampleRate) {
    double maxFreq = sampleRate * 0.45;
    return std::clamp(freqHz, 20.0, maxFreq);
}
} // namespace

DspParams DspParams::MakeSplitBassTreble() {
    DspParams p;
    // Ideal starting values for a 5V USB Class-D amplifier pushing a passive subwoofer + satellite
    p.masterPreampDb = 0.0;      // Clean headroom for 5V rail
    p.bassBoostDb = 6.0;         // Punchy 90 Hz low-shelf (protected by 32 Hz subsonic HPF)
    p.limiterEnabled = true;     // Smooth soft-knee + -0.5 dBFS brickwall limiter
    p.bypass = false;
    p.linkEq = false;

    // Left channel dedicated to Subwoofer (mono-summed, 32 Hz LR4 HPF + 150 Hz LR4 LPF)
    p.left.route = InputRoute::MonoSum;
    p.left.role = ChannelRole::BassLowPass;
    p.left.crossoverLowHz = 150.0;
    p.left.crossoverHighHz = 2500.0;
    p.left.gainDb = 3.0;         // +3.0 dB independent subwoofer gain trim
    p.left.eqGainDb = { 2.0, 4.5, 3.0, 0.5, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };

    // Right channel dedicated to Satellite Speaker (150 Hz LR4 HPF)
    p.right.route = InputRoute::MonoSum;
    p.right.role = ChannelRole::TrebleHighPass;
    p.right.crossoverLowHz = 150.0;
    p.right.crossoverHighHz = 2500.0;
    p.right.gainDb = 0.0;        // 0.0 dB independent satellite gain trim
    p.right.eqGainDb = { 0.0, 0.0, 0.0, 0.0, 0.5, 1.0, 2.0, 2.5, 3.0, 2.5 };
    return p;
}

DspParams DspParams::MakeSwappedTrebleBass() {
    DspParams p = MakeSplitBassTreble();
    std::swap(p.left, p.right);
    return p;
}

DspParams DspParams::MakeRichUsbStereo() {
    DspParams p;
    p.masterPreampDb = 3.0;
    p.bassBoostDb = 4.5;
    p.limiterEnabled = true;
    p.bypass = false;
    p.linkEq = true;
    p.surroundEnabled = true;
    p.surroundWidth = 0.55;
    p.surroundDepth = 0.35;

    std::array<double, kNumEqBands> richCurve = {
        3.5, 4.0, 2.5, 0.5, -0.5, 0.5, 2.0, 3.0, 3.5, 2.5
    };

    p.left.route = InputRoute::Stereo;
    p.left.role = ChannelRole::FullRange;
    p.left.gainDb = 0.0;
    p.left.eqGainDb = richCurve;

    p.right.route = InputRoute::Stereo;
    p.right.role = ChannelRole::FullRange;
    p.right.gainDb = 0.0;
    p.right.eqGainDb = richCurve;
    return p;
}

DspParams DspParams::MakeFlat() {
    DspParams p;
    p.masterPreampDb = 0.0;
    p.bassBoostDb = 0.0;
    p.limiterEnabled = true;
    p.bypass = false;
    p.linkEq = true;
    p.left.route = InputRoute::Stereo;
    p.left.role = ChannelRole::FullRange;
    p.right.route = InputRoute::Stereo;
    p.right.role = ChannelRole::FullRange;
    return p;
}

void Biquad::setLowPassButterworth(double sampleRate, double freqHz) {
    double fc = clampFreq(freqHz, sampleRate);
    double w0 = 2.0 * kPi * fc / sampleRate;
    double cosw = std::cos(w0);
    double sinw = std::sin(w0);
    // Butterworth Q = 1 / sqrt(2) -> cascading two creates Linkwitz-Riley 4th order (LR4)
    double alpha = sinw / std::sqrt(2.0);
    double a0 = 1.0 + alpha;

    b0 = ((1.0 - cosw) * 0.5) / a0;
    b1 = (1.0 - cosw) / a0;
    b2 = ((1.0 - cosw) * 0.5) / a0;
    a1 = (-2.0 * cosw) / a0;
    a2 = (1.0 - alpha) / a0;
}

void Biquad::setHighPassButterworth(double sampleRate, double freqHz) {
    double fc = clampFreq(freqHz, sampleRate);
    double w0 = 2.0 * kPi * fc / sampleRate;
    double cosw = std::cos(w0);
    double sinw = std::sin(w0);
    double alpha = sinw / std::sqrt(2.0);
    double a0 = 1.0 + alpha;

    b0 = ((1.0 + cosw) * 0.5) / a0;
    b1 = -(1.0 + cosw) / a0;
    b2 = ((1.0 + cosw) * 0.5) / a0;
    a1 = (-2.0 * cosw) / a0;
    a2 = (1.0 - alpha) / a0;
}

void Biquad::setPeakingEQ(double sampleRate, double freqHz, double Q, double gainDb) {
    if (std::abs(gainDb) < 0.01) {
        setIdentity();
        return;
    }
    double fc = clampFreq(freqHz, sampleRate);
    double A = std::pow(10.0, gainDb / 40.0);
    double w0 = 2.0 * kPi * fc / sampleRate;
    double cosw = std::cos(w0);
    double sinw = std::sin(w0);
    double alpha = sinw / (2.0 * Q);
    double a0 = 1.0 + alpha / A;

    b0 = (1.0 + alpha * A) / a0;
    b1 = (-2.0 * cosw) / a0;
    b2 = (1.0 - alpha * A) / a0;
    a1 = (-2.0 * cosw) / a0;
    a2 = (1.0 - alpha / A) / a0;
}

void Biquad::setLowShelf(double sampleRate, double freqHz, double slope, double gainDb) {
    if (std::abs(gainDb) < 0.01) {
        setIdentity();
        return;
    }
    double fc = clampFreq(freqHz, sampleRate);
    double A = std::pow(10.0, gainDb / 40.0);
    double w0 = 2.0 * kPi * fc / sampleRate;
    double cosw = std::cos(w0);
    double sinw = std::sin(w0);
    double alpha = sinw / 2.0 * std::sqrt((A + 1.0 / A) * (1.0 / slope - 1.0) + 2.0);
    double twoSqrtAAlpha = 2.0 * std::sqrt(A) * alpha;

    double a0 = (A + 1.0) + (A - 1.0) * cosw + twoSqrtAAlpha;
    b0 = (A * ((A + 1.0) - (A - 1.0) * cosw + twoSqrtAAlpha)) / a0;
    b1 = (2.0 * A * ((A - 1.0) - (A + 1.0) * cosw)) / a0;
    b2 = (A * ((A + 1.0) - (A - 1.0) * cosw - twoSqrtAAlpha)) / a0;
    a1 = (-2.0 * ((A - 1.0) + (A + 1.0) * cosw)) / a0;
    a2 = ((A + 1.0) + (A - 1.0) * cosw - twoSqrtAAlpha) / a0;
}

void Biquad::setHighShelf(double sampleRate, double freqHz, double slope, double gainDb) {
    if (std::abs(gainDb) < 0.01) {
        setIdentity();
        return;
    }
    double fc = clampFreq(freqHz, sampleRate);
    double A = std::pow(10.0, gainDb / 40.0);
    double w0 = 2.0 * kPi * fc / sampleRate;
    double cosw = std::cos(w0);
    double sinw = std::sin(w0);
    double alpha = sinw / 2.0 * std::sqrt((A + 1.0 / A) * (1.0 / slope - 1.0) + 2.0);
    double twoSqrtAAlpha = 2.0 * std::sqrt(A) * alpha;

    double a0 = (A + 1.0) - (A - 1.0) * cosw + twoSqrtAAlpha;
    b0 = (A * ((A + 1.0) + (A - 1.0) * cosw + twoSqrtAAlpha)) / a0;
    b1 = (-2.0 * A * ((A - 1.0) + (A + 1.0) * cosw)) / a0;
    b2 = (A * ((A + 1.0) + (A - 1.0) * cosw - twoSqrtAAlpha)) / a0;
    a1 = (2.0 * ((A - 1.0) - (A + 1.0) * cosw)) / a0;
    a2 = ((A + 1.0) - (A - 1.0) * cosw - twoSqrtAAlpha) / a0;
}

double Biquad::magnitudeAt(double sampleRate, double freqHz) const {
    double w = 2.0 * kPi * freqHz / sampleRate;
    std::complex<double> zm1 = std::polar(1.0, -w);
    std::complex<double> zm2 = std::polar(1.0, -2.0 * w);
    std::complex<double> num = b0 + b1 * zm1 + b2 * zm2;
    std::complex<double> den = 1.0 + a1 * zm1 + a2 * zm2;
    double denMag = std::abs(den);
    if (denMag < 1e-12) return 0.0;
    return std::abs(num) / denMag;
}

void ChannelState::reset() {
    subsonic1.reset();
    subsonic2.reset();
    xoverLow1.reset();
    xoverLow2.reset();
    xoverHigh1.reset();
    xoverHigh2.reset();
    bassShelf.reset();
    for (auto& b : eq) b.reset();
}

void ChannelState::updateCoefficients(double sampleRate, const ChannelConfig& cfg, double bassBoostDb) {
    // Persistent filter states (z1/z2) are intentionally NOT reset here
    // so live parameter changes produce zero clicks or pops across callbacks.
    if (cfg.role == ChannelRole::BassLowPass) {
        // 4th-order (24 dB/oct) Linkwitz-Riley subsonic high-pass at 32 Hz
        // Strips inaudible DC/sub-bass that wastes limited 5V USB amplifier voltage
        subsonic1.setHighPassButterworth(sampleRate, DspEngine::kSubsonicCutoffHz);
        subsonic2.setHighPassButterworth(sampleRate, DspEngine::kSubsonicCutoffHz);
    } else {
        subsonic1.setIdentity();
        subsonic2.setIdentity();
    }

    switch (cfg.role) {
        case ChannelRole::FullRange:
            xoverLow1.setIdentity();
            xoverLow2.setIdentity();
            xoverHigh1.setIdentity();
            xoverHigh2.setIdentity();
            break;
        case ChannelRole::BassLowPass:
            xoverLow1.setLowPassButterworth(sampleRate, cfg.crossoverLowHz);
            xoverLow2.setLowPassButterworth(sampleRate, cfg.crossoverLowHz);
            xoverHigh1.setIdentity();
            xoverHigh2.setIdentity();
            break;
        case ChannelRole::MidBandPass: {
            double lowHz = std::min(cfg.crossoverLowHz, cfg.crossoverHighHz - 20.0);
            double highHz = std::max(cfg.crossoverHighHz, lowHz + 20.0);
            xoverHigh1.setHighPassButterworth(sampleRate, lowHz);
            xoverHigh2.setHighPassButterworth(sampleRate, lowHz);
            xoverLow1.setLowPassButterworth(sampleRate, highHz);
            xoverLow2.setLowPassButterworth(sampleRate, highHz);
            break;
        }
        case ChannelRole::TrebleHighPass:
            xoverHigh1.setHighPassButterworth(sampleRate, cfg.crossoverLowHz);
            xoverHigh2.setHighPassButterworth(sampleRate, cfg.crossoverLowHz);
            xoverLow1.setIdentity();
            xoverLow2.setIdentity();
            break;
    }

    // Apply subwoofer bass boost shelf + sub-punch peak when channel handles low end
    if (cfg.role == ChannelRole::FullRange || cfg.role == ChannelRole::BassLowPass) {
        bassShelf.setLowShelf(sampleRate, 90.0, 0.707, bassBoostDb);
    } else {
        bassShelf.setIdentity();
    }

    for (int i = 0; i < kNumEqBands; ++i) {
        if (i == 0) {
            eq[i].setLowShelf(sampleRate, kEqFreqs[i], 0.85, cfg.eqGainDb[i]);
        } else if (i == kNumEqBands - 1) {
            eq[i].setHighShelf(sampleRate, kEqFreqs[i], 0.85, cfg.eqGainDb[i]);
        } else {
            eq[i].setPeakingEQ(sampleRate, kEqFreqs[i], 1.414, cfg.eqGainDb[i]);
        }
    }

    linearGain = cfg.muted ? 0.0 : dbToLinear(cfg.gainDb) * (cfg.invertPhase ? -1.0 : 1.0);
}

float ChannelState::processSample(float x, const ChannelConfig& cfg) {
    if (cfg.muted) return 0.0f;

    // 1. Subsonic 32 Hz LR4 HPF (subwoofer protection) + matched LR4 active crossover
    if (cfg.role == ChannelRole::BassLowPass) {
        x = subsonic1.process(x);
        x = subsonic2.process(x);
        x = xoverLow1.process(x);
        x = xoverLow2.process(x);
    } else if (cfg.role == ChannelRole::TrebleHighPass) {
        x = xoverHigh1.process(x);
        x = xoverHigh2.process(x);
    } else if (cfg.role == ChannelRole::MidBandPass) {
        x = xoverHigh1.process(x);
        x = xoverHigh2.process(x);
        x = xoverLow1.process(x);
        x = xoverLow2.process(x);
    }

    // 2. Bass boost shelf
    x = bassShelf.process(x);

    // 3. 10-band EQ
    for (int i = 0; i < kNumEqBands; ++i) {
        x = eq[i].process(x);
    }

    // 4. Per-channel amp gain
    return x * static_cast<float>(linearGain);
}

double ChannelState::totalMagnitudeDb(double sampleRate, double freqHz, const ChannelConfig& cfg, double bassBoostDb) const {
    if (cfg.muted) return -60.0;
    // Build temporary filters without disturbing live audio state
    ChannelState tmp;
    tmp.updateCoefficients(sampleRate, cfg, bassBoostDb);
    double mag = 1.0;
    mag *= tmp.subsonic1.magnitudeAt(sampleRate, freqHz);
    mag *= tmp.subsonic2.magnitudeAt(sampleRate, freqHz);
    mag *= tmp.xoverLow1.magnitudeAt(sampleRate, freqHz);
    mag *= tmp.xoverLow2.magnitudeAt(sampleRate, freqHz);
    mag *= tmp.xoverHigh1.magnitudeAt(sampleRate, freqHz);
    mag *= tmp.xoverHigh2.magnitudeAt(sampleRate, freqHz);
    mag *= tmp.bassShelf.magnitudeAt(sampleRate, freqHz);
    for (int i = 0; i < kNumEqBands; ++i) {
        mag *= tmp.eq[i].magnitudeAt(sampleRate, freqHz);
    }
    mag *= dbToLinear(cfg.gainDb);
    if (mag < 1e-6) return -60.0;
    return 20.0 * std::log10(mag);
}

DspEngine::DspEngine() {
    DspParams initial = DspParams::MakeSplitBassTreble();
    setParams(initial);
    // Apply immediately for deterministic startup
    params_ = initial;
    appliedVersion_ = pendingVersion_.load();
    masterLinearGain_ = dbToLinear(params_.masterPreampDb);
    leftState_.updateCoefficients(sampleRate_, params_.left, params_.bassBoostDb);
    rightState_.updateCoefficients(sampleRate_, params_.right, params_.bassBoostDb);

    // Initialize surround Haas delay buffers (max ~40 ms @ 48 kHz, resized in setSampleRate)
    delayFramesL_ = static_cast<size_t>(sampleRate_ * 0.013);
    delayFramesR_ = static_cast<size_t>(sampleRate_ * 0.019);
    size_t bufLen = std::max<size_t>(2048, delayFramesR_ + 64);
    delayBufL_.assign(bufLen, 0.0f);
    delayBufR_.assign(bufLen, 0.0f);
    ambientLpL_.setLowPassButterworth(sampleRate_, 4200.0);
    ambientLpR_.setLowPassButterworth(sampleRate_, 4200.0);
    ambientHpL_.setHighPassButterworth(sampleRate_, 220.0);
    ambientHpR_.setHighPassButterworth(sampleRate_, 220.0);
}

void DspEngine::setSampleRate(double sampleRate) {
    if (sampleRate < 8000.0 || sampleRate > 384000.0) return;
    sampleRate_ = sampleRate;
    leftState_.reset();
    rightState_.reset();
    leftState_.updateCoefficients(sampleRate_, params_.left, params_.bassBoostDb);
    rightState_.updateCoefficients(sampleRate_, params_.right, params_.bassBoostDb);

    delayFramesL_ = std::max<size_t>(1, static_cast<size_t>(sampleRate_ * 0.013));
    delayFramesR_ = std::max<size_t>(1, static_cast<size_t>(sampleRate_ * 0.019));
    size_t bufLen = delayFramesR_ + 64;
    delayBufL_.assign(bufLen, 0.0f);
    delayBufR_.assign(bufLen, 0.0f);
    delayPos_ = 0;
    ambientLpL_.reset();
    ambientLpR_.reset();
    ambientHpL_.reset();
    ambientHpR_.reset();
    ambientLpL_.setLowPassButterworth(sampleRate_, 4200.0);
    ambientLpR_.setLowPassButterworth(sampleRate_, 4200.0);
    ambientHpL_.setHighPassButterworth(sampleRate_, 220.0);
    ambientHpR_.setHighPassButterworth(sampleRate_, 220.0);
}

void DspEngine::setParams(const DspParams& params) {
    int nextIdx = 1 - stagingIndex_.load(std::memory_order_relaxed);
    staging_[nextIdx] = params;
    stagingIndex_.store(nextIdx, std::memory_order_release);
    pendingVersion_.fetch_add(1, std::memory_order_release);
}

DspParams DspEngine::getParams() const {
    int idx = stagingIndex_.load(std::memory_order_acquire);
    return staging_[idx];
}

void DspEngine::resetState() {
    leftState_.reset();
    rightState_.reset();
    std::fill(delayBufL_.begin(), delayBufL_.end(), 0.0f);
    std::fill(delayBufR_.begin(), delayBufR_.end(), 0.0f);
    delayPos_ = 0;
    ambientLpL_.reset();
    ambientLpR_.reset();
    ambientHpL_.reset();
    ambientHpR_.reset();
}

float DspEngine::softLimit(float x, bool& clipped) {
    constexpr float kKneeStart = 0.75f;        // ~-2.5 dBFS transparent knee start
    constexpr float kCeiling = kLimiterCeiling; // -0.5 dBFS (0.94406f) brickwall ceiling
    float ax = std::abs(x);
    if (ax <= kKneeStart) {
        return x;
    }
    if (ax >= kCeiling) {
        clipped = true;
    }
    // Smooth tanh soft-knee clipper tapering strictly to -0.5 dBFS brickwall ceiling
    // Prevents clipped square waves from ever reaching a 5V Class-D USB amplifier chip
    float sign = (x >= 0.0f) ? 1.0f : -1.0f;
    float range = kCeiling - kKneeStart;
    float excess = (ax - kKneeStart) / range;
    float limited = kKneeStart + range * std::tanh(excess);
    return sign * std::clamp(limited, 0.0f, kCeiling);
}

void DspEngine::processBuffer(float* stereoFrames, size_t numFrames) {
    uint32_t ver = pendingVersion_.load(std::memory_order_acquire);
    if (ver != appliedVersion_) {
        int idx = stagingIndex_.load(std::memory_order_acquire);
        params_ = staging_[idx];
        appliedVersion_ = ver;
        masterLinearGain_ = dbToLinear(params_.masterPreampDb);
        leftState_.updateCoefficients(sampleRate_, params_.left, params_.bassBoostDb);
        rightState_.updateCoefficients(sampleRate_, params_.right, params_.bassBoostDb);
    }

    float maxL = 0.0f, maxR = 0.0f;
    double sumSqL = 0.0, sumSqR = 0.0;
    bool clippedL = false, clippedR = false;

    const float masterGain = static_cast<float>(masterLinearGain_);

    for (size_t i = 0; i < numFrames; ++i) {
        float inL = stereoFrames[i * 2];
        float inR = stereoFrames[i * 2 + 1];

        float outL = inL;
        float outR = inR;

        if (!params_.bypass) {
            // Optional 3D Surround Sound (Mid/Side stereo widener + band-limited Haas room depth)
            if (params_.surroundEnabled && !delayBufL_.empty()) {
                double wAmt = std::clamp(params_.surroundWidth, 0.0, 1.0);
                double dAmt = std::clamp(params_.surroundDepth, 0.0, 1.0);

                // Mid/Side widening expands stereo image cleanly
                float mid = 0.5f * (inL + inR);
                float side = 0.5f * (inL - inR);
                float widthFactor = static_cast<float>(1.0 + wAmt * 1.15);
                float wideL = mid + side * widthFactor;
                float wideR = mid - side * widthFactor;

                // Subtle decorrelated Haas cross-delay for spacious room immersion (220 Hz - 4.2 kHz)
                size_t bufLen = delayBufL_.size();
                size_t readL = (delayPos_ + bufLen - delayFramesL_) % bufLen;
                size_t readR = (delayPos_ + bufLen - delayFramesR_) % bufLen;

                float ambL = ambientLpL_.process(ambientHpL_.process(delayBufR_[readR]));
                float ambR = ambientLpR_.process(ambientHpR_.process(delayBufL_[readL]));

                delayBufL_[delayPos_] = wideL;
                delayBufR_[delayPos_] = wideR;
                delayPos_ = (delayPos_ + 1) % bufLen;

                float depthMix = static_cast<float>(dAmt * 0.28);
                inL = wideL + ambL * depthMix;
                inR = wideR - ambR * depthMix; // Inverted cross-reflection gives out-of-speaker 3D width
            }

            auto selectInput = [&](InputRoute route, ChannelRole role, bool isLeft) -> float {
                // Always mono-sum L+R before filtering the subwoofer (BassLowPass) channel
                // so bass panned to either side is captured and sent to the subwoofer.
                if (role == ChannelRole::BassLowPass) {
                    return 0.5f * (inL + inR);
                }
                switch (route) {
                    case InputRoute::MonoSum:   return 0.5f * (inL + inR);
                    case InputRoute::LeftOnly:  return inL;
                    case InputRoute::RightOnly: return inR;
                    case InputRoute::Stereo:
                    default:                    return isLeft ? inL : inR;
                }
            };

            float srcL = selectInput(params_.left.route, params_.left.role, true) * masterGain;
            float srcR = selectInput(params_.right.route, params_.right.role, false) * masterGain;

            outL = leftState_.processSample(srcL, params_.left);
            outR = rightState_.processSample(srcR, params_.right);

            if (params_.limiterEnabled) {
                outL = softLimit(outL, clippedL);
                outR = softLimit(outR, clippedR);
            } else {
                if (std::abs(outL) > 1.0f) clippedL = true;
                if (std::abs(outR) > 1.0f) clippedR = true;
                outL = std::clamp(outL, -1.0f, 1.0f);
                outR = std::clamp(outR, -1.0f, 1.0f);
            }
        }

        stereoFrames[i * 2] = outL;
        stereoFrames[i * 2 + 1] = outR;

        float aL = std::abs(outL);
        float aR = std::abs(outR);
        if (aL > maxL) maxL = aL;
        if (aR > maxR) maxR = aR;
        sumSqL += static_cast<double>(outL) * static_cast<double>(outL);
        sumSqR += static_cast<double>(outR) * static_cast<double>(outR);
    }

    if (numFrames > 0) {
        float prevL = peakL_.load(std::memory_order_relaxed);
        float prevR = peakR_.load(std::memory_order_relaxed);
        peakL_.store(std::max(prevL, maxL), std::memory_order_relaxed);
        peakR_.store(std::max(prevR, maxR), std::memory_order_relaxed);
        rmsL_.store(static_cast<float>(std::sqrt(sumSqL / numFrames)), std::memory_order_relaxed);
        rmsR_.store(static_cast<float>(std::sqrt(sumSqR / numFrames)), std::memory_order_relaxed);
        if (clippedL) clipL_.store(true, std::memory_order_relaxed);
        if (clippedR) clipR_.store(true, std::memory_order_relaxed);
    }
}

MeterSnapshot DspEngine::consumeMeters() {
    MeterSnapshot m;
    m.peakLeft = peakL_.exchange(0.0f, std::memory_order_relaxed);
    m.peakRight = peakR_.exchange(0.0f, std::memory_order_relaxed);
    m.rmsLeft = rmsL_.load(std::memory_order_relaxed);
    m.rmsRight = rmsR_.load(std::memory_order_relaxed);
    m.clippedLeft = clipL_.exchange(false, std::memory_order_relaxed);
    m.clippedRight = clipR_.exchange(false, std::memory_order_relaxed);
    return m;
}

void DspEngine::computeFrequencyResponse(
    int channelIndex,
    const double* freqs,
    double* outDb,
    size_t count
) const {
    DspParams p = getParams();
    if (p.bypass) {
        for (size_t i = 0; i < count; ++i) outDb[i] = 0.0;
        return;
    }

    const ChannelConfig& cfg = (channelIndex == 0) ? p.left : p.right;
    ChannelState tmp;
    for (size_t i = 0; i < count; ++i) {
        outDb[i] = tmp.totalMagnitudeDb(sampleRate_, freqs[i], cfg, p.bassBoostDb) + p.masterPreampDb;
    }
}

} // namespace dsp
