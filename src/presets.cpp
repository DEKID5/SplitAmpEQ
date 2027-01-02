#include "presets.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace presets {

namespace {
void writeDouble(const std::wstring& path, const wchar_t* sec, const wchar_t* key, double val) {
    wchar_t buf[64]{};
    swprintf_s(buf, L"%.3f", val);
    WritePrivateProfileStringW(sec, key, buf, path.c_str());
}

void writeInt(const std::wstring& path, const wchar_t* sec, const wchar_t* key, int val) {
    wchar_t buf[32]{};
    swprintf_s(buf, L"%d", val);
    WritePrivateProfileStringW(sec, key, buf, path.c_str());
}

double readDouble(const std::wstring& path, const wchar_t* sec, const wchar_t* key, double fallback) {
    wchar_t buf[64]{};
    wchar_t def[64]{};
    swprintf_s(def, L"%.3f", fallback);
    GetPrivateProfileStringW(sec, key, def, buf, 64, path.c_str());
    return _wtof(buf);
}

int readInt(const std::wstring& path, const wchar_t* sec, const wchar_t* key, int fallback) {
    return static_cast<int>(GetPrivateProfileIntW(sec, key, fallback, path.c_str()));
}

void saveChannel(const std::wstring& path, const wchar_t* sec, const dsp::ChannelConfig& c) {
    writeInt(path, sec, L"Route", static_cast<int>(c.route));
    writeInt(path, sec, L"Role", static_cast<int>(c.role));
    writeDouble(path, sec, L"CrossoverLowHz", c.crossoverLowHz);
    writeDouble(path, sec, L"CrossoverHighHz", c.crossoverHighHz);
    writeDouble(path, sec, L"GainDb", c.gainDb);
    writeInt(path, sec, L"Muted", c.muted ? 1 : 0);
    writeInt(path, sec, L"InvertPhase", c.invertPhase ? 1 : 0);
    for (int i = 0; i < dsp::kNumEqBands; ++i) {
        wchar_t key[32]{};
        swprintf_s(key, L"EQ%d", i);
        writeDouble(path, sec, key, c.eqGainDb[i]);
    }
}

void loadChannel(const std::wstring& path, const wchar_t* sec, dsp::ChannelConfig& c) {
    c.route = static_cast<dsp::InputRoute>(readInt(path, sec, L"Route", static_cast<int>(c.route)));
    c.role = static_cast<dsp::ChannelRole>(readInt(path, sec, L"Role", static_cast<int>(c.role)));
    c.crossoverLowHz = readDouble(path, sec, L"CrossoverLowHz", c.crossoverLowHz);
    c.crossoverHighHz = readDouble(path, sec, L"CrossoverHighHz", c.crossoverHighHz);
    c.gainDb = readDouble(path, sec, L"GainDb", c.gainDb);
    c.muted = readInt(path, sec, L"Muted", c.muted ? 1 : 0) != 0;
    c.invertPhase = readInt(path, sec, L"InvertPhase", c.invertPhase ? 1 : 0) != 0;
    for (int i = 0; i < dsp::kNumEqBands; ++i) {
        wchar_t key[32]{};
        swprintf_s(key, L"EQ%d", i);
        c.eqGainDb[i] = readDouble(path, sec, key, c.eqGainDb[i]);
    }
}

std::wstring routeExpr(dsp::InputRoute route, bool isLeft) {
    switch (route) {
        case dsp::InputRoute::MonoSum:   return L"0.5*L+0.5*R";
        case dsp::InputRoute::LeftOnly:  return L"L";
        case dsp::InputRoute::RightOnly: return L"R";
        case dsp::InputRoute::Stereo:
        default:                         return isLeft ? L"L" : L"R";
    }
}

void appendApoChannelFilters(std::wostringstream& out, const wchar_t* chName, const dsp::ChannelConfig& cfg, double bassBoostDb) {
    out << L"Channel: " << chName << L"\n";
    if (cfg.muted) {
        out << L"Preamp: -100 dB\n\n";
        return;
    }

    // Subtle phase invert support for Equalizer APO
    if (cfg.invertPhase) {
        out << L"# Phase invert\n";
        out << L"Copy: " << chName << L"=-1*" << chName << L"\n";
    }

    if (std::abs(cfg.gainDb) >= 0.05) {
        out << L"Preamp: " << std::fixed << std::setprecision(1) << cfg.gainDb << L" dB\n";
    }

    switch (cfg.role) {
        case dsp::ChannelRole::BassLowPass:
            out << L"# Subsonic 32 Hz LR4 24 dB/oct High-Pass (protects 5V amp & sub)\n";
            out << L"Filter: ON HPQ Fc 32 Hz Q 0.7071\n";
            out << L"Filter: ON HPQ Fc 32 Hz Q 0.7071\n";
            out << L"# LR4 24 dB/oct Low-Pass Crossover (Subwoofer)\n";
            out << L"Filter: ON LPQ Fc " << std::fixed << std::setprecision(0) << cfg.crossoverLowHz << L" Hz Q 0.7071\n";
            out << L"Filter: ON LPQ Fc " << std::fixed << std::setprecision(0) << cfg.crossoverLowHz << L" Hz Q 0.7071\n";
            break;
        case dsp::ChannelRole::TrebleHighPass:
            out << L"# LR4 24 dB/oct High-Pass Crossover (Treble/Tweeter)\n";
            out << L"Filter: ON HPQ Fc " << std::fixed << std::setprecision(0) << cfg.crossoverLowHz << L" Hz Q 0.707\n";
            out << L"Filter: ON HPQ Fc " << std::fixed << std::setprecision(0) << cfg.crossoverLowHz << L" Hz Q 0.707\n";
            break;
        case dsp::ChannelRole::MidBandPass:
            out << L"# LR4 24 dB/oct Band-Pass Crossover (Midrange)\n";
            out << L"Filter: ON HPQ Fc " << std::fixed << std::setprecision(0) << cfg.crossoverLowHz << L" Hz Q 0.707\n";
            out << L"Filter: ON HPQ Fc " << std::fixed << std::setprecision(0) << cfg.crossoverLowHz << L" Hz Q 0.707\n";
            out << L"Filter: ON LPQ Fc " << std::fixed << std::setprecision(0) << cfg.crossoverHighHz << L" Hz Q 0.707\n";
            out << L"Filter: ON LPQ Fc " << std::fixed << std::setprecision(0) << cfg.crossoverHighHz << L" Hz Q 0.707\n";
            break;
        case dsp::ChannelRole::FullRange:
        default:
            break;
    }

    if ((cfg.role == dsp::ChannelRole::FullRange || cfg.role == dsp::ChannelRole::BassLowPass) && std::abs(bassBoostDb) >= 0.05) {
        out << L"Filter: ON LSC Fc 90 Hz Gain " << std::fixed << std::setprecision(1) << bassBoostDb << L" dB Q 0.707\n";
        // Extra tight sub-punch resonance around 65 Hz for real subwoofer thump on USB speakers
        double subPunch = std::min(8.0, bassBoostDb * 0.4);
        if (subPunch >= 0.5) {
            out << L"Filter: ON PK Fc 65 Hz Gain " << std::fixed << std::setprecision(1) << subPunch << L" dB Q 1.0\n";
        }
    }

    for (int i = 0; i < dsp::kNumEqBands; ++i) {
        if (std::abs(cfg.eqGainDb[i]) < 0.05) continue;
        if (i == 0) {
            out << L"Filter: ON LSC Fc " << static_cast<int>(dsp::kEqFreqs[i]) << L" Hz Gain "
                << std::fixed << std::setprecision(1) << cfg.eqGainDb[i] << L" dB Q 0.85\n";
        } else if (i == dsp::kNumEqBands - 1) {
            out << L"Filter: ON HSC Fc " << static_cast<int>(dsp::kEqFreqs[i]) << L" Hz Gain "
                << std::fixed << std::setprecision(1) << cfg.eqGainDb[i] << L" dB Q 0.85\n";
        } else {
            out << L"Filter: ON PK Fc " << static_cast<int>(dsp::kEqFreqs[i]) << L" Hz Gain "
                << std::fixed << std::setprecision(1) << cfg.eqGainDb[i] << L" dB Q 1.414\n";
        }
    }
    out << L"\n";
}

} // namespace

bool saveToIni(const std::wstring& path, const dsp::DspParams& params) {
    writeDouble(path, L"Master", L"PreampDb", params.masterPreampDb);
    writeDouble(path, L"Master", L"BassBoostDb", params.bassBoostDb);
    writeInt(path, L"Master", L"LimiterEnabled", params.limiterEnabled ? 1 : 0);
    writeInt(path, L"Master", L"Bypass", params.bypass ? 1 : 0);
    writeInt(path, L"Master", L"LinkEq", params.linkEq ? 1 : 0);
    writeInt(path, L"Master", L"SurroundEnabled", params.surroundEnabled ? 1 : 0);
    writeDouble(path, L"Master", L"SurroundWidth", params.surroundWidth);
    writeDouble(path, L"Master", L"SurroundDepth", params.surroundDepth);
    saveChannel(path, L"Left", params.left);
    saveChannel(path, L"Right", params.right);
    return true;
}

bool loadFromIni(const std::wstring& path, dsp::DspParams& params) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    params.masterPreampDb = readDouble(path, L"Master", L"PreampDb", params.masterPreampDb);
    params.bassBoostDb = readDouble(path, L"Master", L"BassBoostDb", params.bassBoostDb);
    params.limiterEnabled = readInt(path, L"Master", L"LimiterEnabled", params.limiterEnabled ? 1 : 0) != 0;
    params.bypass = readInt(path, L"Master", L"Bypass", params.bypass ? 1 : 0) != 0;
    params.linkEq = readInt(path, L"Master", L"LinkEq", params.linkEq ? 1 : 0) != 0;
    params.surroundEnabled = readInt(path, L"Master", L"SurroundEnabled", params.surroundEnabled ? 1 : 0) != 0;
    params.surroundWidth = readDouble(path, L"Master", L"SurroundWidth", params.surroundWidth);
    params.surroundDepth = readDouble(path, L"Master", L"SurroundDepth", params.surroundDepth);
    loadChannel(path, L"Left", params.left);
    loadChannel(path, L"Right", params.right);
    return true;
}

std::wstring getDeviceConfigPath() {
    wchar_t appData[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
        std::wstring dir = std::wstring(appData) + L"\\SplitAmpEQ";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\SplitAmpEQ.ini";
    }
    return L"SplitAmpEQ.ini";
}

bool saveStateToIni(const std::wstring& path, const SavedState& state) {
    saveToIni(path, state.dsp);
    WritePrivateProfileStringW(L"Devices", L"InputId", state.inputDeviceId.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Devices", L"OutputId", state.outputDeviceId.c_str(), path.c_str());
    writeInt(path, L"Master", L"LiveApoSync", state.liveApoSync ? 1 : 0);
    return true;
}

bool loadStateFromIni(const std::wstring& path, SavedState& state) {
    if (!loadFromIni(path, state.dsp)) {
        return false;
    }
    wchar_t inBuf[512]{};
    wchar_t outBuf[512]{};
    GetPrivateProfileStringW(L"Devices", L"InputId", L"", inBuf, 512, path.c_str());
    GetPrivateProfileStringW(L"Devices", L"OutputId", L"", outBuf, 512, path.c_str());
    state.inputDeviceId = inBuf;
    state.outputDeviceId = outBuf;
    state.liveApoSync = readInt(path, L"Master", L"LiveApoSync", state.liveApoSync ? 1 : 0) != 0;
    return true;
}

namespace {
constexpr const wchar_t* kRunRegPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const wchar_t* kRunValueName = L"SplitAmpEQ";
} // namespace

bool isRunOnStartupEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t buf[MAX_PATH * 2]{};
    DWORD size = sizeof(buf);
    DWORD type = 0;
    LSTATUS st = RegQueryValueExW(hKey, kRunValueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &size);
    RegCloseKey(hKey);
    return (st == ERROR_SUCCESS && type == REG_SZ && buf[0] != L'\0');
}

bool setRunOnStartup(bool enable, const std::wstring& exePath) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS st = ERROR_SUCCESS;
    if (enable) {
        std::wstring cmd = L"\"" + exePath + L"\" --background";
        DWORD bytes = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));
        st = RegSetValueExW(hKey, kRunValueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()), bytes);
    } else {
        st = RegDeleteValueW(hKey, kRunValueName);
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    return st == ERROR_SUCCESS;
}

std::wstring buildDefaultBypassApoConfig() {
    std::wostringstream out;
    out << L"# SplitAmp EQ is closed — Windows default flat audio mode restored.\n";
    out << L"# Internal speakers and all devices run untouched at 0 dB.\n";
    return out.str();
}

std::wstring buildEqualizerApoConfig(const dsp::DspParams& params, const std::wstring& targetDeviceName) {
    std::wostringstream out;
    out << L"# Generated by SplitAmp EQ (Native Windows C++ Equalizer & Crossover)\n";
    out << L"# Scoped strictly to your selected external speaker so internal speakers stay untouched.\n\n";

    if (params.bypass) {
        out << L"# Bypass active - no filters applied\n";
        return out.str();
    }

    // Scope ALL following filters strictly to the selected playback device
    // so internal laptop speakers ALWAYS stay in clean default stereo mode!
    if (!targetDeviceName.empty()) {
        out << L"Device: " << targetDeviceName << L"\n\n";
    }

    out << L"Preamp: " << std::fixed << std::setprecision(1) << params.masterPreampDb << L" dB\n\n";

    // Channel routing matrix (explicitly scoped to all channels)
    // Apply 3D Surround Mid/Side widening FIRST (while full stereo L/R is intact!),
    // then apply per-channel mono bass summing for subwoofer channels so surround stays spacious.
    out << L"Channel: all\n";
    if (params.surroundEnabled) {
        double wAmt = std::clamp(params.surroundWidth, 0.0, 1.0);
        double dAmt = std::clamp(params.surroundDepth, 0.0, 1.0);
        double w = 1.0 + wAmt * 1.45;
        double a = 0.5 * (1.0 + w);
        double b = 0.5 * (1.0 - w);
        out << L"# 3D Surround Sound (Width=" << static_cast<int>(std::round(wAmt * 100.0))
            << L"% Depth=" << static_cast<int>(std::round(dAmt * 100.0)) << L"%)\n";
        out << L"Copy: L=" << std::fixed << std::setprecision(3) << a << L"*L+" << b << L"*R"
            << L" R=" << b << L"*L+" << a << L"*R\n";
        // Subtle Haas stereo ambience delay (0 to 18 ms) for real audible 3D room depth on speakers
        if (dAmt >= 0.05 && params.left.role != params.right.role) {
            double delayMs = 4.0 + dAmt * 14.0;
            out << L"Channel: R\n";
            out << L"Delay: " << std::fixed << std::setprecision(1) << delayMs << L" ms\n";
            out << L"Channel: all\n";
        } else if (dAmt >= 0.05) {
            double delayMs = 3.0 + dAmt * 11.0;
            out << L"Channel: R\n";
            out << L"Delay: " << std::fixed << std::setprecision(1) << delayMs << L" ms\n";
            out << L"Channel: all\n";
        }
    }

    // Always mono-sum any BassLowPass (subwoofer) channel so panned bass is never lost
    std::wstring leftRoute = (params.left.role == dsp::ChannelRole::BassLowPass)
        ? L"0.5*L+0.5*R"
        : routeExpr(params.left.route, true);
    std::wstring rightRoute = (params.right.role == dsp::ChannelRole::BassLowPass)
        ? L"0.5*L+0.5*R"
        : routeExpr(params.right.route, false);

    out << L"# Dedicated Left & Right Input Routing\n";
    out << L"Copy: L=" << leftRoute << L" R=" << rightRoute << L"\n";
    out << L"\n";

    appendApoChannelFilters(out, L"L", params.left, params.bassBoostDb);
    appendApoChannelFilters(out, L"R", params.right, params.bassBoostDb);
    return out.str();
}

namespace {
bool writeUtf8Atomic(const std::wstring& path, const std::wstring& content) {
    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, content.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return false;
    std::string utf8(static_cast<size_t>(utf8Len), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, content.c_str(), -1, utf8.data(), utf8Len, nullptr, nullptr) != utf8Len) {
        return false;
    }
    utf8.pop_back();

    // Write directly in-place with FILE_SHARE_READ|WRITE and FlushFileBuffers
    // so Equalizer APO's ReadDirectoryChangesW(FILE_NOTIFY_CHANGE_LAST_WRITE)
    // ALWAYS detects every single change immediately!
    for (int attempt = 0; attempt < 5; ++attempt) {
        HANDLE hf = CreateFileW(
            path.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr
        );
        if (hf != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            BOOL ok = WriteFile(hf, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
            BOOL flushed = FlushFileBuffers(hf);
            CloseHandle(hf);
            if (ok && static_cast<size_t>(written) == utf8.size() && flushed) return true;
        }
        Sleep(15);
    }
    return false;
}
} // namespace

bool exportEqualizerApoFile(const std::wstring& path, const dsp::DspParams& params, const std::wstring& targetDeviceName) {
    return writeUtf8Atomic(path, buildEqualizerApoConfig(params, targetDeviceName));
}

bool restoreDefaultEqualizerApoFile(const std::wstring& path) {
    return writeUtf8Atomic(path, buildDefaultBypassApoConfig());
}

bool isEqualizerApoInstalled() {
    std::wstring cfgPath = defaultEqualizerApoConfigPath();
    DWORD attrs = GetFileAttributesW(cfgPath.c_str());
    return (attrs != INVALID_FILE_ATTRIBUTES) && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring defaultEqualizerApoConfigPath() {
    return L"C:\\Program Files\\EqualizerAPO\\config";
}

} // namespace presets
