#include "audio_engine.h"
#include "bt_receiver.h"
#include "console_ui.h"
#include "dsp_engine.h"
#include "presets.h"
#include "resource.h"
#include "splash.h"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma comment(linker,"\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

constexpr int kWinW = 1200;
constexpr int kWinH = 668;

constexpr UINT_PTR kTimerIdMeters = 1;
constexpr UINT_PTR kTimerIdApoSync = 2;
constexpr UINT_PTR kTimerIdBootRetry = 3;
constexpr UINT WM_TRAYICON = WM_APP + 101;
constexpr UINT WM_BT_STATUS = WM_APP + 102;
constexpr UINT kTrayIconId = 1;

enum MenuId : int {
    // File
    IDM_FILE_SAVE = 2001,
    IDM_FILE_LOAD,
    IDM_FILE_EXPORT_APO,
    IDM_FILE_AUTOSTART,
    IDM_FILE_HIDE_TRAY,
    IDM_FILE_EXIT,

    // Edit
    IDM_EDIT_BYPASS = 2100,
    IDM_EDIT_LIMITER,
    IDM_EDIT_SURROUND,
    IDM_EDIT_LINK_EQ,
    IDM_EDIT_RESET_EQ,
    IDM_EDIT_LEFT_EQ,
    IDM_EDIT_RIGHT_EQ,

    // View
    IDM_VIEW_REFRESH_DEV = 2200,
    IDM_VIEW_LIVE_APO,

    // Presets
    IDM_PRESET_SPLIT = 2300,
    IDM_PRESET_SWAP,
    IDM_PRESET_RICH,
    IDM_PRESET_FLAT,

    // Devices
    IDM_DEV_START_STOP = 2400,
    IDM_DEV_BT_CONNECT,
    IDM_DEV_BT_SETTINGS,
    IDM_DEV_BT_SCAN,
    IDM_DEV_TONE_OFF = 2420,
    IDM_DEV_TONE_SPLIT,
    IDM_DEV_TONE_PINK,
    IDM_DEV_TONE_SWEEP,
    IDM_DEV_OUT_BASE = 2500, // up to 32 output devices
    IDM_DEV_IN_BASE = 2600,  // up to 32 input devices
    IDM_DEV_BT_BASE = 2700,  // up to 32 paired BT devices

    // Help
    IDM_HELP_ABOUT = 2800,
};

enum class ControlKind {
    Knob,
    Fader,
    Button
};

enum class DragId : int {
    None = 0,
    // CH 1 LEFT / SUB role selector + knobs
    L_RoleFull, L_RoleBass, L_RoleMid, L_RoleTreb,
    L_Gain, L_Limit, L_Low90, L_Mid150, L_Sub65, L_Send, L_Route,
    L_Fader, L_On, L_Pfl,
    // CH 2 RIGHT / SAT role selector + knobs
    R_RoleFull, R_RoleBass, R_RoleMid, R_RoleTreb,
    R_Gain, R_Limit, R_High, R_Mid, R_Low, R_Send, R_Route,
    R_Fader, R_On, R_Pfl,
    // Separate EQ channel tabs + 10-band EQ faders
    Tab_EqLeft, Tab_EqRight,
    Eq0, Eq1, Eq2, Eq3, Eq4, Eq5, Eq6, Eq7, Eq8, Eq9,
    // Right Blue Master FX & BT panel
    SurWidth, SurDepth, SurToggle, BtButton, MasterFader
};

struct HitZone {
    DragId id = DragId::None;
    ControlKind kind = ControlKind::Knob;
    RECT rect{};
    double minVal = 0.0;
    double maxVal = 1.0;
    double defaultVal = 0.5;
};

struct AppState {
    dsp::DspEngine dsp;
    audio::AudioEngine engine{dsp};
    bt::BluetoothReceiver btReceiver;
    dsp::DspParams params = dsp::DspParams::MakeSplitBassTreble();

    std::vector<audio::AudioDeviceInfo> inputDevices;
    std::vector<audio::AudioDeviceInfo> outputDevices;
    std::vector<bt::BtDeviceInfo> btDevices;
    int selectedInputIdx = -1;
    int selectedOutputIdx = -1;
    int selectedBtIdx = 0;

    int activeEqChannel = 0; // 0 = CH 1 LEFT / SUB, 1 = CH 2 RIGHT / SAT
    std::wstring savedInputId;
    std::wstring savedOutputId;
    bool systemShuttingDown = false;
    bool liveApoSync = true;
    bool hiddenToTray = false;
    bool reallyExit = false;
    bool trayTipShown = false;
    bool startInBackground = false;

    float meterPeakL = 0.0f;
    float meterPeakR = 0.0f;
    float meterRmsL = 0.0f;
    float meterRmsR = 0.0f;
    int clipHoldL = 0;
    int clipHoldR = 0;

    std::wstring statusMsg = L"Ready";
    std::wstring lastAudioStatus = L"Stopped";
    std::vector<HitZone> zones;

    // Cached offscreen backbuffer & frequency curve so idle CPU/RAM stay near zero
    HDC backDC = nullptr;
    HBITMAP backBmp = nullptr;
    HGDIOBJ backOldBmp = nullptr;
    bool curveDirty = true;
    static constexpr size_t kCurvePts = 160;
    std::vector<double> cachedFreqs;
    std::vector<double> cachedDbL;
    std::vector<double> cachedDbR;
    std::atomic<bool> btScanning{false};
    std::atomic<bool> btScanResultPending{false};
    std::mutex btScanResultMutex;
    std::vector<bt::BtDeviceInfo> pendingBtDevices;
    std::thread btScanThread;

    DragId activeDrag = DragId::None;
    int dragStartY = 0;
    double dragStartVal = 0.0;

    HWND hWnd = nullptr;
    HMENU hMenu = nullptr;
    NOTIFYICONDATAW nid{};
    ULONG_PTR gdiplusToken = 0;
};

AppState* g_app = nullptr;

std::wstring getExePath() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return path;
}

std::wstring extractEndpointGuid(const std::wstring& deviceId) {
    size_t lastDot = deviceId.rfind(L".{");
    if (lastDot != std::wstring::npos) {
        return deviceId.substr(lastDot + 1);
    }
    return deviceId;
}

std::wstring selectedOutputGuid(const AppState& app) {
    if (app.selectedOutputIdx >= 0 && app.selectedOutputIdx < static_cast<int>(app.outputDevices.size())) {
        return extractEndpointGuid(app.outputDevices[app.selectedOutputIdx].id);
    }
    return L"";
}

std::wstring selectedOutputName(const AppState& app) {
    if (app.selectedOutputIdx >= 0 && app.selectedOutputIdx < static_cast<int>(app.outputDevices.size())) {
        return app.outputDevices[app.selectedOutputIdx].name;
    }
    return L"";
}

void saveCurrentState(const AppState& app) {
    presets::SavedState st;
    st.dsp = app.params;
    st.liveApoSync = app.liveApoSync;
    if (app.selectedInputIdx >= 0 && app.selectedInputIdx < static_cast<int>(app.inputDevices.size())) {
        st.inputDeviceId = app.inputDevices[app.selectedInputIdx].id;
    }
    if (app.selectedOutputIdx >= 0 && app.selectedOutputIdx < static_cast<int>(app.outputDevices.size())) {
        st.outputDeviceId = app.outputDevices[app.selectedOutputIdx].id;
    }
    presets::saveStateToIni(presets::getDeviceConfigPath(), st);
}

void writeLiveApoConfigNow(AppState& app) {
    if (!app.liveApoSync || !presets::isEqualizerApoInstalled()) return;
    std::wstring path = presets::defaultEqualizerApoConfigPath() + L"\\config.txt";
    if (presets::exportEqualizerApoFile(path, app.params, selectedOutputGuid(app))) {
        app.statusMsg = L"Live APO Synced";
    }
}

void restoreDefaultApo() {
    if (!presets::isEqualizerApoInstalled()) return;
    presets::restoreDefaultEqualizerApoFile(presets::defaultEqualizerApoConfigPath() + L"\\config.txt");
}

void scheduleLiveApoSync(AppState& app) {
    if (!app.liveApoSync || !app.hWnd || !presets::isEqualizerApoInstalled()) return;
    SetTimer(app.hWnd, kTimerIdApoSync, 45, nullptr);
}

void populateDevices(AppState& app) {
    app.inputDevices = audio::AudioEngine::enumerateInputDevices();
    app.outputDevices = audio::AudioEngine::enumerateOutputDevices();
    if (app.selectedInputIdx < 0 || app.selectedInputIdx >= static_cast<int>(app.inputDevices.size())) {
        app.selectedInputIdx = 0;
    }
    if (app.selectedOutputIdx < 0 || app.selectedOutputIdx >= static_cast<int>(app.outputDevices.size())) {
        app.selectedOutputIdx = 0;
        for (size_t i = 0; i < app.outputDevices.size(); ++i) {
            std::wstring lower = app.outputDevices[i].name;
            std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
            if (lower.find(L"usb") != std::wstring::npos || lower.find(L"headphone") != std::wstring::npos) {
                app.selectedOutputIdx = static_cast<int>(i);
                break;
            }
        }
    }
}

void applySavedDevices(AppState& app, const std::wstring& inId, const std::wstring& outId) {
    if (!inId.empty()) {
        for (size_t i = 0; i < app.inputDevices.size(); ++i) {
            if (app.inputDevices[i].id == inId) { app.selectedInputIdx = static_cast<int>(i); break; }
        }
    }
    if (!outId.empty()) {
        for (size_t i = 0; i < app.outputDevices.size(); ++i) {
            if (app.outputDevices[i].id == outId) { app.selectedOutputIdx = static_cast<int>(i); break; }
        }
    }
}

void populateBtDevices(AppState& app) {
    app.btDevices = app.btReceiver.scanDevices();
    if (app.selectedBtIdx >= static_cast<int>(app.btDevices.size())) app.selectedBtIdx = 0;
}

void scanBtDevicesAsync(AppState& app, HWND hwnd) {
    bool expected = false;
    if (!app.btScanning.compare_exchange_strong(expected, true)) return;
    if (app.btScanThread.joinable()) app.btScanThread.join();
    app.btScanThread = std::thread([&app, hwnd]() {
        auto found = app.btReceiver.scanDevices();
        {
            std::lock_guard<std::mutex> lock(app.btScanResultMutex);
            app.pendingBtDevices = std::move(found);
        }
        app.btScanResultPending.store(true, std::memory_order_release);
        app.btScanning.store(false, std::memory_order_release);
        if (IsWindow(hwnd)) PostMessageW(hwnd, WM_BT_STATUS, 0, 0);
    });
}

void buildMenuBar(AppState& app) {
    HMENU bar = CreateMenu();

    HMENU mFile = CreatePopupMenu();
    AppendMenuW(mFile, MF_STRING, IDM_FILE_SAVE, L"Save All Settings\tCtrl+S");
    AppendMenuW(mFile, MF_STRING, IDM_FILE_LOAD, L"Reload Saved Settings");
    AppendMenuW(mFile, MF_STRING, IDM_FILE_EXPORT_APO, L"Export Equalizer APO Config...");
    AppendMenuW(mFile, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(mFile, MF_STRING | (presets::isRunOnStartupEnabled() ? MF_CHECKED : 0), IDM_FILE_AUTOSTART, L"Start with Windows (Background)");
    AppendMenuW(mFile, MF_STRING, IDM_FILE_HIDE_TRAY, L"Minimize to System Tray");
    AppendMenuW(mFile, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(mFile, MF_STRING, IDM_FILE_EXIT, L"Exit (Restore Default Audio)");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mFile), L"File");

    HMENU mEdit = CreatePopupMenu();
    AppendMenuW(mEdit, MF_STRING | (app.params.bypass ? MF_CHECKED : 0), IDM_EDIT_BYPASS, L"Bypass All EQ / Crossover");
    AppendMenuW(mEdit, MF_STRING | (app.params.limiterEnabled ? MF_CHECKED : 0), IDM_EDIT_LIMITER, L"Soft Limiter (-0.5 dBFS)");
    AppendMenuW(mEdit, MF_STRING | (app.params.surroundEnabled ? MF_CHECKED : 0), IDM_EDIT_SURROUND, L"3D Surround Sound");
    AppendMenuW(mEdit, MF_STRING | (app.params.linkEq ? MF_CHECKED : 0), IDM_EDIT_LINK_EQ, L"Link Left / Right EQ");
    AppendMenuW(mEdit, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(mEdit, MF_STRING | (app.activeEqChannel == 0 ? MF_CHECKED : 0), IDM_EDIT_LEFT_EQ, L"Edit CH 1 (LEFT / SUB) EQ");
    AppendMenuW(mEdit, MF_STRING | (app.activeEqChannel == 1 ? MF_CHECKED : 0), IDM_EDIT_RIGHT_EQ, L"Edit CH 2 (RIGHT / SAT) EQ");
    AppendMenuW(mEdit, MF_STRING, IDM_EDIT_RESET_EQ, L"Reset 10-Band EQ Flat");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mEdit), L"Edit");

    HMENU mView = CreatePopupMenu();
    AppendMenuW(mView, MF_STRING | (app.liveApoSync ? MF_CHECKED : 0), IDM_VIEW_LIVE_APO, L"Live APO Sync (System-Wide)");
    AppendMenuW(mView, MF_STRING, IDM_VIEW_REFRESH_DEV, L"Refresh Audio & Bluetooth Devices");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mView), L"View");

    HMENU mPresets = CreatePopupMenu();
    AppendMenuW(mPresets, MF_STRING, IDM_PRESET_SPLIT, L"L: Bass / R: Treble (Split 150 Hz)");
    AppendMenuW(mPresets, MF_STRING, IDM_PRESET_SWAP, L"L: Treble / R: Bass (Swapped)");
    AppendMenuW(mPresets, MF_STRING, IDM_PRESET_RICH, L"Rich USB Stereo (+ 3D Surround)");
    AppendMenuW(mPresets, MF_STRING, IDM_PRESET_FLAT, L"Flat Neutral");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mPresets), L"Presets");

    HMENU mDev = CreatePopupMenu();
    AppendMenuW(mDev, MF_STRING, IDM_DEV_START_STOP, app.engine.isRunning() ? L"Stop Live WASAPI Engine" : L"Start Live WASAPI Engine");
    AppendMenuW(mDev, MF_SEPARATOR, 0, nullptr);

    HMENU mOut = CreatePopupMenu();
    for (size_t i = 0; i < app.outputDevices.size() && i < 32; ++i) {
        UINT fl = MF_STRING | (static_cast<int>(i) == app.selectedOutputIdx ? MF_CHECKED : 0);
        AppendMenuW(mOut, fl, IDM_DEV_OUT_BASE + i, app.outputDevices[i].name.c_str());
    }
    AppendMenuW(mDev, MF_POPUP, reinterpret_cast<UINT_PTR>(mOut), L"Output Device (USB / Bluetooth)");

    HMENU mIn = CreatePopupMenu();
    for (size_t i = 0; i < app.inputDevices.size() && i < 32; ++i) {
        UINT fl = MF_STRING | (static_cast<int>(i) == app.selectedInputIdx ? MF_CHECKED : 0);
        AppendMenuW(mIn, fl, IDM_DEV_IN_BASE + i, app.inputDevices[i].name.c_str());
    }
    AppendMenuW(mDev, MF_POPUP, reinterpret_cast<UINT_PTR>(mIn), L"WASAPI Input Source");

    HMENU mTone = CreatePopupMenu();
    int curTone = static_cast<int>(app.engine.getTestSignal());
    AppendMenuW(mTone, MF_STRING | (curTone == 0 ? MF_CHECKED : 0), IDM_DEV_TONE_OFF, L"Off (Use Live Input)");
    AppendMenuW(mTone, MF_STRING | (curTone == 1 ? MF_CHECKED : 0), IDM_DEV_TONE_SPLIT, L"Bass + Treble Split");
    AppendMenuW(mTone, MF_STRING | (curTone == 2 ? MF_CHECKED : 0), IDM_DEV_TONE_PINK, L"Pink Noise");
    AppendMenuW(mTone, MF_STRING | (curTone == 3 ? MF_CHECKED : 0), IDM_DEV_TONE_SWEEP, L"Sine Sweep");
    AppendMenuW(mDev, MF_POPUP, reinterpret_cast<UINT_PTR>(mTone), L"Test Tone");

    AppendMenuW(mDev, MF_SEPARATOR, 0, nullptr);
    HMENU mBt = CreatePopupMenu();
    AppendMenuW(mBt, MF_STRING, IDM_DEV_BT_CONNECT, app.btReceiver.isConnected() ? L"Disconnect Phone" : L"Connect Selected Phone");
    AppendMenuW(mBt, MF_STRING, IDM_DEV_BT_SCAN, L"Refresh Paired Phones");
    AppendMenuW(mBt, MF_STRING, IDM_DEV_BT_SETTINGS, L"Pair New Phone (Windows Settings)...");
    if (!app.btDevices.empty()) {
        AppendMenuW(mBt, MF_SEPARATOR, 0, nullptr);
        for (size_t i = 0; i < app.btDevices.size() && i < 32; ++i) {
            UINT fl = MF_STRING | (static_cast<int>(i) == app.selectedBtIdx ? MF_CHECKED : 0);
            AppendMenuW(mBt, fl, IDM_DEV_BT_BASE + i, app.btDevices[i].name.c_str());
        }
    }
    AppendMenuW(mDev, MF_POPUP, reinterpret_cast<UINT_PTR>(mBt), L"Bluetooth Phone Receiver");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mDev), L"Devices");

    HMENU mHelp = CreatePopupMenu();
    AppendMenuW(mHelp, MF_STRING, IDM_HELP_ABOUT, L"About SplitAmp EQ");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mHelp), L"Help");

    if (app.hMenu) DestroyMenu(app.hMenu);
    app.hMenu = bar;
    SetMenu(app.hWnd, app.hMenu);
}

void initTrayIcon(AppState& app) {
    app.nid = {};
    app.nid.cbSize = sizeof(app.nid);
    app.nid.hWnd = app.hWnd;
    app.nid.uID = kTrayIconId;
    app.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    app.nid.uCallbackMessage = WM_TRAYICON;
    app.nid.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APPICON));
    if (!app.nid.hIcon) app.nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(app.nid.szTip, L"SplitAmp EQ — Console");
    Shell_NotifyIconW(NIM_ADD, &app.nid);
}

void hideToTray(AppState& app) {
    if (app.hiddenToTray) return;
    app.hiddenToTray = true;
    KillTimer(app.hWnd, kTimerIdMeters);
    ShowWindow(app.hWnd, SW_HIDE);
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    if (!app.trayTipShown) {
        app.trayTipShown = true;
        app.nid.uFlags = NIF_INFO;
        wcscpy_s(app.nid.szInfoTitle, L"SplitAmp EQ");
        wcscpy_s(app.nid.szInfo, L"Running silently in the background. Right-click the tray icon to open or exit.");
        app.nid.dwInfoFlags = NIIF_INFO;
        Shell_NotifyIconW(NIM_MODIFY, &app.nid);
    }
}

void restoreFromTray(AppState& app) {
    app.hiddenToTray = false;
    ShowWindow(app.hWnd, SW_SHOW);
    ShowWindow(app.hWnd, SW_RESTORE);
    SetForegroundWindow(app.hWnd);
    SetTimer(app.hWnd, kTimerIdMeters, 33, nullptr);
    InvalidateRect(app.hWnd, nullptr, FALSE);
}

void showTrayMenu(AppState& app) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 9001, L"Open SplitAmp EQ Console");
    AppendMenuW(m, MF_STRING | (app.params.bypass ? MF_CHECKED : 0), IDM_EDIT_BYPASS, L"Bypass EQ");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_FILE_EXIT, L"Exit (Restore Default Audio)");
    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(app.hWnd);
    UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, app.hWnd, nullptr);
    DestroyMenu(m);
    if (cmd == 9001) restoreFromTray(app);
    else if (cmd != 0) SendMessageW(app.hWnd, WM_COMMAND, cmd, 0);
}

// Read/Write parameter values by DragId
double getControlValue(const AppState& app, DragId id) {
    switch (id) {
        case DragId::L_Gain:      return app.params.left.gainDb;
        case DragId::L_Limit:     return app.params.limiterEnabled ? 1.0 : 0.0;
        case DragId::L_Low90:     return app.params.bassBoostDb;
        case DragId::L_Mid150:    return app.params.left.crossoverLowHz;
        case DragId::L_Sub65:     return app.params.left.eqGainDb[1];
        case DragId::L_Send:      return app.params.surroundWidth;
        case DragId::L_Route:     return static_cast<double>(app.params.left.route);
        case DragId::L_Fader:     return app.params.left.gainDb;

        case DragId::R_Gain:      return app.params.right.gainDb;
        case DragId::R_Limit:     return app.params.limiterEnabled ? 1.0 : 0.0;
        case DragId::R_High:      return app.params.right.eqGainDb[8];
        case DragId::R_Mid:       return app.params.right.eqGainDb[5];
        case DragId::R_Low:       return app.params.right.crossoverLowHz;
        case DragId::R_Send:      return app.params.surroundDepth;
        case DragId::R_Route:     return static_cast<double>(app.params.right.route);
        case DragId::R_Fader:     return app.params.right.gainDb;

        case DragId::SurWidth:    return app.params.surroundWidth;
        case DragId::SurDepth:    return app.params.surroundDepth;
        case DragId::MasterFader: return app.params.masterPreampDb;

        default:
            if (id >= DragId::Eq0 && id <= DragId::Eq9) {
                int b = static_cast<int>(id) - static_cast<int>(DragId::Eq0);
                const auto& ch = (app.activeEqChannel == 0) ? app.params.left : app.params.right;
                return ch.eqGainDb[b];
            }
            return 0.0;
    }
}

void setControlValue(AppState& app, DragId id, double val) {
    switch (id) {
        case DragId::L_Gain:
        case DragId::L_Fader:
            app.params.left.gainDb = std::clamp(val, -18.0, 12.0);
            break;
        case DragId::L_Limit:
        case DragId::R_Limit:
            app.params.limiterEnabled = (val >= 0.5);
            break;
        case DragId::L_Low90:
            app.params.bassBoostDb = std::clamp(val, 0.0, 18.0);
            break;
        case DragId::L_Mid150:
            app.params.left.crossoverLowHz = std::clamp(val, 40.0, 600.0);
            break;
        case DragId::L_Sub65:
            app.params.left.eqGainDb[1] = std::clamp(val, -12.0, 12.0);
            break;
        case DragId::L_Send:
        case DragId::SurWidth:
            app.params.surroundWidth = std::clamp(val, 0.0, 1.0);
            if (app.params.surroundWidth > 0.01) app.params.surroundEnabled = true;
            break;
        case DragId::L_Route:
            app.params.left.route = static_cast<dsp::InputRoute>(std::clamp(static_cast<int>(std::round(val)), 0, 3));
            break;

        case DragId::R_Gain:
        case DragId::R_Fader:
            app.params.right.gainDb = std::clamp(val, -18.0, 12.0);
            break;
        case DragId::R_High:
            app.params.right.eqGainDb[8] = std::clamp(val, -12.0, 12.0);
            break;
        case DragId::R_Mid:
            app.params.right.eqGainDb[5] = std::clamp(val, -12.0, 12.0);
            break;
        case DragId::R_Low:
            app.params.right.crossoverLowHz = std::clamp(val, 40.0, 1200.0);
            break;
        case DragId::R_Send:
        case DragId::SurDepth:
            app.params.surroundDepth = std::clamp(val, 0.0, 1.0);
            if (app.params.surroundDepth > 0.01) app.params.surroundEnabled = true;
            break;
        case DragId::R_Route:
            app.params.right.route = static_cast<dsp::InputRoute>(std::clamp(static_cast<int>(std::round(val)), 0, 3));
            break;

        case DragId::MasterFader:
            app.params.masterPreampDb = std::clamp(val, -12.0, 18.0);
            break;

        default:
            if (id >= DragId::Eq0 && id <= DragId::Eq9) {
                int b = static_cast<int>(id) - static_cast<int>(DragId::Eq0);
                double g = std::clamp(val, -12.0, 12.0);
                if (app.params.linkEq) {
                    app.params.left.eqGainDb[b] = g;
                    app.params.right.eqGainDb[b] = g;
                } else {
                    auto& ch = (app.activeEqChannel == 0) ? app.params.left : app.params.right;
                    ch.eqGainDb[b] = g;
                }
            }
            break;
    }

    app.curveDirty = true;
    app.dsp.setParams(app.params);
    scheduleLiveApoSync(app);
    InvalidateRect(app.hWnd, nullptr, FALSE);
}

double normVal(double v, double mn, double mx) {
    return std::clamp((v - mn) / (mx - mn), 0.0, 1.0);
}

void buildHitZones(AppState& app) {
    app.zones.clear();
    auto addKnob = [&](DragId id, float cx, float cy, float r, double mn, double mx, double def) {
        int ri = static_cast<int>(r + 8);
        app.zones.push_back({ id, ControlKind::Knob, { static_cast<int>(cx) - ri, static_cast<int>(cy) - ri, static_cast<int>(cx) + ri, static_cast<int>(cy) + ri }, mn, mx, def });
    };
    auto addFader = [&](DragId id, float cx, float top, float h, double mn, double mx, double def) {
        app.zones.push_back({ id, ControlKind::Fader, { static_cast<int>(cx) - 22, static_cast<int>(top) - 14, static_cast<int>(cx) + 22, static_cast<int>(top + h) + 14 }, mn, mx, def });
    };
    auto addBtn = [&](DragId id, int x, int y, int w, int h) {
        app.zones.push_back({ id, ControlKind::Button, { x, y, x + w, y + h }, 0, 1, 0 });
    };

    // CH 1 LEFT / SUB role pills (FULL / BASS / MID / TREB)
    for (int i = 0; i < 4; ++i) {
        addBtn(static_cast<DragId>(static_cast<int>(DragId::L_RoleFull) + i), 36 + i * 40, 66, 37, 20);
    }
    addKnob(DragId::L_Gain,   74, 120, 19, -18.0, 12.0, 3.0);
    addKnob(DragId::L_Limit,  74, 186, 19, 0.0, 1.0, 1.0);
    addKnob(DragId::L_Low90,  74, 252, 18, 0.0, 18.0, 6.0);
    addKnob(DragId::L_Mid150, 74, 318, 18, 40.0, 600.0, 150.0);
    addKnob(DragId::L_Sub65,  74, 384, 18, -12.0, 12.0, 4.5);
    addKnob(DragId::L_Send,   74, 450, 18, 0.0, 1.0, 0.55);
    addKnob(DragId::L_Route,  74, 518, 18, 0.0, 3.0, 1.0);
    addBtn(DragId::L_On,      44, 578, 52, 34);
    addBtn(DragId::L_Pfl,     106, 588, 28, 22);
    addFader(DragId::L_Fader, 174, 486, 124, -18.0, 12.0, 3.0);

    // CH 2 RIGHT / SAT role pills (FULL / BASS / MID / TREB)
    for (int i = 0; i < 4; ++i) {
        addBtn(static_cast<DragId>(static_cast<int>(DragId::R_RoleFull) + i), 222 + i * 40, 66, 37, 20);
    }
    addKnob(DragId::R_Gain,   260, 120, 19, -18.0, 12.0, 0.0);
    addKnob(DragId::R_Limit,  260, 186, 19, 0.0, 1.0, 1.0);
    addKnob(DragId::R_High,   260, 252, 18, -12.0, 12.0, 3.0);
    addKnob(DragId::R_Mid,    260, 318, 18, -12.0, 12.0, 1.0);
    addKnob(DragId::R_Low,    260, 384, 18, 40.0, 1200.0, 150.0);
    addKnob(DragId::R_Send,   260, 450, 18, 0.0, 1.0, 0.35);
    addKnob(DragId::R_Route,  260, 518, 18, 0.0, 3.0, 1.0);
    addBtn(DragId::R_On,      230, 578, 52, 34);
    addBtn(DragId::R_Pfl,     292, 588, 28, 22);
    addFader(DragId::R_Fader, 360, 486, 124, -18.0, 12.0, 0.0);

    // Clickable separate EQ tabs right under the graph
    addBtn(DragId::Tab_EqLeft,  512, 344, 148, 28);
    addBtn(DragId::Tab_EqRight, 672, 344, 158, 28);

    // 10-Band Graphic EQ faders
    for (int i = 0; i < 10; ++i) {
        float fx = 466.0f + i * 44.5f;
        addFader(static_cast<DragId>(static_cast<int>(DragId::Eq0) + i), fx, 412, 184, -12.0, 12.0, 0.0);
    }

    // Right Yamaha Blue FX / Surround & BT Panel
    addKnob(DragId::SurWidth,  1004, 232, 23, 0.0, 1.0, 0.55);
    addKnob(DragId::SurDepth,  1106, 232, 23, 0.0, 1.0, 0.35);
    addBtn(DragId::SurToggle,  978, 288, 154, 26);
    addBtn(DragId::BtButton,   978, 326, 154, 34);
    addFader(DragId::MasterFader, 1118, 418, 190, -12.0, 18.0, 0.0);
}

void drawConsoleFrame(HDC hdc, AppState& app) {
    using namespace console;

    if (!app.backDC) {
        app.backDC = CreateCompatibleDC(hdc);
        app.backBmp = CreateCompatibleBitmap(hdc, kWinW, kWinH);
        app.backOldBmp = SelectObject(app.backDC, app.backBmp);
    }
    HDC memDC = app.backDC;

    Graphics g(memDC);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);

    FontFamily ff(L"Segoe UI");
    Font fontTitle(&ff, 15.0f, FontStyleBold, UnitPixel);
    Font fontHdr(&ff, 13.0f, FontStyleBold, UnitPixel);
    Font fontLbl(&ff, 11.5f, FontStyleBold, UnitPixel);
    Font fontSmall(&ff, 10.5f, FontStyleRegular, UnitPixel);
    Font fontTiny(&ff, 9.5f, FontStyleRegular, UnitPixel);
    Font fontHz(&ff, 15.0f, FontStyleBold, UnitPixel);

    // Outer dark brushed metal chassis
    drawBrushedRect(g, 0, 0, kWinW, kWinH, 0, Col(255, 36, 42, 52), Col(255, 22, 26, 32), Col(255, 14, 16, 20));
    drawBrushedRect(g, 8, 8, kWinW - 16, kWinH - 16, 6, Col(255, 30, 35, 44), Col(255, 20, 24, 30), Col(255, 58, 66, 80));

    // Corner Phillips mounting screws
    drawScrew(g, 20, 334);
    drawScrew(g, kWinW - 20, 334);

    StringFormat sfC;
    sfC.SetAlignment(StringAlignmentCenter);
    sfC.SetLineAlignment(StringAlignmentCenter);
    SolidBrush whiteBr(Col(255, 244, 248, 254));
    SolidBrush mutedBr(Col(255, 168, 180, 198));

    auto roleName = [](dsp::ChannelRole r) -> const wchar_t* {
        switch (r) {
            case dsp::ChannelRole::BassLowPass:    return L"SUB";
            case dsp::ChannelRole::MidBandPass:    return L"MID";
            case dsp::ChannelRole::TrebleHighPass: return L"TREB";
            case dsp::ChannelRole::FullRange:
            default:                               return L"FULL";
        }
    };
    auto drawRolePills = [&](int startX, dsp::ChannelRole activeRole, Color accent) {
        const wchar_t* names[4] = { L"FULL", L"BASS", L"MID", L"TREB" };
        for (int i = 0; i < 4; ++i) {
            bool on = (static_cast<int>(activeRole) == i);
            float px = static_cast<float>(startX + i * 40);
            drawBrushedRect(g, px, 66, 37, 20, 4,
                            on ? Color(255, accent.GetR(), accent.GetG(), accent.GetB()) : Col(255, 36, 44, 56),
                            on ? Color(255, static_cast<BYTE>(accent.GetR() * 0.65f), static_cast<BYTE>(accent.GetG() * 0.65f), static_cast<BYTE>(accent.GetB() * 0.65f)) : Col(255, 22, 27, 35),
                            on ? Col(255, 255, 255, 255) : Col(255, 62, 72, 88));
            SolidBrush tb(on ? Col(255, 14, 18, 24) : Col(255, 184, 196, 214));
            g.DrawString(names[i], -1, &fontTiny, RectF(px, 66, 37, 20), &sfC, &tb);
        }
    };

    // ================= CH 1 LEFT / SUB =================
    drawBrushedRect(g, 28, 28, 174, 616, 6, Col(255, 34, 40, 50), Col(255, 22, 26, 34), Col(255, 54, 62, 76));
    drawBrushedRect(g, 29, 29, 172, 32, 4, Col(255, 26, 92, 176), Col(255, 18, 66, 132), Col(255, 52, 128, 220));
    std::wstring ch1Title = std::wstring(L"CH 1 LEFT • ") + roleName(app.params.left.role);
    g.DrawString(ch1Title.c_str(), -1, &fontHdr, RectF(29, 29, 172, 32), &sfC, &whiteBr);
    drawRolePills(36, app.params.left.role, Col(255, 255, 168, 62));

    drawRotaryKnob(g, 74, 120, 19, normVal(app.params.left.gainDb, -18, 12), Col(255, 236, 240, 246), L"GAIN", L"dB", L"-18", L"+12", fontLbl, fontTiny);
    drawRotaryKnob(g, 74, 186, 19, app.params.limiterEnabled ? 0.78 : 0.08, Col(255, 242, 204, 64), L"COMP /", L"LIMIT", L"OFF", L"ON", fontLbl, fontTiny);
    drawRotaryKnob(g, 74, 252, 18, normVal(app.params.bassBoostDb, 0, 18), Col(255, 62, 196, 108), L"LOW", L"90 Hz", L"0", L"+18", fontLbl, fontTiny);
    drawRotaryKnob(g, 74, 318, 18, normVal(app.params.left.crossoverLowHz, 40, 600), Col(255, 62, 196, 108), L"MID", L"XOVER", L"40", L"600", fontLbl, fontTiny);
    drawRotaryKnob(g, 74, 384, 18, normVal(app.params.left.eqGainDb[1], -12, 12), Col(255, 62, 196, 108), L"SUB", L"62 Hz", L"-12", L"+12", fontLbl, fontTiny);
    drawRotaryKnob(g, 74, 450, 18, app.params.surroundWidth, Col(255, 48, 152, 236), L"SEND", L"WIDTH", L"0", L"100", fontLbl, fontTiny);
    drawRotaryKnob(g, 74, 518, 18, normVal(static_cast<double>(app.params.left.route), 0, 3), Col(255, 224, 68, 62), L"ROUTE", L"/ PAN", L"ST", L"R", fontLbl, fontTiny);

    drawAmberOnButton(g, 44, 578, 52, 34, !app.params.left.muted, fontHdr);
    g.DrawString(L"PEAK", -1, &fontTiny, RectF(42, 616, 56, 14), &sfC, &mutedBr);

    SolidBrush pflLed1(app.activeEqChannel == 0 ? Col(255, 255, 168, 48) : Col(255, 60, 42, 26));
    g.FillEllipse(&pflLed1, 115.0f, 591.0f, 10.0f, 10.0f);
    g.DrawString(L"EQ 1", -1, &fontTiny, RectF(102, 616, 36, 14), &sfC, app.activeEqChannel == 0 ? &whiteBr : &mutedBr);
    SolidBrush peakLed1(app.clipHoldL > 0 ? Col(255, 255, 64, 58) : Col(255, 58, 24, 24));
    g.FillEllipse(&peakLed1, 115.0f, 574.0f, 10.0f, 10.0f);

    drawHardwareFader(g, 174, 486, 124, normVal(app.params.left.gainDb, -18, 12), false, false, fontTiny);
    g.DrawString(L"CH 1", -1, &fontSmall, RectF(154, 618, 40, 14), &sfC, &whiteBr);

    // ================= CH 2 RIGHT / SAT =================
    drawBrushedRect(g, 214, 28, 174, 616, 6, Col(255, 34, 40, 50), Col(255, 22, 26, 34), Col(255, 54, 62, 76));
    drawBrushedRect(g, 215, 29, 172, 32, 4, Col(255, 26, 92, 176), Col(255, 18, 66, 132), Col(255, 52, 128, 220));
    std::wstring ch2Title = std::wstring(L"CH 2 RIGHT • ") + roleName(app.params.right.role);
    g.DrawString(ch2Title.c_str(), -1, &fontHdr, RectF(215, 29, 172, 32), &sfC, &whiteBr);
    drawRolePills(222, app.params.right.role, Col(255, 56, 217, 255));

    drawRotaryKnob(g, 260, 120, 19, normVal(app.params.right.gainDb, -18, 12), Col(255, 236, 240, 246), L"GAIN", L"dB", L"-18", L"+12", fontLbl, fontTiny);
    drawRotaryKnob(g, 260, 186, 19, app.params.limiterEnabled ? 0.78 : 0.08, Col(255, 242, 204, 64), L"LIMIT", L"-0.5 dB", L"OFF", L"ON", fontLbl, fontTiny);
    drawRotaryKnob(g, 260, 252, 18, normVal(app.params.right.eqGainDb[8], -12, 12), Col(255, 62, 196, 108), L"HIGH", L"8 kHz", L"-12", L"+12", fontLbl, fontTiny);
    drawRotaryKnob(g, 260, 318, 18, normVal(app.params.right.eqGainDb[5], -12, 12), Col(255, 62, 196, 108), L"MID", L"1 kHz", L"-12", L"+12", fontLbl, fontTiny);
    drawRotaryKnob(g, 260, 384, 18, normVal(app.params.right.crossoverLowHz, 40, 1200), Col(255, 62, 196, 108), L"LOW", L"HPF Hz", L"40", L"1.2k", fontLbl, fontTiny);
    drawRotaryKnob(g, 260, 450, 18, app.params.surroundDepth, Col(255, 48, 152, 236), L"SEND", L"DEPTH", L"0", L"100", fontLbl, fontTiny);
    drawRotaryKnob(g, 260, 518, 18, normVal(static_cast<double>(app.params.right.route), 0, 3), Col(255, 224, 68, 62), L"PAN", L"ROUTE", L"ST", L"R", fontLbl, fontTiny);

    drawAmberOnButton(g, 230, 578, 52, 34, !app.params.right.muted, fontHdr);
    g.DrawString(L"PEAK", -1, &fontTiny, RectF(228, 616, 56, 14), &sfC, &mutedBr);

    SolidBrush pflLed2(app.activeEqChannel == 1 ? Col(255, 56, 217, 255) : Col(255, 28, 48, 60));
    g.FillEllipse(&pflLed2, 301.0f, 591.0f, 10.0f, 10.0f);
    g.DrawString(L"EQ 2", -1, &fontTiny, RectF(288, 616, 36, 14), &sfC, app.activeEqChannel == 1 ? &whiteBr : &mutedBr);
    SolidBrush peakLed2(app.clipHoldR > 0 ? Col(255, 255, 64, 58) : Col(255, 58, 24, 24));
    g.FillEllipse(&peakLed2, 301.0f, 574.0f, 10.0f, 10.0f);

    drawHardwareFader(g, 360, 486, 124, normVal(app.params.right.gainDb, -18, 12), false, false, fontTiny);
    g.DrawString(L"CH 2", -1, &fontSmall, RectF(340, 618, 40, 14), &sfC, &whiteBr);

    // ================= CENTER: 10-BAND GRAPHIC EQ & LIVE CURVE =================
    drawBrushedRect(g, 402, 28, 534, 616, 6, Col(255, 34, 40, 50), Col(255, 22, 26, 34), Col(255, 54, 62, 76));
    g.DrawString(L"10-BAND GRAPHIC EQ & LIVE CURVE", -1, &fontTitle, RectF(402, 36, 534, 28), &sfC, &whiteBr);

    // Recessed live crossover graph screen
    float gx = 424, gy = 76, gw = 490, gh = 258;
    drawBrushedRect(g, gx, gy, gw, gh, 8, Col(255, 18, 22, 28), Col(255, 11, 14, 18), Col(255, 58, 68, 84));

    const float padL = 36, padR = 16, padT = 20, padB = 26;
    const float pw = gw - padL - padR;
    const float ph = gh - padT - padB;
    const double minLog = std::log10(20.0);
    const double maxLog = std::log10(20000.0);

    Pen gridPen(Col(95, 92, 106, 128), 1.0f);
    Pen zeroPen(Col(165, 142, 158, 180), 1.1f);
    StringFormat sfR;
    sfR.SetAlignment(StringAlignmentFar);
    sfR.SetLineAlignment(StringAlignmentCenter);

    for (int db = -12; db <= 12; db += 6) {
        float y = gy + padT + static_cast<float>((12.0 - db) / 24.0 * ph);
        g.DrawLine(db == 0 ? &zeroPen : &gridPen, gx + padL, y, gx + padL + pw, y);
        wchar_t lbl[16]{};
        swprintf_s(lbl, L"%+d", db);
        g.DrawString(lbl, -1, &fontTiny, RectF(gx + 2, y - 7, padL - 6, 14), &sfR, &mutedBr);
    }

    const double gf[] = { 31, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
    const wchar_t* gl[] = { L"31", L"63", L"125", L"250", L"500", L"1k", L"2k", L"4k", L"8k", L"16k" };
    for (int i = 0; i < 10; ++i) {
        double t = (std::log10(gf[i]) - minLog) / (maxLog - minLog);
        float x = gx + padL + static_cast<float>(t * pw);
        g.DrawLine(&gridPen, x, gy + padT, x, gy + padT + ph);
        g.DrawString(gl[i], -1, &fontTiny, RectF(x - 18, gy + padT + ph + 4, 36, 16), &sfC, &mutedBr);
    }

    // Plot smooth glowing amber & cyan curves (recomputed ONLY when params change!)
    constexpr size_t kPts = AppState::kCurvePts;
    if (app.curveDirty || app.cachedFreqs.size() != kPts) {
        app.cachedFreqs.resize(kPts);
        app.cachedDbL.resize(kPts);
        app.cachedDbR.resize(kPts);
        for (size_t i = 0; i < kPts; ++i) {
            double t = static_cast<double>(i) / static_cast<double>(kPts - 1);
            app.cachedFreqs[i] = std::pow(10.0, minLog + t * (maxLog - minLog));
        }
        app.dsp.computeFrequencyResponse(0, app.cachedFreqs.data(), app.cachedDbL.data(), kPts);
        app.dsp.computeFrequencyResponse(1, app.cachedFreqs.data(), app.cachedDbR.data(), kPts);
        app.curveDirty = false;
    }

    auto drawCurve = [&](const std::vector<double>& dbs, Color lineCol, Color fillTop) {
        float baseY = gy + padT + ph;
        std::vector<PointF> pts(kPts);
        for (size_t i = 0; i < kPts; ++i) {
            double t = static_cast<double>(i) / static_cast<double>(kPts - 1);
            float px = gx + padL + static_cast<float>(t * pw);
            double clamped = std::clamp(dbs[i], -12.0, 12.0);
            float py = gy + padT + static_cast<float>((12.0 - clamped) / 24.0 * ph);
            pts[i] = PointF(px, py);
        }
        GraphicsPath fp;
        fp.AddLine(pts[0].X, baseY, pts[0].X, pts[0].Y);
        fp.AddLines(pts.data(), static_cast<INT>(kPts));
        fp.AddLine(pts[kPts - 1].X, pts[kPts - 1].Y, pts[kPts - 1].X, baseY);
        fp.CloseFigure();

        LinearGradientBrush fg(PointF(gx, gy + padT), PointF(gx, baseY), fillTop, Col(0, fillTop.GetR(), fillTop.GetG(), fillTop.GetB()));
        g.FillPath(&fg, &fp);

        Pen glowPen(Col(75, lineCol.GetR(), lineCol.GetG(), lineCol.GetB()), 5.0f);
        g.DrawLines(&glowPen, pts.data(), static_cast<INT>(kPts));
        Pen corePen(lineCol, 2.2f);
        g.DrawLines(&corePen, pts.data(), static_cast<INT>(kPts));
    };

    drawCurve(app.cachedDbL, Col(255, 255, 168, 62), Col(72, 255, 168, 62));
    drawCurve(app.cachedDbR, Col(255, 56, 217, 255), Col(72, 56, 217, 255));

    // Clickable Separate EQ Channel Tabs under graph
    bool eqL = (app.activeEqChannel == 0);
    drawBrushedRect(g, 512, 344, 148, 28, 6,
                    eqL ? Col(255, 76, 48, 22) : Col(255, 28, 34, 44),
                    eqL ? Col(255, 52, 32, 16) : Col(255, 20, 24, 32),
                    eqL ? Col(255, 255, 168, 62) : Col(255, 58, 68, 84));
    SolidBrush ambBr(Col(255, 255, 168, 62));
    g.FillRectangle(&ambBr, 528.0f, 357.0f, 14.0f, 3.0f);
    g.DrawString(L"CH 1 (LEFT) EQ", -1, &fontLbl, RectF(546, 344, 106, 28), &sfC, eqL ? &whiteBr : &mutedBr);

    bool eqR = (app.activeEqChannel == 1);
    drawBrushedRect(g, 672, 344, 158, 28, 6,
                    eqR ? Col(255, 20, 58, 76) : Col(255, 28, 34, 44),
                    eqR ? Col(255, 14, 40, 54) : Col(255, 20, 24, 32),
                    eqR ? Col(255, 56, 217, 255) : Col(255, 58, 68, 84));
    SolidBrush cynBr(Col(255, 56, 217, 255));
    g.FillRectangle(&cynBr, 688.0f, 357.0f, 14.0f, 3.0f);
    g.DrawString(L"CH 2 (RIGHT) EQ", -1, &fontLbl, RectF(706, 344, 114, 28), &sfC, eqR ? &whiteBr : &mutedBr);

    // 10-band EQ fader scales
    const wchar_t* eqScale[] = { L"+12", L"+6", L"0", L"-6", L"-12" };
    for (int s = 0; s < 5; ++s) {
        float sy = 412.0f + (184.0f * s) / 4.0f;
        g.DrawString(eqScale[s], -1, &fontTiny, RectF(412, sy - 7, 30, 14), &sfR, &mutedBr);
        g.DrawString(eqScale[s], -1, &fontTiny, RectF(896, sy - 7, 30, 14), &sfC, &mutedBr);
    }
    const auto& activeEq = (app.activeEqChannel == 0) ? app.params.left : app.params.right;
    for (int i = 0; i < 10; ++i) {
        float fx = 466.0f + i * 44.5f;
        drawHardwareFader(g, fx, 412, 184, normVal(activeEq.eqGainDb[i], -12, 12), false, false, fontTiny);
        g.DrawString(gl[i], -1, &fontSmall, RectF(fx - 20, 616, 40, 16), &sfC, &whiteBr);
    }

    // ================= RIGHT: YAMAHA BLUE FX / SURROUND & BT =================
    drawBrushedRect(g, 950, 28, 222, 616, 6, Col(255, 28, 66, 122), Col(255, 16, 42, 84), Col(255, 58, 120, 202));
    g.DrawString(L"FX / SURROUND & BT", -1, &fontTitle, RectF(950, 38, 222, 28), &sfC, &whiteBr);

    // Orange 7-segment live crossover readout
    draw7SegHz(g, 982, 84, 158, 62, static_cast<int>(std::round(app.params.left.crossoverLowHz)), fontHz);
    g.DrawString(L"FREQ / PRESET", -1, &fontLbl, RectF(950, 154, 222, 18), &sfC, &whiteBr);

    // Two metallic dark rotary knobs: 3D WIDTH & ROOM DEPTH
    drawRotaryKnob(g, 1004, 232, 23, app.params.surroundWidth, Col(255, 54, 62, 74), L"3D WIDTH", nullptr, nullptr, nullptr, fontLbl, fontTiny, false);
    drawRotaryKnob(g, 1106, 232, 23, app.params.surroundDepth, Col(255, 54, 62, 74), L"ROOM DEPTH", nullptr, nullptr, nullptr, fontLbl, fontTiny, false);

    // Clickable 3D Surround ON/OFF hardware button
    bool surOn = app.params.surroundEnabled;
    drawBrushedRect(g, 978, 288, 154, 26, 6,
                    surOn ? Col(255, 92, 62, 168) : Col(255, 24, 34, 52),
                    surOn ? Col(255, 62, 40, 118) : Col(255, 16, 22, 36),
                    surOn ? Col(255, 196, 156, 255) : Col(255, 68, 92, 130));
    g.DrawString(surOn ? L"●  3D SURROUND ON" : L"○  3D SURROUND OFF", -1, &fontLbl, RectF(978, 288, 154, 26), &sfC, &whiteBr);

    // Bluetooth Receiver badge button
    bool btOn = app.btReceiver.isConnected();
    drawBrushedRect(g, 978, 326, 154, 34, 6,
                    btOn ? Col(255, 28, 92, 152) : Col(255, 22, 34, 52),
                    btOn ? Col(255, 18, 62, 112) : Col(255, 14, 22, 36),
                    btOn ? Col(255, 86, 198, 255) : Col(255, 76, 106, 148));
    std::wstring btTxt = btOn ? L"ᛒ  BT CONNECTED" : L"ᛒ  BT CONNECT";
    g.DrawString(btTxt.c_str(), -1, &fontLbl, RectF(978, 326, 154, 34), &sfC, &whiteBr);

    // Recessed LED Peak Meter Bridge
    drawBrushedRect(g, 972, 396, 102, 214, 6, Col(255, 16, 20, 26), Col(255, 10, 12, 16), Col(255, 62, 86, 118));
    g.DrawString(L"PEAK", -1, &fontTiny, RectF(978, 404, 34, 12), &sfC, &mutedBr);
    g.DrawString(L"PEAK", -1, &fontTiny, RectF(1034, 404, 34, 12), &sfC, &mutedBr);

    auto drawSegBar = [&](float bx, float peak, float rms, bool clip) {
        const float top = 424.0f;
        const float bot = 598.0f;
        const int segs = 14;
        const float gap = 2.5f;
        const float sh = (bot - top - (segs - 1) * gap) / segs;
        int lit = static_cast<int>(std::clamp(rms, 0.0f, 1.0f) * segs + 0.35f);
        int pk = static_cast<int>(std::clamp(peak, 0.0f, 1.0f) * segs) - 1;
        for (int s = 0; s < segs; ++s) {
            float sy = bot - (s + 1) * sh - s * gap;
            bool isOn = (s < lit) || (s == pk && pk >= 0);
            Color c;
            if (s >= 12)      c = isOn ? Col(255, 255, 72, 62) : Col(255, 50, 24, 26);
            else if (s >= 9)  c = isOn ? Col(255, 255, 198, 46) : Col(255, 52, 42, 20);
            else              c = isOn ? Col(255, 42, 224, 122) : Col(255, 18, 44, 34);
            SolidBrush sb(c);
            g.FillRectangle(&sb, bx, sy, 22.0f, sh);
        }
        SolidBrush cb(clip ? Col(255, 255, 64, 58) : Col(255, 42, 48, 56));
        g.FillEllipse(&cb, bx + 7.5f, 415.0f, 7.0f, 7.0f);
    };
    drawSegBar(986, app.meterPeakL, app.meterRmsL, app.clipHoldL > 0);
    drawSegBar(1040, app.meterPeakR, app.meterRmsR, app.clipHoldR > 0);

    const wchar_t* mMarks[] = { L"+8", L"+3", L"0", L"-3", L"-6", L"-12", L"-18", L"-24", L"-30" };
    for (int i = 0; i < 9; ++i) {
        float my = 424.0f + (170.0f * i) / 8.0f;
        g.DrawString(mMarks[i], -1, &fontTiny, RectF(1008, my - 6, 32, 12), &sfC, &mutedBr);
    }
    g.DrawString(L"L", -1, &fontSmall, RectF(986, 616, 22, 16), &sfC, &whiteBr);
    g.DrawString(L"R", -1, &fontSmall, RectF(1040, 616, 22, 16), &sfC, &whiteBr);

    // Signature bright RED Master fader
    drawHardwareFader(g, 1118, 418, 190, normVal(app.params.masterPreampDb, -12, 18), true, true, fontTiny);
    g.DrawString(L"MASTER", -1, &fontSmall, RectF(1090, 616, 56, 16), &sfC, &whiteBr);

    // Subtle bottom status readout with clear Live APO indicator
    std::wstring foot = (app.liveApoSync ? L"● LIVE APO ON  •  " : L"○ LIVE APO OFF (View → Live APO Sync)  •  ")
        + selectedOutputName(app) + L"  •  " + app.statusMsg;
    SolidBrush footBr(app.liveApoSync ? Col(255, 86, 224, 150) : Col(255, 255, 168, 76));
    g.DrawString(foot.c_str(), -1, &fontTiny, RectF(28, 646, 900, 16), nullptr, &footBr);

    BitBlt(hdc, 0, 0, kWinW, kWinH, memDC, 0, 0, SRCCOPY);
}

HitZone* findZone(AppState& app, int x, int y) {
    POINT pt{ x, y };
    for (auto& z : app.zones) {
        if (PtInRect(&z.rect, pt)) return &z;
    }
    return nullptr;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState& app = *g_app;

    switch (msg) {
        case WM_CREATE: {
            app.hWnd = hwnd;
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
            buildHitZones(app);
            populateDevices(app);

            presets::SavedState loaded;
            loaded.dsp = app.params;
            loaded.liveApoSync = presets::isEqualizerApoInstalled();
            if (presets::loadStateFromIni(presets::getDeviceConfigPath(), loaded)) {
                app.params = loaded.dsp;
                app.savedInputId = loaded.inputDeviceId;
                app.savedOutputId = loaded.outputDeviceId;
                applySavedDevices(app, loaded.inputDeviceId, loaded.outputDeviceId);
            }
            // Safety: never launch silently muted on both channels
            if (app.params.left.muted && app.params.right.muted) {
                app.params.left.muted = false;
                app.params.right.muted = false;
            }
            // Always enable Live APO Sync automatically when Equalizer APO is installed
            // so the L/R crossover split takes effect immediately on every launch/restart.
            app.liveApoSync = presets::isEqualizerApoInstalled();
            app.curveDirty = true;
            app.dsp.setParams(app.params);
            if (app.liveApoSync) writeLiveApoConfigNow(app);
            buildMenuBar(app);
            initTrayIcon(app);
            // Scan Bluetooth devices asynchronously so UI startup NEVER freezes
            scanBtDevicesAsync(app, hwnd);

            // Re-sync devices & APO shortly after boot in case USB/headphone audio finishes initializing late
            SetTimer(hwnd, kTimerIdBootRetry, 3000, nullptr);

            if (app.startInBackground) {
                if (app.selectedInputIdx > 0 && app.selectedOutputIdx >= 0 &&
                    app.selectedInputIdx < static_cast<int>(app.inputDevices.size()) &&
                    app.selectedOutputIdx < static_cast<int>(app.outputDevices.size())) {
                    std::wstring err;
                    app.engine.setTestSignal(audio::TestSignal::Off);
                    app.engine.start(app.inputDevices[app.selectedInputIdx], app.outputDevices[app.selectedOutputIdx], err);
                }
                hideToTray(app);
            } else {
                SetTimer(hwnd, kTimerIdMeters, 33, nullptr);
            }
            return 0;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id >= IDM_DEV_OUT_BASE && id < IDM_DEV_OUT_BASE + 32) {
                app.selectedOutputIdx = id - IDM_DEV_OUT_BASE;
                if (app.selectedOutputIdx >= 0 && app.selectedOutputIdx < static_cast<int>(app.outputDevices.size())) {
                    app.savedOutputId = app.outputDevices[app.selectedOutputIdx].id;
                }
                writeLiveApoConfigNow(app);
                saveCurrentState(app);
                buildMenuBar(app);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (id >= IDM_DEV_IN_BASE && id < IDM_DEV_IN_BASE + 32) {
                app.selectedInputIdx = id - IDM_DEV_IN_BASE;
                if (app.selectedInputIdx > 0) app.engine.setTestSignal(audio::TestSignal::Off);
                buildMenuBar(app);
                return 0;
            }
            if (id >= IDM_DEV_BT_BASE && id < IDM_DEV_BT_BASE + 32) {
                app.selectedBtIdx = id - IDM_DEV_BT_BASE;
                buildMenuBar(app);
                return 0;
            }

            switch (id) {
                case IDM_FILE_SAVE:
                    saveCurrentState(app);
                    if (app.liveApoSync) writeLiveApoConfigNow(app);
                    app.statusMsg = L"All Settings Saved to Device!";
                    break;
                case IDM_FILE_LOAD: {
                    presets::SavedState loaded;
                    loaded.dsp = app.params;
                    if (presets::loadStateFromIni(presets::getDeviceConfigPath(), loaded)) {
                        app.params = loaded.dsp;
                        app.liveApoSync = loaded.liveApoSync;
                        applySavedDevices(app, loaded.inputDeviceId, loaded.outputDeviceId);
                        app.curveDirty = true;
                        app.dsp.setParams(app.params);
                        if (app.liveApoSync) writeLiveApoConfigNow(app);
                        app.statusMsg = L"Reloaded Saved Settings";
                    }
                    break;
                }
                case IDM_FILE_EXPORT_APO: {
                    wchar_t fp[MAX_PATH] = L"splitamp_eq.txt";
                    OPENFILENAMEW ofn{ sizeof(ofn) };
                    ofn.hwndOwner = hwnd;
                    ofn.lpstrFilter = L"Equalizer APO Config (*.txt)\0*.txt\0All Files (*.*)\0*.*\0";
                    ofn.lpstrFile = fp;
                    ofn.nMaxFile = MAX_PATH;
                    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
                    ofn.lpstrDefExt = L"txt";
                    if (GetSaveFileNameW(&ofn)) {
                        presets::exportEqualizerApoFile(fp, app.params, selectedOutputGuid(app));
                        app.statusMsg = L"Exported Equalizer APO Config";
                    }
                    break;
                }
                case IDM_FILE_AUTOSTART: {
                    bool en = !presets::isRunOnStartupEnabled();
                    presets::setRunOnStartup(en, getExePath());
                    buildMenuBar(app);
                    app.statusMsg = en ? L"Auto-Start Enabled (Background)" : L"Auto-Start Disabled";
                    break;
                }
                case IDM_FILE_HIDE_TRAY:
                    hideToTray(app);
                    return 0;
                case IDM_FILE_EXIT:
                    app.reallyExit = true;
                    DestroyWindow(hwnd);
                    return 0;
                case IDM_EDIT_BYPASS:
                    app.params.bypass = !app.params.bypass;
                    app.curveDirty = true;
                    app.dsp.setParams(app.params);
                    scheduleLiveApoSync(app);
                    buildMenuBar(app);
                    break;
                case IDM_EDIT_LIMITER:
                    app.params.limiterEnabled = !app.params.limiterEnabled;
                    app.curveDirty = true;
                    app.dsp.setParams(app.params);
                    scheduleLiveApoSync(app);
                    buildMenuBar(app);
                    break;
                case IDM_EDIT_SURROUND:
                    app.params.surroundEnabled = !app.params.surroundEnabled;
                    app.curveDirty = true;
                    app.dsp.setParams(app.params);
                    scheduleLiveApoSync(app);
                    buildMenuBar(app);
                    break;
                case IDM_EDIT_LINK_EQ:
                    app.params.linkEq = !app.params.linkEq;
                    buildMenuBar(app);
                    break;
                case IDM_EDIT_LEFT_EQ:
                    app.activeEqChannel = 0;
                    buildMenuBar(app);
                    break;
                case IDM_EDIT_RIGHT_EQ:
                    app.activeEqChannel = 1;
                    buildMenuBar(app);
                    break;
                case IDM_EDIT_RESET_EQ:
                    app.params.left.eqGainDb.fill(0.0);
                    app.params.right.eqGainDb.fill(0.0);
                    app.curveDirty = true;
                    app.dsp.setParams(app.params);
                    scheduleLiveApoSync(app);
                    break;
                case IDM_VIEW_LIVE_APO:
                    app.liveApoSync = !app.liveApoSync;
                    if (app.liveApoSync) writeLiveApoConfigNow(app);
                    else { restoreDefaultApo(); app.statusMsg = L"Default Flat Mode Restored"; }
                    buildMenuBar(app);
                    break;
                case IDM_VIEW_REFRESH_DEV:
                case IDM_DEV_BT_SCAN:
                    populateDevices(app);
                    scanBtDevicesAsync(app, hwnd);
                    buildMenuBar(app);
                    app.statusMsg = L"Scanning Bluetooth devices...";
                    break;
                case IDM_PRESET_SPLIT:
                    app.params = dsp::DspParams::MakeSplitBassTreble();
                    app.curveDirty = true;
                    app.dsp.setParams(app.params);
                    writeLiveApoConfigNow(app);
                    app.statusMsg = L"Preset: L=Subwoofer (150 Hz) / R=Satellite";
                    break;
                case IDM_PRESET_SWAP:
                    app.params = dsp::DspParams::MakeSwappedTrebleBass();
                    app.curveDirty = true;
                    app.dsp.setParams(app.params);
                    writeLiveApoConfigNow(app);
                    app.statusMsg = L"Preset: L=Satellite / R=Subwoofer";
                    break;
                case IDM_PRESET_RICH:
                    app.params = dsp::DspParams::MakeRichUsbStereo();
                    app.curveDirty = true;
                    app.dsp.setParams(app.params);
                    writeLiveApoConfigNow(app);
                    app.statusMsg = L"Preset: Rich USB Stereo + 3D Surround";
                    break;
                case IDM_PRESET_FLAT:
                    app.params = dsp::DspParams::MakeFlat();
                    app.curveDirty = true;
                    app.dsp.setParams(app.params);
                    writeLiveApoConfigNow(app);
                    app.statusMsg = L"Preset: Flat Neutral";
                    break;
                case IDM_DEV_START_STOP:
                    if (app.engine.isRunning()) {
                        app.engine.stop();
                        app.statusMsg = L"Live WASAPI Engine Stopped";
                    } else if (!app.inputDevices.empty() && !app.outputDevices.empty()) {
                        std::wstring err;
                        if (!app.engine.start(app.inputDevices[app.selectedInputIdx], app.outputDevices[app.selectedOutputIdx], err)) {
                            MessageBoxW(hwnd, err.c_str(), L"WASAPI Engine", MB_OK | MB_ICONINFORMATION);
                        } else {
                            app.statusMsg = L"Live WASAPI Engine Running";
                        }
                    }
                    buildMenuBar(app);
                    break;
                case IDM_DEV_TONE_OFF:
                case IDM_DEV_TONE_SPLIT:
                case IDM_DEV_TONE_PINK:
                case IDM_DEV_TONE_SWEEP:
                    app.engine.setTestSignal(static_cast<audio::TestSignal>(id - IDM_DEV_TONE_OFF));
                    buildMenuBar(app);
                    break;
                case IDM_DEV_BT_CONNECT:
                    if (app.btReceiver.isConnected()) {
                        app.btReceiver.disconnect();
                        app.statusMsg = L"BT Disconnected";
                    } else if (!app.btDevices.empty()) {
                        app.btReceiver.connectAsync(app.btDevices[app.selectedBtIdx], [hwnd]() {
                            PostMessageW(hwnd, WM_BT_STATUS, 0, 0);
                        });
                        app.statusMsg = app.btReceiver.statusText();
                    } else {
                        bt::BluetoothReceiver::openBluetoothSettings();
                    }
                    buildMenuBar(app);
                    break;
                case IDM_DEV_BT_SETTINGS:
                    bt::BluetoothReceiver::openBluetoothSettings();
                    break;
                case IDM_HELP_ABOUT:
                    MessageBoxW(hwnd,
                        L"SplitAmp EQ — Console Edition\n\n"
                        L"• Yamaha MG20XU-Inspired Native C++ Mixer UI\n"
                        L"• 32 Hz LR4 Subsonic HPF + Mono Bass Summing\n"
                        L"• Matched 24 dB/oct Linkwitz-Riley Crossover\n"
                        L"• -0.5 dBFS Soft-Knee Brickwall Limiter\n"
                        L"• Device-Scoped Live Equalizer APO Sync\n"
                        L"• Built-in Bluetooth A2DP Phone Receiver\n\n"
                        L"Tip: Drag knobs vertically, double-click any knob or fader to reset.",
                        L"About SplitAmp EQ", MB_OK | MB_ICONINFORMATION);
                    break;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int x = GET_X_LPARAM(lParam);
            int y = GET_Y_LPARAM(lParam);
            HitZone* z = findZone(app, x, y);
            if (!z) return 0;

            if (z->kind == ControlKind::Button) {
                if (z->id >= DragId::L_RoleFull && z->id <= DragId::L_RoleTreb) {
                    app.params.left.role = static_cast<dsp::ChannelRole>(static_cast<int>(z->id) - static_cast<int>(DragId::L_RoleFull));
                    app.statusMsg = L"CH 1 Role Changed";
                } else if (z->id >= DragId::R_RoleFull && z->id <= DragId::R_RoleTreb) {
                    app.params.right.role = static_cast<dsp::ChannelRole>(static_cast<int>(z->id) - static_cast<int>(DragId::R_RoleFull));
                    app.statusMsg = L"CH 2 Role Changed";
                } else if (z->id == DragId::L_On) {
                    app.params.left.muted = !app.params.left.muted;
                } else if (z->id == DragId::R_On) {
                    app.params.right.muted = !app.params.right.muted;
                } else if (z->id == DragId::L_Pfl || z->id == DragId::Tab_EqLeft) {
                    app.activeEqChannel = 0;
                    app.statusMsg = L"Editing CH 1 (LEFT) 10-Band EQ";
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                } else if (z->id == DragId::R_Pfl || z->id == DragId::Tab_EqRight) {
                    app.activeEqChannel = 1;
                    app.statusMsg = L"Editing CH 2 (RIGHT) 10-Band EQ";
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                } else if (z->id == DragId::SurToggle) {
                    app.params.surroundEnabled = !app.params.surroundEnabled;
                    app.statusMsg = app.params.surroundEnabled ? L"3D Surround Sound ON" : L"3D Surround Sound OFF";
                } else if (z->id == DragId::BtButton) {
                    SendMessageW(hwnd, WM_COMMAND, IDM_DEV_BT_CONNECT, 0);
                    return 0;
                }
                app.curveDirty = true;
                app.dsp.setParams(app.params);
                scheduleLiveApoSync(app);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            if (z->kind == ControlKind::Fader) {
                double norm = 1.0 - static_cast<double>(y - (z->rect.top + 14)) / static_cast<double>(z->rect.bottom - z->rect.top - 28);
                setControlValue(app, z->id, z->minVal + std::clamp(norm, 0.0, 1.0) * (z->maxVal - z->minVal));
            }

            app.activeDrag = z->id;
            app.dragStartY = y;
            app.dragStartVal = getControlValue(app, z->id);
            SetCapture(hwnd);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (app.activeDrag == DragId::None) return 0;
            int y = GET_Y_LPARAM(lParam);
            for (const auto& z : app.zones) {
                if (z.id == app.activeDrag) {
                    if (z.kind == ControlKind::Knob) {
                        double dy = static_cast<double>(app.dragStartY - y);
                        double next = app.dragStartVal + (dy / 140.0) * (z.maxVal - z.minVal);
                        setControlValue(app, z.id, next);
                    } else if (z.kind == ControlKind::Fader) {
                        double norm = 1.0 - static_cast<double>(y - (z.rect.top + 14)) / static_cast<double>(z.rect.bottom - z.rect.top - 28);
                        setControlValue(app, z.id, z.minVal + std::clamp(norm, 0.0, 1.0) * (z.maxVal - z.minVal));
                    }
                    break;
                }
            }
            return 0;
        }

        case WM_LBUTTONUP:
            if (app.activeDrag != DragId::None) {
                app.activeDrag = DragId::None;
                ReleaseCapture();
            }
            return 0;

        case WM_LBUTTONDBLCLK: {
            HitZone* z = findZone(app, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            if (z && z->kind != ControlKind::Button) {
                setControlValue(app, z->id, z->defaultVal);
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(hwnd, &pt);
            HitZone* z = findZone(app, pt.x, pt.y);
            if (z && z->kind != ControlKind::Button) {
                short delta = GET_WHEEL_DELTA_WPARAM(wParam);
                double step = (z->maxVal - z->minVal) * (delta > 0 ? 0.03 : -0.03);
                setControlValue(app, z->id, getControlValue(app, z->id) + step);
            }
            return 0;
        }

        case WM_BT_STATUS:
            if (app.btScanResultPending.exchange(false, std::memory_order_acq_rel)) {
                std::lock_guard<std::mutex> lock(app.btScanResultMutex);
                app.btDevices = std::move(app.pendingBtDevices);
                if (app.selectedBtIdx >= static_cast<int>(app.btDevices.size())) app.selectedBtIdx = 0;
            }
            app.statusMsg = app.btReceiver.statusText();
            buildMenuBar(app);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_TRAYICON:
            if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) restoreFromTray(app);
            else if (lParam == WM_RBUTTONUP) showTrayMenu(app);
            return 0;

        case WM_TIMER:
            if (wParam == kTimerIdApoSync) {
                KillTimer(hwnd, kTimerIdApoSync);
                writeLiveApoConfigNow(app);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (wParam == kTimerIdBootRetry) {
                KillTimer(hwnd, kTimerIdBootRetry);
                populateDevices(app);
                if (!app.savedOutputId.empty()) {
                    applySavedDevices(app, app.savedInputId, app.savedOutputId);
                }
                if (app.liveApoSync) {
                    writeLiveApoConfigNow(app);
                }
                buildMenuBar(app);
                if (!app.hiddenToTray) InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (wParam == kTimerIdMeters) {
                if (app.hiddenToTray) return 0;
                std::wstring audioStatus = app.engine.lastStatus();
                if (audioStatus != app.lastAudioStatus) {
                    app.lastAudioStatus = std::move(audioStatus);
                    app.statusMsg = app.lastAudioStatus;
                    buildMenuBar(app);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                auto m = app.dsp.consumeMeters();
                float prevL = app.meterPeakL;
                float prevR = app.meterPeakR;
                int prevCL = app.clipHoldL;
                int prevCR = app.clipHoldR;

                app.meterPeakL = std::max(m.peakLeft, app.meterPeakL * 0.85f);
                app.meterPeakR = std::max(m.peakRight, app.meterPeakR * 0.85f);
                app.meterRmsL = m.rmsLeft;
                app.meterRmsR = m.rmsRight;
                if (m.clippedLeft) app.clipHoldL = 20; else if (app.clipHoldL > 0) --app.clipHoldL;
                if (m.clippedRight) app.clipHoldR = 20; else if (app.clipHoldR > 0) --app.clipHoldR;

                bool changed = app.engine.isRunning() ||
                               std::abs(app.meterPeakL - prevL) > 0.005f ||
                               std::abs(app.meterPeakR - prevR) > 0.005f ||
                               app.clipHoldL != prevCL || app.clipHoldR != prevCR;
                if (changed) {
                    RECT meterOnly{ 970, 394, 1076, 612 };
                    InvalidateRect(hwnd, &meterOnly, FALSE);
                }
            }
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            drawConsoleFrame(hdc, app);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_QUERYENDSESSION:
            app.systemShuttingDown = true;
            return TRUE;

        case WM_ENDSESSION:
            if (wParam) {
                app.systemShuttingDown = true;
                saveCurrentState(app);
            }
            return 0;

        case WM_CLOSE:
            if (!app.reallyExit) {
                hideToTray(app);
                return 0;
            }
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kTimerIdMeters);
            KillTimer(hwnd, kTimerIdApoSync);
            KillTimer(hwnd, kTimerIdBootRetry);
            app.btReceiver.disconnect();
            Shell_NotifyIconW(NIM_DELETE, &app.nid);
            saveCurrentState(app);
            // Only restore flat default mode when the user EXPLICITLY exits SplitAmp EQ —
            // keep config intact during Windows restart/shutdown so boot resumes seamlessly!
            if (!app.systemShuttingDown) {
                restoreDefaultApo();
            }
            app.engine.stop();
            if (app.hMenu) DestroyMenu(app.hMenu);
            if (app.backDC) {
                SelectObject(app.backDC, app.backOldBmp);
                DeleteObject(app.backBmp);
                DeleteDC(app.backDC);
                app.backDC = nullptr;
            }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR lpCmdLine, int nCmdShow) {
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    AppState app;
    g_app = &app;
    if (lpCmdLine && wcsstr(lpCmdLine, L"--background") != nullptr) {
        app.startInBackground = true;
    }

    Gdiplus::GdiplusStartupInput gsi;
    Gdiplus::GdiplusStartup(&app.gdiplusToken, &gsi, nullptr);

    if (!app.startInBackground) {
        ui::showSplashAndAnimate(hInst, 1050);
    }

    const wchar_t* cls = L"SplitAmpEQConsoleWindow";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = cls;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hIconSm = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APPICON));
    RegisterClassExW(&wc);

    RECT wr{ 0, 0, kWinW, kWinH };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&wr, style, TRUE);

    HWND hwnd = CreateWindowExW(
        0, cls, L"SplitAmp EQ", style,
        CW_USEDEFAULT, CW_USEDEFAULT,
        wr.right - wr.left, wr.bottom - wr.top,
        nullptr, nullptr, hInst, nullptr
    );
    if (!hwnd) {
        Gdiplus::GdiplusShutdown(app.gdiplusToken);
        return 1;
    }

    if (!app.startInBackground) {
        ShowWindow(hwnd, nCmdShow);
        UpdateWindow(hwnd);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (app.btScanThread.joinable()) app.btScanThread.join();
    Gdiplus::GdiplusShutdown(app.gdiplusToken);
    return static_cast<int>(msg.wParam);
}
