#pragma once

#include "resource.h"
#include <windows.h>

namespace ui {

inline HBITMAP g_splashBmp = nullptr;
inline int g_splashProgress = 0;

inline LRESULT CALLBACK SplashWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT r{};
            GetClientRect(hwnd, &r);
            int w = r.right - r.left;
            int h = r.bottom - r.top;

            HDC memDC = CreateCompatibleDC(hdc);
            HBITMAP buf = CreateCompatibleBitmap(hdc, w, h);
            HGDIOBJ oldBuf = SelectObject(memDC, buf);

            if (g_splashBmp) {
                HDC bmpDC = CreateCompatibleDC(hdc);
                HGDIOBJ oldBmp = SelectObject(bmpDC, g_splashBmp);
                BitBlt(memDC, 0, 0, w, h, bmpDC, 0, 0, SRCCOPY);
                SelectObject(bmpDC, oldBmp);
                DeleteDC(bmpDC);
            } else {
                HBRUSH br = CreateSolidBrush(RGB(16, 20, 28));
                FillRect(memDC, &r, br);
                DeleteObject(br);
            }

            // Crisp cyan animated loading bar near bottom of splash screen
            int barX = 96, barY = 278, barW = 280, barH = 5;
            RECT track{ barX, barY, barX + barW, barY + barH };
            HBRUSH tBr = CreateSolidBrush(RGB(26, 36, 52));
            FillRect(memDC, &track, tBr);
            DeleteObject(tBr);

            int fillW = (barW * g_splashProgress) / 100;
            if (fillW > 0) {
                RECT fill{ barX, barY, barX + fillW, barY + barH };
                HBRUSH fBr = CreateSolidBrush(RGB(56, 217, 255));
                FillRect(memDC, &fill, fBr);
                DeleteObject(fBr);
            }

            // Subtle hairline border
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(60, 88, 128));
            HGDIOBJ oldPen = SelectObject(memDC, pen);
            HGDIOBJ oldBr = SelectObject(memDC, GetStockObject(NULL_BRUSH));
            Rectangle(memDC, 0, 0, w, h);
            SelectObject(memDC, oldBr);
            SelectObject(memDC, oldPen);
            DeleteObject(pen);

            BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
            SelectObject(memDC, oldBuf);
            DeleteObject(buf);
            DeleteDC(memDC);

            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

inline void showSplashAndAnimate(HINSTANCE hInst, int durationMs = 1050) {
    const wchar_t* cls = L"SplitAmpEQSplash";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SplashWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = cls;
    RegisterClassExW(&wc);

    constexpr int W = 640, H = 360;
    int sx = (GetSystemMetrics(SM_CXSCREEN) - W) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - H) / 2;

    g_splashBmp = LoadBitmapW(hInst, MAKEINTRESOURCEW(IDB_SPLASH));
    g_splashProgress = 8;

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        cls,
        L"SplitAmp EQ Loading",
        WS_POPUP,
        sx, sy, W, H,
        nullptr, nullptr, hInst, nullptr
    );
    if (!hwnd) return;

    // Rounded corners matching Windows 11 console style
    HRGN rgn = CreateRoundRectRgn(0, 0, W + 1, H + 1, 18, 18);
    SetWindowRgn(hwnd, rgn, TRUE);

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    int steps = 20;
    int stepDelay = durationMs / steps;
    for (int i = 1; i <= steps; ++i) {
        g_splashProgress = 8 + (92 * i) / steps;
        InvalidateRect(hwnd, nullptr, FALSE);
        UpdateWindow(hwnd);

        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(stepDelay);
    }

    DestroyWindow(hwnd);
    if (g_splashBmp) {
        DeleteObject(g_splashBmp);
        g_splashBmp = nullptr;
    }
}

} // namespace ui
