#include "audio_engine.h"
#include "dsp_engine.h"
#include "presets.h"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#pragma comment(linker,"\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

constexpr COLORREF kColBg = RGB(22, 25, 34);
constexpr COLORREF kColCard = RGB(31, 36, 48);
constexpr COLORREF kColBorder = RGB(52, 60, 78);
constexpr COLORREF kColText = RGB(232, 237, 245);
constexpr COLORREF kColMuted = RGB(148, 160, 180);
constexpr COLORREF kColLeft = RGB(255, 140, 59);   // Amber/Orange for Left
constexpr COLORREF kColRight = RGB(59, 200, 255);  // Cyan for Right
constexpr COLORREF kColGreen = RGB(47, 211, 138);
constexpr COLORREF kColRed = RGB(255, 77, 90);

constexpr UINT_PTR kTimerIdMeters = 1;
constexpr UINT_PTR kTimerIdApoSync = 2;
constexpr UINT WM_TRAYICON = WM_APP + 101;
constexpr UINT kTrayIconId = 1;

enum ControlId : int {
    ID_BTN_START = 1001,
    ID_CHK_BYPASS,
    ID_BTN_EXPORT_APO,
    ID_CMB_INPUT,
    ID_CMB_OUTPUT,
    ID_BTN_REFRESH,
    ID_CMB_TEST_SIGNAL,
    ID_BTN_PRESET_SPLIT,
    ID_BTN_PRESET_SWAP,
    ID_BTN_PRESET_RICH,
    ID_BTN_PRESET_FLAT,

    // Tray menu commands
    ID_TRAY_OPEN = 1600,
    ID_TRAY_START_STOP,
    ID_TRAY_BYPASS,
    ID_TRAY_EXIT,

    // Left channel controls
    ID_CMB_L_ROUTE = 1100,
    ID_CMB_L_ROLE,
    ID_SLD_L_LOW,
    ID_SLD_L_HIGH,
    ID_SLD_L_GAIN,
    ID_CHK_L_MUTE,
    ID_CHK_L_PHASE,

    // Right channel controls
    ID_CMB_R_ROUTE = 1200,
    ID_CMB_R_ROLE,
    ID_SLD_R_LOW,
    ID_SLD_R_HIGH,
    ID_SLD_R_GAIN,
    ID_CHK_R_MUTE,
    ID_CHK_R_PHASE,

    // EQ controls
    ID_BTN_EQ_LEFT = 1300,
    ID_BTN_EQ_RIGHT,
    ID_CHK_LINK_EQ,
    ID_BTN_EQ_RESET,
    ID_SLD_EQ_BASE = 1310, // 10 sliders: 1310..1319

    // Master Amp controls
    ID_SLD_MASTER_PREAMP = 1400,
    ID_SLD_BASS_BOOST,
    ID_CHK_LIMITER,
    ID_BTN_SAVE_INI,
    ID_BTN_LOAD_INI,

    // 3D Surround Sound controls
    ID_CHK_SURROUND = 1500,
    ID_SLD_SURROUND_WIDTH,
    ID_SLD_SURROUND_DEPTH,
    ID_CHK_AUTOSTART,
    ID_CHK_LIVE_APO,
};

struct AppState {
    dsp::DspEngine dsp;
    audio::AudioEngine engine{dsp};
    dsp::DspParams params = dsp::DspParams::MakeSplitBassTreble();

    std::vector<audio::AudioDeviceInfo> inputDevices;
    std::vector<audio::AudioDeviceInfo> outputDevices;

    int activeEqChannel = 0; // 0 = Left, 1 = Right
    bool syncingUi = false;
    bool hiddenToTray = false;
    bool reallyExit = false;
    bool trayTipShown = false;
    bool startInBackground = false;
    bool liveApoSync = false;
    NOTIFYICONDATAW nid{};

    float meterPeakL = 0.0f;
    float meterPeakR = 0.0f;
    float meterRmsL = 0.0f;
    float meterRmsR = 0.0f;
    int clipHoldL = 0;
    int clipHoldR = 0;

    HFONT fontTitle = nullptr;
    HFONT fontHeader = nullptr;
    HFONT fontUi = nullptr;
    HFONT fontSmall = nullptr;
    HBRUSH brushBg = nullptr;
    HBRUSH brushCard = nullptr;

    HWND hWnd = nullptr;
    HWND hBtnStart = nullptr;
    HWND hChkBypass = nullptr;
    HWND hCmbInput = nullptr;
    HWND hCmbOutput = nullptr;
    HWND hCmbTest = nullptr;
    HWND hLblStatus = nullptr;

    // Left controls
    HWND hCmbLRoute = nullptr, hCmbLRole = nullptr;
    HWND hSldLLow = nullptr, hSldLHigh = nullptr, hSldLGain = nullptr;
    HWND hLblLLow = nullptr, hLblLHigh = nullptr, hLblLGain = nullptr;
    HWND hChkLMute = nullptr, hChkLPhase = nullptr;

    // Right controls
    HWND hCmbRRoute = nullptr, hCmbRRole = nullptr;
    HWND hSldRLow = nullptr, hSldRHigh = nullptr, hSldRGain = nullptr;
    HWND hLblRLow = nullptr, hLblRHigh = nullptr, hLblRGain = nullptr;
    HWND hChkRMute = nullptr, hChkRPhase = nullptr;

    // EQ controls
    HWND hBtnEqLeft = nullptr, hBtnEqRight = nullptr;
    HWND hChkLinkEq = nullptr;
    HWND hSldEq[dsp::kNumEqBands]{};
    HWND hLblEqVal[dsp::kNumEqBands]{};

    // Master Amp controls
    HWND hSldMaster = nullptr, hSldBass = nullptr;
    HWND hLblMaster = nullptr, hLblBass = nullptr;
    HWND hChkLimiter = nullptr;

    // 3D Surround Sound controls
    HWND hChkSurround = nullptr;
    HWND hSldSurroundWidth = nullptr, hSldSurroundDepth = nullptr;
    HWND hLblSurroundWidth = nullptr, hLblSurroundDepth = nullptr;
    HWND hChkAutoStart = nullptr;
    HWND hChkLiveApo = nullptr;

    RECT graphRect{ 20, 134, 880, 314 };
    RECT meterRect{ 894, 134, 1054, 314 };
};

AppState* g_app = nullptr;

std::wstring getExePath() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return path;
}

std::wstring getExeDirIniPath() {
    return presets::getDeviceConfigPath();
}

void saveCurrentState(const AppState& app) {
    presets::SavedState st;
    st.dsp = app.params;
    st.liveApoSync = app.liveApoSync;
    int inIdx = static_cast<int>(SendMessageW(app.hCmbInput, CB_GETCURSEL, 0, 0));
    int outIdx = static_cast<int>(SendMessageW(app.hCmbOutput, CB_GETCURSEL, 0, 0));
    if (inIdx >= 0 && inIdx < static_cast<int>(app.inputDevices.size())) {
        st.inputDeviceId = app.inputDevices[inIdx].id;
    }
    if (outIdx >= 0 && outIdx < static_cast<int>(app.outputDevices.size())) {
        st.outputDeviceId = app.outputDevices[outIdx].id;
    }
    presets::saveStateToIni(getExeDirIniPath(), st);
}

void writeLiveApoConfigNow(AppState& app) {
    if (!app.liveApoSync || !presets::isEqualizerApoInstalled()) return;
    std::wstring path = presets::defaultEqualizerApoConfigPath() + L"\\config.txt";
    if (presets::exportEqualizerApoFile(path, app.params)) {
        SetWindowTextW(app.hLblStatus, L"Live APO Synced");
    }
}

void scheduleLiveApoSync(AppState& app) {
    if (!app.liveApoSync || !app.hWnd || !presets::isEqualizerApoInstalled()) return;
    // Debounce writes (45 ms) so slider drags feel instant and apply system-wide immediately
    SetTimer(app.hWnd, kTimerIdApoSync, 45, nullptr);
}

void applySavedDevices(AppState& app, const std::wstring& inId, const std::wstring& outId) {
    if (!inId.empty()) {
        for (size_t i = 0; i < app.inputDevices.size(); ++i) {
            if (app.inputDevices[i].id == inId) {
                SendMessageW(app.hCmbInput, CB_SETCURSEL, static_cast<WPARAM>(i), 0);
                break;
            }
        }
    }
    if (!outId.empty()) {
        for (size_t i = 0; i < app.outputDevices.size(); ++i) {
            if (app.outputDevices[i].id == outId) {
                SendMessageW(app.hCmbOutput, CB_SETCURSEL, static_cast<WPARAM>(i), 0);
                break;
            }
        }
    }
}

std::wstring formatDb(double db) {
    wchar_t buf[32]{};
    swprintf_s(buf, L"%+.1f dB", db);
    return buf;
}

std::wstring formatHz(double hz) {
    wchar_t buf[32]{};
    if (hz >= 1000.0) {
        swprintf_s(buf, L"%.2f kHz", hz / 1000.0);
    } else {
        swprintf_s(buf, L"%.0f Hz", hz);
    }
    return buf;
}

void setDarkTitleBar(HWND hwnd) {
    BOOL dark = TRUE;
    // DWMWA_USE_IMMERSIVE_DARK_MODE = 20 on Windows 10 2004+ / Windows 11
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
}

HWND makeLabel(HWND parent, const wchar_t* text, int x, int y, int w, int h, HFONT font, DWORD extraStyle = 0) {
    HWND hw = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | extraStyle, x, y, w, h, parent, nullptr, nullptr, nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return hw;
}

HWND makeButton(HWND parent, const wchar_t* text, int id, int x, int y, int w, int h, HFONT font) {
    HWND hw = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return hw;
}

HWND makeCheck(HWND parent, const wchar_t* text, int id, int x, int y, int w, int h, HFONT font) {
    HWND hw = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return hw;
}

HWND makeCombo(HWND parent, int id, int x, int y, int w, int h, HFONT font) {
    HWND hw = CreateWindowExW(0, L"COMBOBOX", nullptr, WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return hw;
}

HWND makeSlider(HWND parent, int id, int x, int y, int w, int h, int minVal, int maxVal, bool vertical = false) {
    DWORD style = WS_CHILD | WS_VISIBLE | TBS_NOTICKS | (vertical ? TBS_VERT : TBS_HORZ);
    HWND hw = CreateWindowExW(0, TRACKBAR_CLASSW, nullptr, style, x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(hw, TBM_SETRANGE, TRUE, MAKELONG(minVal, maxVal));
    return hw;
}

void populateDevices(AppState& app) {
    app.inputDevices = audio::AudioEngine::enumerateInputDevices();
    app.outputDevices = audio::AudioEngine::enumerateOutputDevices();

    SendMessageW(app.hCmbInput, CB_RESETCONTENT, 0, 0);
    for (const auto& d : app.inputDevices) {
        SendMessageW(app.hCmbInput, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(d.name.c_str()));
    }
    if (!app.inputDevices.empty()) {
        SendMessageW(app.hCmbInput, CB_SETCURSEL, 0, 0);
    }

    SendMessageW(app.hCmbOutput, CB_RESETCONTENT, 0, 0);
    int preferredOut = 0;
    for (size_t i = 0; i < app.outputDevices.size(); ++i) {
        const auto& d = app.outputDevices[i];
        SendMessageW(app.hCmbOutput, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(d.name.c_str()));
        std::wstring lower = d.name;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
        if (lower.find(L"usb") != std::wstring::npos || lower.find(L"headphone") != std::wstring::npos) {
            preferredOut = static_cast<int>(i);
        }
    }
    if (!app.outputDevices.empty()) {
        SendMessageW(app.hCmbOutput, CB_SETCURSEL, preferredOut, 0);
    }
}

void updateEqSlidersFromParams(AppState& app) {
    const auto& cfg = (app.activeEqChannel == 0) ? app.params.left : app.params.right;
    for (int i = 0; i < dsp::kNumEqBands; ++i) {
        // Vertical slider has min at top, max at bottom -> invert so +12 dB is UP
        int pos = static_cast<int>(std::round((12.0 - cfg.eqGainDb[i]) * 10.0));
        pos = std::clamp(pos, 0, 240);
        SendMessageW(app.hSldEq[i], TBM_SETPOS, TRUE, pos);
        SetWindowTextW(app.hLblEqVal[i], formatDb(cfg.eqGainDb[i]).c_str());
    }
    SetWindowTextW(app.hBtnEqLeft, app.activeEqChannel == 0 ? L"[• LEFT EQ]" : L"LEFT EQ");
    SetWindowTextW(app.hBtnEqRight, app.activeEqChannel == 1 ? L"[• RIGHT EQ]" : L"RIGHT EQ");
}

void updateControlEnableStates(AppState& app) {
    auto updateRole = [](dsp::ChannelRole role, HWND sldLow, HWND sldHigh, HWND lblLow, HWND lblHigh) {
        bool enLow = (role != dsp::ChannelRole::FullRange);
        bool enHigh = (role == dsp::ChannelRole::MidBandPass);
        EnableWindow(sldLow, enLow);
        EnableWindow(lblLow, enLow);
        EnableWindow(sldHigh, enHigh);
        EnableWindow(lblHigh, enHigh);
    };
    updateRole(app.params.left.role, app.hSldLLow, app.hSldLHigh, app.hLblLLow, app.hLblLHigh);
    updateRole(app.params.right.role, app.hSldRLow, app.hSldRHigh, app.hLblRLow, app.hLblRHigh);

    bool surEn = app.params.surroundEnabled;
    EnableWindow(app.hSldSurroundWidth, surEn);
    EnableWindow(app.hLblSurroundWidth, surEn);
    EnableWindow(app.hSldSurroundDepth, surEn);
    EnableWindow(app.hLblSurroundDepth, surEn);
}

void syncUiFromParams(AppState& app) {
    app.syncingUi = true;

    Button_SetCheck(app.hChkBypass, app.params.bypass ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(app.hChkLinkEq, app.params.linkEq ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(app.hChkLimiter, app.params.limiterEnabled ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(app.hChkSurround, app.params.surroundEnabled ? BST_CHECKED : BST_UNCHECKED);

    // Left
    SendMessageW(app.hCmbLRoute, CB_SETCURSEL, static_cast<int>(app.params.left.route), 0);
    SendMessageW(app.hCmbLRole, CB_SETCURSEL, static_cast<int>(app.params.left.role), 0);
    SendMessageW(app.hSldLLow, TBM_SETPOS, TRUE, static_cast<int>(std::clamp(app.params.left.crossoverLowHz, 40.0, 6000.0)));
    SendMessageW(app.hSldLHigh, TBM_SETPOS, TRUE, static_cast<int>(std::clamp(app.params.left.crossoverHighHz, 200.0, 12000.0)));
    SendMessageW(app.hSldLGain, TBM_SETPOS, TRUE, static_cast<int>(std::round((app.params.left.gainDb + 18.0) * 10.0)));
    Button_SetCheck(app.hChkLMute, app.params.left.muted ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(app.hChkLPhase, app.params.left.invertPhase ? BST_CHECKED : BST_UNCHECKED);

    SetWindowTextW(app.hLblLLow, (L"Cutoff/Low: " + formatHz(app.params.left.crossoverLowHz)).c_str());
    SetWindowTextW(app.hLblLHigh, (L"Mid High: " + formatHz(app.params.left.crossoverHighHz)).c_str());
    SetWindowTextW(app.hLblLGain, (L"Ch Gain: " + formatDb(app.params.left.gainDb)).c_str());

    // Right
    SendMessageW(app.hCmbRRoute, CB_SETCURSEL, static_cast<int>(app.params.right.route), 0);
    SendMessageW(app.hCmbRRole, CB_SETCURSEL, static_cast<int>(app.params.right.role), 0);
    SendMessageW(app.hSldRLow, TBM_SETPOS, TRUE, static_cast<int>(std::clamp(app.params.right.crossoverLowHz, 40.0, 6000.0)));
    SendMessageW(app.hSldRHigh, TBM_SETPOS, TRUE, static_cast<int>(std::clamp(app.params.right.crossoverHighHz, 200.0, 12000.0)));
    SendMessageW(app.hSldRGain, TBM_SETPOS, TRUE, static_cast<int>(std::round((app.params.right.gainDb + 18.0) * 10.0)));
    Button_SetCheck(app.hChkRMute, app.params.right.muted ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(app.hChkRPhase, app.params.right.invertPhase ? BST_CHECKED : BST_UNCHECKED);

    SetWindowTextW(app.hLblRLow, (L"Cutoff/Low: " + formatHz(app.params.right.crossoverLowHz)).c_str());
    SetWindowTextW(app.hLblRHigh, (L"Mid High: " + formatHz(app.params.right.crossoverHighHz)).c_str());
    SetWindowTextW(app.hLblRGain, (L"Ch Gain: " + formatDb(app.params.right.gainDb)).c_str());

    // Master Amp
    SendMessageW(app.hSldMaster, TBM_SETPOS, TRUE, static_cast<int>(std::round((app.params.masterPreampDb + 12.0) * 10.0)));
    SendMessageW(app.hSldBass, TBM_SETPOS, TRUE, static_cast<int>(std::round(app.params.bassBoostDb * 10.0)));
    SetWindowTextW(app.hLblMaster, (L"Preamp / Amp: " + formatDb(app.params.masterPreampDb)).c_str());
    SetWindowTextW(app.hLblBass, (L"Bass Boost (90 Hz): " + formatDb(app.params.bassBoostDb)).c_str());

    // 3D Surround
    int wPct = static_cast<int>(std::round(std::clamp(app.params.surroundWidth, 0.0, 1.0) * 100.0));
    int dPct = static_cast<int>(std::round(std::clamp(app.params.surroundDepth, 0.0, 1.0) * 100.0));
    SendMessageW(app.hSldSurroundWidth, TBM_SETPOS, TRUE, wPct);
    SendMessageW(app.hSldSurroundDepth, TBM_SETPOS, TRUE, dPct);
    wchar_t sbuf[64]{};
    swprintf_s(sbuf, L"Stereo Width: %d%%", wPct);
    SetWindowTextW(app.hLblSurroundWidth, sbuf);
    swprintf_s(sbuf, L"3D Room Depth: %d%%", dPct);
    SetWindowTextW(app.hLblSurroundDepth, sbuf);

    updateEqSlidersFromParams(app);
    updateControlEnableStates(app);

    app.syncingUi = false;
    app.dsp.setParams(app.params);
    InvalidateRect(app.hWnd, &app.graphRect, FALSE);
    UpdateWindow(app.hWnd);
    if (!app.syncingUi) {
        scheduleLiveApoSync(app);
    }
}

void initTrayIcon(AppState& app) {
    app.nid = {};
    app.nid.cbSize = sizeof(app.nid);
    app.nid.hWnd = app.hWnd;
    app.nid.uID = kTrayIconId;
    app.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    app.nid.uCallbackMessage = WM_TRAYICON;
    app.nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(app.nid.szTip, L"SplitAmp EQ — Running");
    Shell_NotifyIconW(NIM_ADD, &app.nid);
}

void removeTrayIcon(AppState& app) {
    Shell_NotifyIconW(NIM_DELETE, &app.nid);
}

void hideToTray(AppState& app) {
    if (app.hiddenToTray) return;
    app.hiddenToTray = true;
    KillTimer(app.hWnd, kTimerIdMeters); // Stop UI redraw timer to minimize CPU in background
    ShowWindow(app.hWnd, SW_HIDE);

    // Trim unused UI working-set pages so background RAM stays tiny
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));

    if (!app.trayTipShown) {
        app.trayTipShown = true;
        app.nid.uFlags = NIF_INFO;
        wcscpy_s(app.nid.szInfoTitle, L"SplitAmp EQ");
        wcscpy_s(app.nid.szInfo, L"Running in the background (low-resource mode). Right-click the tray icon to open or exit.");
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
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN, L"Open SplitAmp EQ");
    AppendMenuW(menu, MF_STRING, ID_TRAY_START_STOP, app.engine.isRunning() ? L"Stop Audio Engine" : L"Start Audio Engine");
    AppendMenuW(menu, MF_STRING | (app.params.bypass ? MF_CHECKED : MF_UNCHECKED), ID_TRAY_BYPASS, L"Bypass EQ");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Exit SplitAmp EQ");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(app.hWnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, app.hWnd, nullptr);
    DestroyMenu(menu);
}

void drawRoundCard(HDC hdc, RECT r, COLORREF fill, COLORREF border, int radius = 8) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBr = SelectObject(hdc, br);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(br);
    DeleteObject(pen);
}

void drawFrequencyGraph(HDC hdc, AppState& app) {
    RECT r = app.graphRect;
    int w = r.right - r.left;
    int h = r.bottom - r.top;

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, bmp);

    RECT local{ 0, 0, w, h };
    drawRoundCard(memDC, local, RGB(18, 21, 29), kColBorder, 8);

    const int padL = 44, padR = 16, padT = 24, padB = 26;
    const int plotW = w - padL - padR;
    const int plotH = h - padT - padB;

    SetBkMode(memDC, TRANSPARENT);
    SelectObject(memDC, app.fontSmall);

    // Horizontal dB grid lines (-24 to +24)
    HPEN gridPen = CreatePen(PS_SOLID, 1, RGB(40, 46, 62));
    HPEN zeroPen = CreatePen(PS_SOLID, 1, RGB(78, 90, 114));
    SetTextColor(memDC, kColMuted);

    for (int db = -24; db <= 24; db += 12) {
        int y = padT + static_cast<int>((24.0 - db) / 48.0 * plotH);
        SelectObject(memDC, db == 0 ? zeroPen : gridPen);
        MoveToEx(memDC, padL, y, nullptr);
        LineTo(memDC, padL + plotW, y);
        wchar_t lbl[16]{};
        swprintf_s(lbl, L"%+d", db);
        RECT tr{ 4, y - 8, padL - 6, y + 8 };
        DrawTextW(memDC, lbl, -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }

    // Vertical log frequency grid
    const double gridFreqs[] = { 31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
    const wchar_t* gridLabels[] = { L"31", L"62", L"125", L"250", L"500", L"1k", L"2k", L"4k", L"8k", L"16k" };
    const double minLog = std::log10(20.0);
    const double maxLog = std::log10(20000.0);

    for (int i = 0; i < 10; ++i) {
        double t = (std::log10(gridFreqs[i]) - minLog) / (maxLog - minLog);
        int x = padL + static_cast<int>(t * plotW);
        SelectObject(memDC, gridPen);
        MoveToEx(memDC, x, padT, nullptr);
        LineTo(memDC, x, padT + plotH);
        RECT tr{ x - 18, padT + plotH + 4, x + 18, padT + plotH + 22 };
        DrawTextW(memDC, gridLabels[i], -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    DeleteObject(gridPen);
    DeleteObject(zeroPen);

    // Legend & active mode badges
    RECT leg{ padL, 4, w - padR, 20 };
    if (app.params.bypass) {
        SetTextColor(memDC, kColRed);
        DrawTextW(memDC, L"BYPASSED — FLAT 0 dB", -1, &leg, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else if (app.params.surroundEnabled) {
        SetTextColor(memDC, RGB(196, 132, 255));
        wchar_t sBadge[96]{};
        swprintf_s(sBadge, L"LIVE RESPONSE  •  3D SURROUND ON (W:%d%% D:%d%%)",
            static_cast<int>(std::round(app.params.surroundWidth * 100.0)),
            static_cast<int>(std::round(app.params.surroundDepth * 100.0)));
        DrawTextW(memDC, sBadge, -1, &leg, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else {
        SetTextColor(memDC, kColMuted);
        DrawTextW(memDC, L"LIVE RESPONSE (20 Hz – 20 kHz)", -1, &leg, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    SetTextColor(memDC, kColLeft);
    RECT legL{ w - 210, 4, w - 115, 20 };
    DrawTextW(memDC, L"● LEFT CH", -1, &legL, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    SetTextColor(memDC, kColRight);
    RECT legR{ w - 110, 4, w - 14, 20 };
    DrawTextW(memDC, L"● RIGHT CH", -1, &legR, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    // Compute and plot both curves
    constexpr size_t kNumPts = 180;
    std::vector<double> freqs(kNumPts), dbL(kNumPts), dbR(kNumPts);
    for (size_t i = 0; i < kNumPts; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(kNumPts - 1);
        freqs[i] = std::pow(10.0, minLog + t * (maxLog - minLog));
    }
    app.dsp.computeFrequencyResponse(0, freqs.data(), dbL.data(), kNumPts);
    app.dsp.computeFrequencyResponse(1, freqs.data(), dbR.data(), kNumPts);

    auto plotCurve = [&](const std::vector<double>& dbVals, COLORREF col) {
        HPEN pen = CreatePen(PS_SOLID, 2, col);
        HGDIOBJ oldPen = SelectObject(memDC, pen);
        for (size_t i = 0; i < kNumPts; ++i) {
            double t = static_cast<double>(i) / static_cast<double>(kNumPts - 1);
            int x = padL + static_cast<int>(t * plotW);
            double clampedDb = std::clamp(dbVals[i], -24.0, 24.0);
            int y = padT + static_cast<int>((24.0 - clampedDb) / 48.0 * plotH);
            if (i == 0) MoveToEx(memDC, x, y, nullptr);
            else LineTo(memDC, x, y);
        }
        SelectObject(memDC, oldPen);
        DeleteObject(pen);
    };

    plotCurve(dbL, kColLeft);
    plotCurve(dbR, kColRight);

    BitBlt(hdc, r.left, r.top, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDC);
}

void drawMeters(HDC hdc, AppState& app) {
    RECT r = app.meterRect;
    int w = r.right - r.left;
    int h = r.bottom - r.top;

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, bmp);

    RECT local{ 0, 0, w, h };
    drawRoundCard(memDC, local, RGB(18, 21, 29), kColBorder, 8);

    SetBkMode(memDC, TRANSPARENT);
    SelectObject(memDC, app.fontSmall);
    SetTextColor(memDC, kColMuted);
    RECT titleR{ 0, 5, w, 22 };
    DrawTextW(memDC, L"OUTPUT METERS", -1, &titleR, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    auto drawBar = [&](int x, int bw, float peak, float rms, COLORREF baseCol, const wchar_t* label, bool clipped) {
        const int top = 30;
        const int bot = h - 26;
        const int barH = bot - top;

        // Track
        RECT bg{ x, top, x + bw, bot };
        HBRUSH trBr = CreateSolidBrush(RGB(34, 40, 54));
        FillRect(memDC, &bg, trBr);
        DeleteObject(trBr);

        // RMS fill
        float clampedRms = std::clamp(rms, 0.0f, 1.0f);
        int fillH = static_cast<int>(clampedRms * barH);
        if (fillH > 0) {
            RECT fR{ x + 2, bot - fillH, x + bw - 2, bot - 1 };
            HBRUSH fBr = CreateSolidBrush(baseCol);
            FillRect(memDC, &fR, fBr);
            DeleteObject(fBr);
        }

        // Peak line
        float clampedPk = std::clamp(peak, 0.0f, 1.0f);
        int pkY = bot - static_cast<int>(clampedPk * barH);
        if (pkY < bot - 2) {
            RECT pkR{ x + 1, std::max(top, pkY - 2), x + bw - 1, std::max(top + 2, pkY + 1) };
            HBRUSH pBr = CreateSolidBrush(clipped ? kColRed : kColGreen);
            FillRect(memDC, &pkR, pBr);
            DeleteObject(pBr);
        }

        // Clip dot
        RECT clipR{ x + bw / 2 - 4, top - 8, x + bw / 2 + 4, top - 2 };
        HBRUSH cBr = CreateSolidBrush(clipped ? kColRed : RGB(46, 52, 68));
        FillRect(memDC, &clipR, cBr);
        DeleteObject(cBr);

        // Label
        SetTextColor(memDC, baseCol);
        RECT lR{ x - 10, bot + 4, x + bw + 10, h - 4 };
        DrawTextW(memDC, label, -1, &lR, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    };

    drawBar(28, 36, app.meterPeakL, app.meterRmsL, kColLeft, L"LEFT", app.clipHoldL > 0);
    drawBar(94, 36, app.meterPeakR, app.meterRmsR, kColRight, L"RIGHT", app.clipHoldR > 0);

    BitBlt(hdc, r.left, r.top, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDC);
}

void onExportEqualizerApo(AppState& app) {
    std::wstring defaultDir = presets::isEqualizerApoInstalled() ? presets::defaultEqualizerApoConfigPath() : L"";
    wchar_t filePath[MAX_PATH] = L"splitamp_eq.txt";

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app.hWnd;
    ofn.lpstrFilter = L"Equalizer APO Config (*.txt)\0*.txt\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = filePath;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrInitialDir = defaultDir.empty() ? nullptr : defaultDir.c_str();
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    ofn.lpstrDefExt = L"txt";

    if (GetSaveFileNameW(&ofn)) {
        if (presets::exportEqualizerApoFile(filePath, app.params)) {
            std::wstring msg = L"Exported Equalizer APO config to:\n" + std::wstring(filePath) +
                L"\n\nTip: To use this system-wide on your USB speaker, add:\n"
                L"Include: splitamp_eq.txt\n"
                L"to Equalizer APO's config.txt (or save directly to config.txt).";
            MessageBoxW(app.hWnd, msg.c_str(), L"Equalizer APO Export Complete", MB_OK | MB_ICONINFORMATION);
        } else {
            MessageBoxW(app.hWnd, L"Failed to write file. Check permissions (Program Files may require Administrator).", L"Export Failed", MB_OK | MB_ICONERROR);
        }
    }
}

void handleStartStop(AppState& app) {
    if (app.engine.isRunning()) {
        app.engine.stop();
        SetWindowTextW(app.hBtnStart, L"▶ START ENGINE");
        SetWindowTextW(app.hLblStatus, L"Stopped");
        return;
    }

    int inIdx = static_cast<int>(SendMessageW(app.hCmbInput, CB_GETCURSEL, 0, 0));
    int outIdx = static_cast<int>(SendMessageW(app.hCmbOutput, CB_GETCURSEL, 0, 0));
    if (inIdx < 0 || inIdx >= static_cast<int>(app.inputDevices.size()) ||
        outIdx < 0 || outIdx >= static_cast<int>(app.outputDevices.size())) {
        MessageBoxW(app.hWnd, L"Please select both an Input source and an Output device.", L"Device Required", MB_OK | MB_ICONWARNING);
        return;
    }

    int sigIdx = static_cast<int>(SendMessageW(app.hCmbTest, CB_GETCURSEL, 0, 0));
    app.engine.setTestSignal(static_cast<audio::TestSignal>(std::max(0, sigIdx)));

    std::wstring err;
    if (!app.engine.start(app.inputDevices[inIdx], app.outputDevices[outIdx], err)) {
        MessageBoxW(app.hWnd, err.c_str(), L"Cannot Start Audio Engine", MB_OK | MB_ICONWARNING);
        return;
    }

    SetWindowTextW(app.hBtnStart, L"■ STOP ENGINE");
    SetWindowTextW(app.hLblStatus, L"Running");
}

void createUi(HWND hwnd, AppState& app) {
    app.hWnd = hwnd;
    setDarkTitleBar(hwnd);

    app.fontTitle = CreateFontW(22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    app.fontHeader = CreateFontW(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    app.fontUi = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    app.fontSmall = CreateFontW(12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    app.brushBg = CreateSolidBrush(kColBg);
    app.brushCard = CreateSolidBrush(kColCard);

    // Header
    makeLabel(hwnd, L"SplitAmp EQ", 24, 12, 200, 28, app.fontTitle);
    makeLabel(hwnd, L"Native C++ Amplifier  •  L/R Active Crossover (LR4)  •  10-Band Equalizer", 24, 40, 480, 18, app.fontSmall);

    app.hLblStatus = makeLabel(hwnd, L"Ready", 470, 22, 130, 22, app.fontSmall, SS_RIGHT);
    app.hChkBypass = makeCheck(hwnd, L"Bypass", ID_CHK_BYPASS, 608, 18, 66, 28, app.fontUi);
    app.hBtnStart = makeButton(hwnd, L"▶ START ENGINE", ID_BTN_START, 680, 16, 132, 32, app.fontHeader);
    makeButton(hwnd, L"Save All", ID_BTN_SAVE_INI, 820, 16, 86, 32, app.fontHeader);
    makeButton(hwnd, L"Export APO", ID_BTN_EXPORT_APO, 914, 16, 138, 32, app.fontUi);

    // Routing & Quick Presets Bar
    makeLabel(hwnd, L"Input:", 24, 72, 42, 20, app.fontSmall);
    app.hCmbInput = makeCombo(hwnd, ID_CMB_INPUT, 66, 68, 250, 220, app.fontSmall);

    makeLabel(hwnd, L"Output:", 326, 72, 48, 20, app.fontSmall);
    app.hCmbOutput = makeCombo(hwnd, ID_CMB_OUTPUT, 376, 68, 260, 220, app.fontSmall);

    makeButton(hwnd, L"↻", ID_BTN_REFRESH, 642, 68, 30, 24, app.fontUi);

    makeLabel(hwnd, L"Test Tone:", 686, 72, 62, 20, app.fontSmall);
    app.hCmbTest = makeCombo(hwnd, ID_CMB_TEST_SIGNAL, 750, 68, 178, 160, app.fontSmall);
    SendMessageW(app.hCmbTest, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Off (Use Live Input)"));
    SendMessageW(app.hCmbTest, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Bass + Treble Split"));
    SendMessageW(app.hCmbTest, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Pink Noise"));
    SendMessageW(app.hCmbTest, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Sine Sweep"));
    SendMessageW(app.hCmbTest, CB_SETCURSEL, 0, 0);

    // Preset row
    makeLabel(hwnd, L"Quick Presets:", 24, 102, 86, 20, app.fontSmall);
    makeButton(hwnd, L"L: Bass  /  R: Treble (Split)", ID_BTN_PRESET_SPLIT, 114, 98, 176, 26, app.fontSmall);
    makeButton(hwnd, L"L: Treble  /  R: Bass (Swap)", ID_BTN_PRESET_SWAP, 298, 98, 176, 26, app.fontSmall);
    makeButton(hwnd, L"Rich USB Stereo", ID_BTN_PRESET_RICH, 482, 98, 130, 26, app.fontSmall);
    makeButton(hwnd, L"Flat Neutral", ID_BTN_PRESET_FLAT, 620, 98, 100, 26, app.fontSmall);
    app.hChkAutoStart = makeCheck(hwnd, L"Start with Windows (background)", ID_CHK_AUTOSTART, 732, 100, 210, 22, app.fontSmall);
    Button_SetCheck(app.hChkAutoStart, presets::isRunOnStartupEnabled() ? BST_CHECKED : BST_UNCHECKED);
    app.hChkLiveApo = makeCheck(hwnd, L"Live APO Sync", ID_CHK_LIVE_APO, 948, 100, 108, 22, app.fontSmall);
    app.liveApoSync = presets::isEqualizerApoInstalled();
    Button_SetCheck(app.hChkLiveApo, app.liveApoSync ? BST_CHECKED : BST_UNCHECKED);

    // Helper for channel crossover card controls
    auto fillRouteCombo = [](HWND cb) {
        SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Stereo"));
        SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Mono Sum (L+R)"));
        SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Left Only"));
        SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Right Only"));
    };
    auto fillRoleCombo = [](HWND cb) {
        SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Full Range"));
        SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Bass (Low-Pass)"));
        SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Midrange (Band-Pass)"));
        SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Treble / Tweeter (High-Pass)"));
    };

    // LEFT CHANNEL CARD (x=20..528, y=326..482)
    makeLabel(hwnd, L"LEFT CHANNEL  (Dedicated Output)", 36, 336, 300, 20, app.fontHeader);
    app.hChkLMute = makeCheck(hwnd, L"Mute", ID_CHK_L_MUTE, 360, 334, 62, 22, app.fontSmall);
    app.hChkLPhase = makeCheck(hwnd, L"Invert Ø", ID_CHK_L_PHASE, 430, 334, 80, 22, app.fontSmall);

    makeLabel(hwnd, L"Source:", 36, 368, 52, 18, app.fontSmall);
    app.hCmbLRoute = makeCombo(hwnd, ID_CMB_L_ROUTE, 92, 364, 152, 140, app.fontSmall);
    fillRouteCombo(app.hCmbLRoute);

    makeLabel(hwnd, L"Role:", 258, 368, 36, 18, app.fontSmall);
    app.hCmbLRole = makeCombo(hwnd, ID_CMB_L_ROLE, 296, 364, 212, 140, app.fontSmall);
    fillRoleCombo(app.hCmbLRole);

    app.hLblLLow = makeLabel(hwnd, L"Cutoff/Low: 250 Hz", 36, 398, 160, 18, app.fontSmall);
    app.hSldLLow = makeSlider(hwnd, ID_SLD_L_LOW, 196, 394, 312, 24, 40, 6000);

    app.hLblLHigh = makeLabel(hwnd, L"Mid High: 2.50 kHz", 36, 426, 160, 18, app.fontSmall);
    app.hSldLHigh = makeSlider(hwnd, ID_SLD_L_HIGH, 196, 422, 312, 24, 200, 12000);

    app.hLblLGain = makeLabel(hwnd, L"Ch Gain: +2.0 dB", 36, 454, 160, 18, app.fontSmall);
    app.hSldLGain = makeSlider(hwnd, ID_SLD_L_GAIN, 196, 450, 312, 24, 0, 300); // -18 to +12 dB

    // RIGHT CHANNEL CARD (x=544..1054, y=326..482)
    makeLabel(hwnd, L"RIGHT CHANNEL  (Dedicated Output)", 560, 336, 300, 20, app.fontHeader);
    app.hChkRMute = makeCheck(hwnd, L"Mute", ID_CHK_R_MUTE, 884, 334, 62, 22, app.fontSmall);
    app.hChkRPhase = makeCheck(hwnd, L"Invert Ø", ID_CHK_R_PHASE, 954, 334, 80, 22, app.fontSmall);

    makeLabel(hwnd, L"Source:", 560, 368, 52, 18, app.fontSmall);
    app.hCmbRRoute = makeCombo(hwnd, ID_CMB_R_ROUTE, 616, 364, 152, 140, app.fontSmall);
    fillRouteCombo(app.hCmbRRoute);

    makeLabel(hwnd, L"Role:", 782, 368, 36, 18, app.fontSmall);
    app.hCmbRRole = makeCombo(hwnd, ID_CMB_R_ROLE, 820, 364, 214, 140, app.fontSmall);
    fillRoleCombo(app.hCmbRRole);

    app.hLblRLow = makeLabel(hwnd, L"Cutoff/Low: 250 Hz", 560, 398, 160, 18, app.fontSmall);
    app.hSldRLow = makeSlider(hwnd, ID_SLD_R_LOW, 720, 394, 314, 24, 40, 6000);

    app.hLblRHigh = makeLabel(hwnd, L"Mid High: 2.50 kHz", 560, 426, 160, 18, app.fontSmall);
    app.hSldRHigh = makeSlider(hwnd, ID_SLD_R_HIGH, 720, 422, 314, 24, 200, 12000);

    app.hLblRGain = makeLabel(hwnd, L"Ch Gain: +1.0 dB", 560, 454, 160, 18, app.fontSmall);
    app.hSldRGain = makeSlider(hwnd, ID_SLD_R_GAIN, 720, 450, 314, 24, 0, 300);

    // 10-BAND EQUALIZER CARD (x=20..736, y=494..708)
    makeLabel(hwnd, L"10-BAND EQUALIZER", 36, 504, 160, 20, app.fontHeader);
    app.hBtnEqLeft = makeButton(hwnd, L"[• LEFT EQ]", ID_BTN_EQ_LEFT, 210, 500, 106, 26, app.fontSmall);
    app.hBtnEqRight = makeButton(hwnd, L"RIGHT EQ", ID_BTN_EQ_RIGHT, 322, 500, 106, 26, app.fontSmall);
    app.hChkLinkEq = makeCheck(hwnd, L"Link L/R", ID_CHK_LINK_EQ, 444, 503, 86, 22, app.fontSmall);
    makeButton(hwnd, L"Reset EQ", ID_BTN_EQ_RESET, 636, 500, 82, 26, app.fontSmall);

    for (int i = 0; i < dsp::kNumEqBands; ++i) {
        int colX = 36 + i * 68;
        app.hLblEqVal[i] = makeLabel(hwnd, L"+0.0", colX - 2, 536, 58, 16, app.fontSmall, SS_CENTER);
        app.hSldEq[i] = makeSlider(hwnd, ID_SLD_EQ_BASE + i, colX + 12, 554, 30, 120, 0, 240, true);
        makeLabel(hwnd, dsp::kEqLabels[i], colX - 2, 678, 58, 16, app.fontSmall, SS_CENTER);
    }

    // MASTER AMPLIFIER & 3D SURROUND CARD (x=752..1054, y=494..708)
    makeLabel(hwnd, L"AMPLIFIER  &  3D SURROUND", 768, 502, 260, 20, app.fontHeader);

    app.hLblMaster = makeLabel(hwnd, L"Preamp / Amp: +3.0 dB", 768, 526, 260, 16, app.fontSmall);
    app.hSldMaster = makeSlider(hwnd, ID_SLD_MASTER_PREAMP, 766, 542, 268, 22, 0, 300); // -12 to +18 dB

    app.hLblBass = makeLabel(hwnd, L"Bass Boost (90 Hz): +8.0 dB", 768, 566, 260, 16, app.fontSmall);
    app.hSldBass = makeSlider(hwnd, ID_SLD_BASS_BOOST, 766, 582, 268, 22, 0, 180); // 0 to +18 dB subwoofer boost

    app.hChkSurround = makeCheck(hwnd, L"Enable 3D Surround Sound", ID_CHK_SURROUND, 768, 608, 200, 20, app.fontSmall);

    app.hLblSurroundWidth = makeLabel(hwnd, L"Stereo Width: 55%", 768, 632, 130, 16, app.fontSmall);
    app.hSldSurroundWidth = makeSlider(hwnd, ID_SLD_SURROUND_WIDTH, 896, 628, 138, 22, 0, 100);

    app.hLblSurroundDepth = makeLabel(hwnd, L"3D Room Depth: 35%", 768, 656, 130, 16, app.fontSmall);
    app.hSldSurroundDepth = makeSlider(hwnd, ID_SLD_SURROUND_DEPTH, 896, 652, 138, 22, 0, 100);

    app.hChkLimiter = makeCheck(hwnd, L"Soft Limiter (Anti-Clip)", ID_CHK_LIMITER, 768, 680, 152, 20, app.fontSmall);
    makeButton(hwnd, L"Save", ID_BTN_SAVE_INI, 924, 678, 52, 23, app.fontSmall);
    makeButton(hwnd, L"Load", ID_BTN_LOAD_INI, 982, 678, 52, 23, app.fontSmall);

    populateDevices(app);
    presets::SavedState loaded;
    loaded.dsp = app.params;
    loaded.liveApoSync = presets::isEqualizerApoInstalled();
    if (presets::loadStateFromIni(getExeDirIniPath(), loaded)) {
        app.params = loaded.dsp;
        app.liveApoSync = loaded.liveApoSync && presets::isEqualizerApoInstalled();
        applySavedDevices(app, loaded.inputDeviceId, loaded.outputDeviceId);
    }
    Button_SetCheck(app.hChkLiveApo, app.liveApoSync ? BST_CHECKED : BST_UNCHECKED);
    syncUiFromParams(app);
    if (app.liveApoSync) {
        writeLiveApoConfigNow(app);
    }
    initTrayIcon(app);

    if (app.startInBackground) {
        // Auto-start live engine only if a real saved input device (not Test Generator) was configured
        int inIdx = static_cast<int>(SendMessageW(app.hCmbInput, CB_GETCURSEL, 0, 0));
        int outIdx = static_cast<int>(SendMessageW(app.hCmbOutput, CB_GETCURSEL, 0, 0));
        if (inIdx > 0 && inIdx < static_cast<int>(app.inputDevices.size()) &&
            outIdx >= 0 && outIdx < static_cast<int>(app.outputDevices.size())) {
            std::wstring err;
            app.engine.setTestSignal(audio::TestSignal::Off);
            if (app.engine.start(app.inputDevices[inIdx], app.outputDevices[outIdx], err)) {
                SetWindowTextW(app.hBtnStart, L"■ STOP ENGINE");
                SetWindowTextW(app.hLblStatus, L"Running (Background)");
            }
        }
        hideToTray(app);
    } else {
        SetTimer(hwnd, kTimerIdMeters, 33, nullptr); // ~30 FPS meter update (paused automatically in tray)
    }
}

void onSliderMoved(AppState& app, HWND slider) {
    if (app.syncingUi) return;
    int id = GetDlgCtrlID(slider);
    int pos = static_cast<int>(SendMessageW(slider, TBM_GETPOS, 0, 0));

    if (id >= ID_SLD_EQ_BASE && id < ID_SLD_EQ_BASE + dsp::kNumEqBands) {
        int band = id - ID_SLD_EQ_BASE;
        double gainDb = 12.0 - (pos / 10.0);
        if (app.params.linkEq) {
            app.params.left.eqGainDb[band] = gainDb;
            app.params.right.eqGainDb[band] = gainDb;
        } else {
            auto& ch = (app.activeEqChannel == 0) ? app.params.left : app.params.right;
            ch.eqGainDb[band] = gainDb;
        }
        SetWindowTextW(app.hLblEqVal[band], formatDb(gainDb).c_str());
    } else if (id == ID_SLD_L_LOW) {
        double val = static_cast<double>(pos);
        if (app.params.left.role == dsp::ChannelRole::MidBandPass && val > app.params.left.crossoverHighHz - 20.0) {
            val = std::max(40.0, app.params.left.crossoverHighHz - 20.0);
            SendMessageW(slider, TBM_SETPOS, TRUE, static_cast<int>(val));
        }
        app.params.left.crossoverLowHz = val;
        SetWindowTextW(app.hLblLLow, (L"Cutoff/Low: " + formatHz(val)).c_str());
    } else if (id == ID_SLD_L_HIGH) {
        double val = static_cast<double>(pos);
        if (app.params.left.role == dsp::ChannelRole::MidBandPass && val < app.params.left.crossoverLowHz + 20.0) {
            val = std::min(12000.0, app.params.left.crossoverLowHz + 20.0);
            SendMessageW(slider, TBM_SETPOS, TRUE, static_cast<int>(val));
        }
        app.params.left.crossoverHighHz = val;
        SetWindowTextW(app.hLblLHigh, (L"Mid High: " + formatHz(val)).c_str());
    } else if (id == ID_SLD_L_GAIN) {
        app.params.left.gainDb = (pos / 10.0) - 18.0;
        SetWindowTextW(app.hLblLGain, (L"Ch Gain: " + formatDb(app.params.left.gainDb)).c_str());
    } else if (id == ID_SLD_R_LOW) {
        double val = static_cast<double>(pos);
        if (app.params.right.role == dsp::ChannelRole::MidBandPass && val > app.params.right.crossoverHighHz - 20.0) {
            val = std::max(40.0, app.params.right.crossoverHighHz - 20.0);
            SendMessageW(slider, TBM_SETPOS, TRUE, static_cast<int>(val));
        }
        app.params.right.crossoverLowHz = val;
        SetWindowTextW(app.hLblRLow, (L"Cutoff/Low: " + formatHz(val)).c_str());
    } else if (id == ID_SLD_R_HIGH) {
        double val = static_cast<double>(pos);
        if (app.params.right.role == dsp::ChannelRole::MidBandPass && val < app.params.right.crossoverLowHz + 20.0) {
            val = std::min(12000.0, app.params.right.crossoverLowHz + 20.0);
            SendMessageW(slider, TBM_SETPOS, TRUE, static_cast<int>(val));
        }
        app.params.right.crossoverHighHz = val;
        SetWindowTextW(app.hLblRHigh, (L"Mid High: " + formatHz(val)).c_str());
    } else if (id == ID_SLD_R_GAIN) {
        app.params.right.gainDb = (pos / 10.0) - 18.0;
        SetWindowTextW(app.hLblRGain, (L"Ch Gain: " + formatDb(app.params.right.gainDb)).c_str());
    } else if (id == ID_SLD_MASTER_PREAMP) {
        app.params.masterPreampDb = (pos / 10.0) - 12.0;
        SetWindowTextW(app.hLblMaster, (L"Preamp / Amp: " + formatDb(app.params.masterPreampDb)).c_str());
    } else if (id == ID_SLD_BASS_BOOST) {
        app.params.bassBoostDb = pos / 10.0;
        SetWindowTextW(app.hLblBass, (L"Bass Boost (90 Hz): " + formatDb(app.params.bassBoostDb)).c_str());
    } else if (id == ID_SLD_SURROUND_WIDTH) {
        app.params.surroundWidth = pos / 100.0;
        wchar_t sbuf[64]{};
        swprintf_s(sbuf, L"Stereo Width: %d%%", pos);
        SetWindowTextW(app.hLblSurroundWidth, sbuf);
    } else if (id == ID_SLD_SURROUND_DEPTH) {
        app.params.surroundDepth = pos / 100.0;
        wchar_t sbuf[64]{};
        swprintf_s(sbuf, L"3D Room Depth: %d%%", pos);
        SetWindowTextW(app.hLblSurroundDepth, sbuf);
    }

    app.dsp.setParams(app.params);
    InvalidateRect(app.hWnd, &app.graphRect, FALSE);
    UpdateWindow(app.hWnd); // Force instant visual response on every slider drag pixel
    scheduleLiveApoSync(app);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState& app = *g_app;

    switch (msg) {
        case WM_CREATE:
            createUi(hwnd, app);
            return 0;

        case WM_COMMAND: {
            if (app.syncingUi) return 0;
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);

            switch (id) {
                case ID_BTN_START:
                    handleStartStop(app);
                    return 0;
                case ID_CHK_BYPASS:
                    app.params.bypass = (Button_GetCheck(app.hChkBypass) == BST_CHECKED);
                    break;
                case ID_BTN_EXPORT_APO:
                    onExportEqualizerApo(app);
                    return 0;
                case ID_BTN_REFRESH:
                    populateDevices(app);
                    return 0;
                case ID_CMB_INPUT:
                    if (code == CBN_SELCHANGE) {
                        int inSel = static_cast<int>(SendMessageW(app.hCmbInput, CB_GETCURSEL, 0, 0));
                        if (inSel > 0) {
                            // Switching to a real input/loopback device: turn Test Tone off automatically
                            SendMessageW(app.hCmbTest, CB_SETCURSEL, 0, 0);
                            app.engine.setTestSignal(audio::TestSignal::Off);
                        }
                    }
                    return 0;
                case ID_CMB_TEST_SIGNAL:
                    if (code == CBN_SELCHANGE) {
                        int sel = static_cast<int>(SendMessageW(app.hCmbTest, CB_GETCURSEL, 0, 0));
                        app.engine.setTestSignal(static_cast<audio::TestSignal>(std::max(0, sel)));
                    }
                    return 0;
                case ID_BTN_PRESET_SPLIT:
                    app.params = dsp::DspParams::MakeSplitBassTreble();
                    syncUiFromParams(app);
                    return 0;
                case ID_BTN_PRESET_SWAP:
                    app.params = dsp::DspParams::MakeSwappedTrebleBass();
                    syncUiFromParams(app);
                    return 0;
                case ID_BTN_PRESET_RICH:
                    app.params = dsp::DspParams::MakeRichUsbStereo();
                    syncUiFromParams(app);
                    return 0;
                case ID_BTN_PRESET_FLAT:
                    app.params = dsp::DspParams::MakeFlat();
                    syncUiFromParams(app);
                    return 0;
                case ID_CMB_L_ROUTE:
                    if (code == CBN_SELCHANGE) app.params.left.route = static_cast<dsp::InputRoute>(SendMessageW(app.hCmbLRoute, CB_GETCURSEL, 0, 0));
                    break;
                case ID_CMB_L_ROLE:
                    if (code == CBN_SELCHANGE) {
                        app.params.left.role = static_cast<dsp::ChannelRole>(SendMessageW(app.hCmbLRole, CB_GETCURSEL, 0, 0));
                        updateControlEnableStates(app);
                    }
                    break;
                case ID_CHK_L_MUTE:
                    app.params.left.muted = (Button_GetCheck(app.hChkLMute) == BST_CHECKED);
                    break;
                case ID_CHK_L_PHASE:
                    app.params.left.invertPhase = (Button_GetCheck(app.hChkLPhase) == BST_CHECKED);
                    break;
                case ID_CMB_R_ROUTE:
                    if (code == CBN_SELCHANGE) app.params.right.route = static_cast<dsp::InputRoute>(SendMessageW(app.hCmbRRoute, CB_GETCURSEL, 0, 0));
                    break;
                case ID_CMB_R_ROLE:
                    if (code == CBN_SELCHANGE) {
                        app.params.right.role = static_cast<dsp::ChannelRole>(SendMessageW(app.hCmbRRole, CB_GETCURSEL, 0, 0));
                        updateControlEnableStates(app);
                    }
                    break;
                case ID_CHK_R_MUTE:
                    app.params.right.muted = (Button_GetCheck(app.hChkRMute) == BST_CHECKED);
                    break;
                case ID_CHK_R_PHASE:
                    app.params.right.invertPhase = (Button_GetCheck(app.hChkRPhase) == BST_CHECKED);
                    break;
                case ID_BTN_EQ_LEFT:
                    app.activeEqChannel = 0;
                    updateEqSlidersFromParams(app);
                    return 0;
                case ID_BTN_EQ_RIGHT:
                    app.activeEqChannel = 1;
                    updateEqSlidersFromParams(app);
                    return 0;
                case ID_CHK_LINK_EQ:
                    app.params.linkEq = (Button_GetCheck(app.hChkLinkEq) == BST_CHECKED);
                    if (app.params.linkEq) {
                        const auto& src = (app.activeEqChannel == 0) ? app.params.left : app.params.right;
                        app.params.left.eqGainDb = src.eqGainDb;
                        app.params.right.eqGainDb = src.eqGainDb;
                    }
                    break;
                case ID_BTN_EQ_RESET:
                    if (app.params.linkEq) {
                        app.params.left.eqGainDb.fill(0.0);
                        app.params.right.eqGainDb.fill(0.0);
                    } else {
                        ((app.activeEqChannel == 0) ? app.params.left : app.params.right).eqGainDb.fill(0.0);
                    }
                    updateEqSlidersFromParams(app);
                    break;
                case ID_CHK_LIMITER:
                    app.params.limiterEnabled = (Button_GetCheck(app.hChkLimiter) == BST_CHECKED);
                    break;
                case ID_CHK_SURROUND:
                    app.params.surroundEnabled = (Button_GetCheck(app.hChkSurround) == BST_CHECKED);
                    updateControlEnableStates(app);
                    break;
                case ID_CHK_AUTOSTART: {
                    bool en = (Button_GetCheck(app.hChkAutoStart) == BST_CHECKED);
                    if (!presets::setRunOnStartup(en, getExePath())) {
                        MessageBoxW(hwnd, L"Could not update Windows startup setting.", L"Startup Error", MB_OK | MB_ICONWARNING);
                        Button_SetCheck(app.hChkAutoStart, en ? BST_UNCHECKED : BST_CHECKED);
                    } else {
                        SetWindowTextW(app.hLblStatus, en ? L"Auto-start Enabled" : L"Auto-start Disabled");
                    }
                    return 0;
                }
                case ID_CHK_LIVE_APO:
                    app.liveApoSync = (Button_GetCheck(app.hChkLiveApo) == BST_CHECKED);
                    if (app.liveApoSync) {
                        writeLiveApoConfigNow(app);
                    } else {
                        SetWindowTextW(app.hLblStatus, L"Live APO Sync Off");
                    }
                    return 0;
                case ID_BTN_SAVE_INI: {
                    saveCurrentState(app);
                    bool autoStart = (Button_GetCheck(app.hChkAutoStart) == BST_CHECKED);
                    presets::setRunOnStartup(autoStart, getExePath());
                    if (app.liveApoSync) {
                        writeLiveApoConfigNow(app);
                    }
                    SetWindowTextW(app.hLblStatus, L"All Saved + Live!");
                    return 0;
                }
                case ID_BTN_LOAD_INI: {
                    presets::SavedState loaded;
                    loaded.dsp = app.params;
                    if (presets::loadStateFromIni(getExeDirIniPath(), loaded)) {
                        app.params = loaded.dsp;
                        applySavedDevices(app, loaded.inputDeviceId, loaded.outputDeviceId);
                        syncUiFromParams(app);
                        SetWindowTextW(app.hLblStatus, L"Loaded from Device");
                    }
                    return 0;
                }
                case ID_TRAY_OPEN:
                    restoreFromTray(app);
                    return 0;
                case ID_TRAY_START_STOP:
                    handleStartStop(app);
                    return 0;
                case ID_TRAY_BYPASS:
                    app.params.bypass = !app.params.bypass;
                    Button_SetCheck(app.hChkBypass, app.params.bypass ? BST_CHECKED : BST_UNCHECKED);
                    break;
                case ID_TRAY_EXIT:
                    app.reallyExit = true;
                    DestroyWindow(hwnd);
                    return 0;
            }
            app.dsp.setParams(app.params);
            InvalidateRect(hwnd, &app.graphRect, FALSE);
            UpdateWindow(hwnd);
            scheduleLiveApoSync(app);
            return 0;
        }

        case WM_TRAYICON:
            if (lParam == WM_LBUTTONDBLCLK || lParam == WM_LBUTTONUP) {
                restoreFromTray(app);
            } else if (lParam == WM_RBUTTONUP) {
                showTrayMenu(app);
            }
            return 0;

        case WM_CLOSE:
            if (!app.reallyExit) {
                hideToTray(app);
                return 0;
            }
            DestroyWindow(hwnd);
            return 0;

        case WM_HSCROLL:
        case WM_VSCROLL:
            if (lParam != 0) {
                onSliderMoved(app, reinterpret_cast<HWND>(lParam));
            }
            return 0;

        case WM_TIMER:
            if (wParam == kTimerIdApoSync) {
                KillTimer(hwnd, kTimerIdApoSync);
                writeLiveApoConfigNow(app);
                return 0;
            }
            if (wParam == kTimerIdMeters) {
                auto m = app.dsp.consumeMeters();
                app.meterPeakL = std::max(m.peakLeft, app.meterPeakL * 0.86f);
                app.meterPeakR = std::max(m.peakRight, app.meterPeakR * 0.86f);
                app.meterRmsL = m.rmsLeft;
                app.meterRmsR = m.rmsRight;
                if (m.clippedLeft) app.clipHoldL = 20;
                else if (app.clipHoldL > 0) --app.clipHoldL;
                if (m.clippedRight) app.clipHoldR = 20;
                else if (app.clipHoldR > 0) --app.clipHoldR;

                if (app.engine.isRunning()) {
                    SetWindowTextW(app.hLblStatus, app.engine.lastStatus().c_str());
                }
                InvalidateRect(hwnd, &app.meterRect, FALSE);
            }
            return 0;

        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND ctrl = reinterpret_cast<HWND>(lParam);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, kColText);
            RECT cr{};
            GetWindowRect(ctrl, &cr);
            MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&cr), 2);
            if (cr.top >= 326) {
                return reinterpret_cast<LRESULT>(app.brushCard);
            }
            return reinterpret_cast<LRESULT>(app.brushBg);
        }

        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND ctrl = reinterpret_cast<HWND>(lParam);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, kColText);
            RECT cr{};
            GetWindowRect(ctrl, &cr);
            MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&cr), 2);
            if (cr.top >= 326) {
                return reinterpret_cast<LRESULT>(app.brushCard);
            }
            return reinterpret_cast<LRESULT>(app.brushBg);
        }

        case WM_ERASEBKGND:
            return 1; // Double-buffered / full paint handles background cleanly

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);

            RECT client{};
            GetClientRect(hwnd, &client);
            FillRect(hdc, &client, app.brushBg);

            // Draw card frames
            drawRoundCard(hdc, { 20, 326, 528, 482 }, kColCard, kColLeft, 8);   // Left channel card
            drawRoundCard(hdc, { 544, 326, 1054, 482 }, kColCard, kColRight, 8); // Right channel card
            drawRoundCard(hdc, { 20, 494, 736, 708 }, kColCard, kColBorder, 8);  // 10-band EQ card
            drawRoundCard(hdc, { 752, 494, 1054, 708 }, kColCard, kColBorder, 8); // Master Amp & 3D Surround card

            drawFrequencyGraph(hdc, app);
            drawMeters(hdc, app);

            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DESTROY:
            KillTimer(hwnd, kTimerIdMeters);
            removeTrayIcon(app);
            saveCurrentState(app);
            app.engine.stop();
            if (app.fontTitle) DeleteObject(app.fontTitle);
            if (app.fontHeader) DeleteObject(app.fontHeader);
            if (app.fontUi) DeleteObject(app.fontUi);
            if (app.fontSmall) DeleteObject(app.fontSmall);
            if (app.brushBg) DeleteObject(app.brushBg);
            if (app.brushCard) DeleteObject(app.brushCard);
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR lpCmdLine, int nCmdShow) {
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    AppState app;
    g_app = &app;
    if (lpCmdLine && wcsstr(lpCmdLine, L"--background") != nullptr) {
        app.startInBackground = true;
    }

    const wchar_t* kClassName = L"SplitAmpEQMainWindow";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(kColBg);
    wc.lpszClassName = kClassName;
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);

    RECT wr{ 0, 0, 1074, 726 };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&wr, style, FALSE);

    HWND hwnd = CreateWindowExW(
        0,
        kClassName,
        L"SplitAmp EQ — L/R Channel Crossover & Amplifier",
        style,
        CW_USEDEFAULT, CW_USEDEFAULT,
        wr.right - wr.left, wr.bottom - wr.top,
        nullptr, nullptr, hInst, nullptr
    );

    if (!hwnd) return 1;

    if (!app.startInBackground) {
        ShowWindow(hwnd, nCmdShow);
        UpdateWindow(hwnd);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return static_cast<int>(msg.wParam);
}
