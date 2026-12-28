#pragma once

#include "dsp_engine.h"

#include <string>

namespace presets {

// Save / load full settings + selected devices to an INI file
struct SavedState {
    dsp::DspParams dsp;
    std::wstring inputDeviceId;
    std::wstring outputDeviceId;
    bool liveApoSync = true;
};

std::wstring getDeviceConfigPath(); // %APPDATA%\SplitAmpEQ\SplitAmpEQ.ini

bool saveToIni(const std::wstring& path, const dsp::DspParams& params);
bool loadFromIni(const std::wstring& path, dsp::DspParams& params);

bool saveStateToIni(const std::wstring& path, const SavedState& state);
bool loadStateFromIni(const std::wstring& path, SavedState& state);

// Windows startup registry helper (HKCU\...\Run, no admin required)
bool isRunOnStartupEnabled();
bool setRunOnStartup(bool enable, const std::wstring& exePath);

// Generate Equalizer APO compatible filter config text (works system-wide on USB speakers!)
std::wstring buildEqualizerApoConfig(const dsp::DspParams& params);
bool exportEqualizerApoFile(const std::wstring& path, const dsp::DspParams& params);

// Check if Equalizer APO is installed on Windows
bool isEqualizerApoInstalled();
std::wstring defaultEqualizerApoConfigPath();

} // namespace presets
