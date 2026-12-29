#include "dsp_engine.h"
#include "presets.h"

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

namespace {
constexpr double kPi = 3.14159265358979323846;

struct RmsResult {
    double left;
    double right;
};

RmsResult measureSine(dsp::DspEngine& engine, double freqHz, float amp = 0.4f) {
    constexpr double sr = 48000.0;
    constexpr size_t totalFrames = 4800; // 100 ms (settles filters cleanly)
    constexpr size_t skipFrames = 2400;  // measure second half
    engine.setSampleRate(sr);
    engine.resetState();

    std::vector<float> buf(totalFrames * 2, 0.0f);
    for (size_t i = 0; i < totalFrames; ++i) {
        float s = amp * static_cast<float>(std::sin(2.0 * kPi * freqHz * i / sr));
        buf[i * 2] = s;
        buf[i * 2 + 1] = s;
    }

    engine.processBuffer(buf.data(), totalFrames);

    double sumL = 0.0, sumR = 0.0;
    size_t count = totalFrames - skipFrames;
    for (size_t i = skipFrames; i < totalFrames; ++i) {
        double l = buf[i * 2];
        double r = buf[i * 2 + 1];
        sumL += l * l;
        sumR += r * r;
    }
    return { std::sqrt(sumL / count), std::sqrt(sumR / count) };
}
} // namespace

int main() {
    dsp::DspEngine engine;
    auto split = dsp::DspParams::MakeSplitBassTreble();
    engine.setParams(split);

    // 1. Test 80 Hz Bass -> should be STRONG on Left, heavily attenuated on Right
    auto bass = measureSine(engine, 80.0);
    std::cout << "[80 Hz Bass]   Left RMS=" << bass.left << "  Right RMS=" << bass.right << "\n";
    if (bass.left < 0.25 || bass.right > bass.left * 0.15) {
        std::cerr << "FAIL: Bass did not route predominantly to Left channel!\n";
        return 1;
    }

    // 2. Test 3000 Hz Treble -> should be STRONG on Right, heavily attenuated on Left
    auto treble = measureSine(engine, 3000.0);
    std::cout << "[3 kHz Treble] Left RMS=" << treble.left << "  Right RMS=" << treble.right << "\n";
    if (treble.right < 0.25 || treble.left > treble.right * 0.15) {
        std::cerr << "FAIL: Treble did not route predominantly to Right channel!\n";
        return 1;
    }

    // 3. Test Soft Limiter prevents clipping at extreme +18 dB preamp
    auto hot = dsp::DspParams::MakeRichUsbStereo();
    hot.masterPreampDb = 18.0;
    hot.limiterEnabled = true;
    engine.setParams(hot);
    auto hotRes = measureSine(engine, 1000.0, 0.9f);
    std::cout << "[+18 dB Limit] Left RMS=" << hotRes.left << "  Right RMS=" << hotRes.right << "\n";
    if (hotRes.left > 1.0 || hotRes.right > 1.0) {
        std::cerr << "FAIL: Soft limiter allowed signal above 1.0!\n";
        return 1;
    }

    // 4. Test Mute toggle completely silences Left while Right keeps playing
    auto mutedL = dsp::DspParams::MakeFlat();
    mutedL.left.muted = true;
    engine.setParams(mutedL);
    auto muteRes = measureSine(engine, 1000.0, 0.4f);
    std::cout << "[Mute Left]    Left RMS=" << muteRes.left << "  Right RMS=" << muteRes.right << "\n";
    if (muteRes.left > 1e-4 || muteRes.right < 0.2f) {
        std::cerr << "FAIL: Mute Left toggle did not silence Left channel!\n";
        return 1;
    }

    // 5. Test Phase Invert flips polarity cleanly
    auto inv = dsp::DspParams::MakeFlat();
    inv.left.invertPhase = true;
    inv.limiterEnabled = false;
    engine.setParams(inv);
    std::vector<float> pbuf(200, 0.0f);
    for (size_t i = 0; i < 100; ++i) {
        pbuf[i * 2] = 0.25f;
        pbuf[i * 2 + 1] = 0.25f;
    }
    engine.processBuffer(pbuf.data(), 100);
    if (std::abs(pbuf[100] + 0.25f) > 1e-4 || std::abs(pbuf[101] - 0.25f) > 1e-4) {
        std::cerr << "FAIL: Phase invert toggle did not invert Left channel!\n";
        return 1;
    }
    std::cout << "[Phase Invert] Left=" << pbuf[100] << "  Right=" << pbuf[101] << "\n";

    // 6. Test 3D Surround Sound widens stereo difference signal
    auto dry = dsp::DspParams::MakeFlat();
    dry.surroundEnabled = false;
    engine.setParams(dry);
    std::vector<float> sDry(4800 * 2, 0.0f);
    for (size_t i = 0; i < 4800; ++i) {
        float s = 0.2f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));
        sDry[i * 2] = s;       // Pure anti-phase stereo signal
        sDry[i * 2 + 1] = -s;
    }
    engine.processBuffer(sDry.data(), 4800);
    double dryDiff = 0.0;
    for (size_t i = 2400; i < 4800; ++i) {
        double d = sDry[i * 2] - sDry[i * 2 + 1];
        dryDiff += d * d;
    }
    dryDiff = std::sqrt(dryDiff / 2400.0);

    auto sur = dsp::DspParams::MakeFlat();
    sur.surroundEnabled = true;
    sur.surroundWidth = 0.8;
    sur.surroundDepth = 0.6;
    engine.setParams(sur);
    std::vector<float> sSur(4800 * 2, 0.0f);
    for (size_t i = 0; i < 4800; ++i) {
        float s = 0.2f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));
        sSur[i * 2] = s;
        sSur[i * 2 + 1] = -s;
    }
    engine.processBuffer(sSur.data(), 4800);
    double surDiff = 0.0;
    for (size_t i = 2400; i < 4800; ++i) {
        double d = sSur[i * 2] - sSur[i * 2 + 1];
        surDiff += d * d;
    }
    surDiff = std::sqrt(surDiff / 2400.0);
    std::cout << "[3D Surround]  Dry Width RMS=" << dryDiff << "  Surround Width RMS=" << surDiff << "\n";
    if (surDiff <= dryDiff * 1.25) {
        std::cerr << "FAIL: 3D Surround did not widen stereo image!\n";
        return 1;
    }

    // 7. Test 32 Hz LR4 Subsonic High-Pass attenuates 16 Hz waste energy on subwoofer path
    auto sub = dsp::DspParams::MakeSplitBassTreble();
    engine.setParams(sub);
    auto infrasonic = measureSine(engine, 16.0, 0.4f);
    auto audibleBass = measureSine(engine, 80.0, 0.4f);
    std::cout << "[Subsonic 16Hz] Left RMS=" << infrasonic.left << "  vs 80Hz RMS=" << audibleBass.left << "\n";
    if (infrasonic.left > audibleBass.left * 0.20) {
        std::cerr << "FAIL: 32 Hz LR4 subsonic filter did not attenuate 16 Hz sub-bass!\n";
        return 1;
    }

    // 8. Test Mono Bass Summing captures bass panned hard-Right onto Left subwoofer even if route=LeftOnly
    auto panned = dsp::DspParams::MakeSplitBassTreble();
    panned.left.route = dsp::InputRoute::LeftOnly; // Must still mono-sum for BassLowPass!
    engine.setParams(panned);
    engine.setSampleRate(48000.0);
    engine.resetState();
    std::vector<float> panBuf(4800 * 2, 0.0f);
    for (size_t i = 0; i < 4800; ++i) {
        float s = 0.4f * static_cast<float>(std::sin(2.0 * kPi * 80.0 * i / 48000.0));
        panBuf[i * 2] = 0.0f;      // Silence on Left input
        panBuf[i * 2 + 1] = s;     // 80 Hz bass panned hard Right
    }
    engine.processBuffer(panBuf.data(), 4800);
    double panSumL = 0.0;
    for (size_t i = 2400; i < 4800; ++i) {
        panSumL += panBuf[i * 2] * panBuf[i * 2];
    }
    double panRmsL = std::sqrt(panSumL / 2400.0);
    std::cout << "[Mono Sum Pan] Right-only 80Hz -> Sub Left RMS=" << panRmsL << "\n";
    if (panRmsL < 0.20) {
        std::cerr << "FAIL: Mono bass summing missed bass panned to Right channel!\n";
        return 1;
    }

    // 9. Test -0.5 dBFS (0.94406) brickwall ceiling strictly holds on extreme +18 dB peak input
    auto ceilTest = dsp::DspParams::MakeRichUsbStereo();
    ceilTest.masterPreampDb = 18.0;
    ceilTest.limiterEnabled = true;
    engine.setParams(ceilTest);
    engine.setSampleRate(48000.0);
    engine.resetState();
    std::vector<float> peakBuf(2048 * 2, 0.0f);
    for (size_t i = 0; i < 2048; ++i) {
        float s = 0.95f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));
        peakBuf[i * 2] = s;
        peakBuf[i * 2 + 1] = s;
    }
    engine.processBuffer(peakBuf.data(), 2048);
    float maxPeak = 0.0f;
    for (float v : peakBuf) {
        if (std::abs(v) > maxPeak) maxPeak = std::abs(v);
    }
    std::cout << "[-0.5 dBFS]    Max Peak=" << maxPeak << " (ceiling 0.94406)\n";
    if (maxPeak > 0.9441f) {
        std::cerr << "FAIL: Output exceeded -0.5 dBFS brickwall ceiling!\n";
        return 1;
    }

    // 10. Test Separate L/R 10-Band EQ Independence (boosting CH 1 does NOT boost CH 2)
    auto sepEq = dsp::DspParams::MakeFlat();
    sepEq.linkEq = false;
    sepEq.left.eqGainDb[5] = 10.0;  // +10 dB @ 1 kHz on CH 1 ONLY
    sepEq.right.eqGainDb[5] = 0.0;  // Flat on CH 2
    engine.setParams(sepEq);
    auto sepRes = measureSine(engine, 1000.0, 0.25f);
    std::cout << "[Separate EQ]  Left(+10dB)=" << sepRes.left << "  Right(0dB)=" << sepRes.right << "\n";
    if (sepRes.left < sepRes.right * 2.2) {
        std::cerr << "FAIL: Separate L/R EQ leaked boost into Right channel!\n";
        return 1;
    }

    // 11. Test Channel Role Switching (FULL / BASS / MID / TREB)
    auto roles = dsp::DspParams::MakeFlat();
    roles.left.role = dsp::ChannelRole::FullRange;
    roles.right.role = dsp::ChannelRole::MidBandPass;
    roles.right.crossoverLowHz = 400.0;
    roles.right.crossoverHighHz = 2500.0;
    engine.setParams(roles);
    auto roleBass = measureSine(engine, 80.0, 0.3f);
    auto roleMid = measureSine(engine, 1000.0, 0.3f);
    std::cout << "[Role Mid BP]  80Hz R=" << roleBass.right << "  1kHz R=" << roleMid.right << "\n";
    if (roleBass.right > roleMid.right * 0.15) {
        std::cerr << "FAIL: MidBandPass role did not reject 80 Hz bass!\n";
        return 1;
    }

    // 12. Test Equalizer APO Export contains GUID, 3D Surround Mid/Side + Delay BEFORE mono bass sum, and 32 Hz HPF
    auto apoParams = dsp::DspParams::MakeSplitBassTreble();
    apoParams.surroundEnabled = true;
    apoParams.surroundWidth = 0.7;
    apoParams.surroundDepth = 0.5;
    std::wstring apoTxt = presets::buildEqualizerApoConfig(apoParams, L"{8dcbf6f1-db07-48a7-adb4-4a700899c601}");
    size_t posDev = apoTxt.find(L"Device: {8dcbf6f1-db07-48a7-adb4-4a700899c601}");
    size_t posSur = apoTxt.find(L"3D Surround Sound");
    size_t posDelay = apoTxt.find(L"Delay:");
    size_t posSub = apoTxt.find(L"Fc 32 Hz Q 0.7071");
    size_t posMono = apoTxt.find(L"Copy: L=0.5*L+0.5*R");
    if (posDev == std::wstring::npos || posSur == std::wstring::npos ||
        posDelay == std::wstring::npos || posSub == std::wstring::npos ||
        posMono == std::wstring::npos || !(posSur < posMono)) {
        std::cerr << "FAIL: Equalizer APO config missing required Surround/Delay/Device/Subsonic ordering!\n";
        return 1;
    }
    std::cout << "[APO Export]   GUID+Surround+Delay+32Hz+MonoOrder OK\n";

    std::cout << "ALL DSP TESTS PASSED.\n";
    return 0;
}
