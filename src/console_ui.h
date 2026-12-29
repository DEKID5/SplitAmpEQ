#pragma once

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace console {

using namespace Gdiplus;

inline Color Col(BYTE a, BYTE r, BYTE g, BYTE b) { return Color(a, r, g, b); }

// Draw brushed metallic panel with subtle horizontal micro-lines
inline void drawBrushedRect(Graphics& g, float x, float y, float w, float h, float radius,
                            Color topCol, Color botCol, Color borderCol) {
    GraphicsPath path;
    float d = radius * 2.0f;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();

    LinearGradientBrush lgb(PointF(x, y), PointF(x, y + h), topCol, botCol);
    g.FillPath(&lgb, &path);

    Pen borderPen(borderCol, 1.0f);
    g.DrawPath(&borderPen, &path);
}

inline void drawScrew(Graphics& g, float cx, float cy, float r = 5.5f) {
    SolidBrush shadow(Col(180, 6, 8, 12));
    g.FillEllipse(&shadow, cx - r - 1, cy - r, (r + 1) * 2, (r + 1) * 2);

    LinearGradientBrush metal(PointF(cx - r, cy - r), PointF(cx + r, cy + r),
                              Col(255, 86, 94, 108), Col(255, 28, 32, 38));
    g.FillEllipse(&metal, cx - r, cy - r, r * 2, r * 2);

    Pen rim(Col(255, 16, 18, 22), 1.0f);
    g.DrawEllipse(&rim, cx - r, cy - r, r * 2, r * 2);

    Pen slot(Col(255, 14, 16, 20), 1.6f);
    g.DrawLine(&slot, cx - r * 0.55f, cy, cx + r * 0.55f, cy);
    g.DrawLine(&slot, cx, cy - r * 0.55f, cx, cy + r * 0.55f);
}

// Draw a realistic Yamaha MG20XU rotary knob with radial ticks and colored cap
inline void drawRotaryKnob(
    Graphics& g,
    float cx,
    float cy,
    float radius,
    double normVal, // 0.0 .. 1.0
    Color capColor,
    const wchar_t* label,
    const wchar_t* subLabel,
    const wchar_t* minLbl,
    const wchar_t* maxLbl,
    Font& fontLbl,
    Font& fontTiny,
    bool labelOnRight = true
) {
    normVal = std::clamp(normVal, 0.0, 1.0);
    constexpr double kPi = 3.14159265358979323846;
    // Sweep from -225 deg (bottom-left) to +45 deg (bottom-right) -> 270 deg span
    const double startDeg = 135.0;
    const double sweepDeg = 270.0;
    const double angleDeg = startDeg + normVal * sweepDeg;
    const double angleRad = angleDeg * kPi / 180.0;

    // Radial tick marks around the knob
    Pen tickPen(Col(185, 168, 180, 198), 1.0f);
    Pen majorPen(Col(230, 214, 224, 238), 1.3f);
    for (int i = 0; i <= 10; ++i) {
        double a = (startDeg + (i / 10.0) * sweepDeg) * kPi / 180.0;
        float r0 = radius + 3.0f;
        float r1 = radius + ((i == 0 || i == 5 || i == 10) ? 7.5f : 5.5f);
        g.DrawLine((i == 0 || i == 5 || i == 10) ? &majorPen : &tickPen,
                   cx + static_cast<float>(std::cos(a)) * r0,
                   cy + static_cast<float>(std::sin(a)) * r0,
                   cx + static_cast<float>(std::cos(a)) * r1,
                   cy + static_cast<float>(std::sin(a)) * r1);
    }

    // Outer skirt shadow
    SolidBrush sh(Col(165, 4, 6, 10));
    g.FillEllipse(&sh, cx - radius - 1.5f, cy - radius + 2.0f, (radius + 1.5f) * 2, (radius + 1.5f) * 2);

    // Outer fluted dark skirt
    LinearGradientBrush skirt(PointF(cx, cy - radius), PointF(cx, cy + radius),
                              Col(255, 52, 58, 68), Col(255, 18, 20, 24));
    g.FillEllipse(&skirt, cx - radius, cy - radius, radius * 2, radius * 2);
    Pen skirtRim(Col(255, 12, 14, 18), 1.2f);
    g.DrawEllipse(&skirtRim, cx - radius, cy - radius, radius * 2, radius * 2);

    // Colored top cap (Yamaha style: white, yellow, green, blue, red, or matte dark)
    float cr = radius * 0.68f;
    Color capDark = Color(255,
        static_cast<BYTE>(capColor.GetR() * 0.55f),
        static_cast<BYTE>(capColor.GetG() * 0.55f),
        static_cast<BYTE>(capColor.GetB() * 0.55f));
    LinearGradientBrush capBr(PointF(cx - cr, cy - cr), PointF(cx + cr, cy + cr), capColor, capDark);
    g.FillEllipse(&capBr, cx - cr, cy - cr, cr * 2, cr * 2);

    Pen capRim(Col(180, 255, 255, 255), 0.7f);
    g.DrawEllipse(&capRim, cx - cr, cy - cr, cr * 2, cr * 2);

    // White/black high-contrast pointer line
    bool lightCap = (capColor.GetR() * 0.3 + capColor.GetG() * 0.59 + capColor.GetB() * 0.11) > 155.0;
    Pen ptrPen(lightCap ? Col(255, 18, 22, 28) : Col(255, 245, 248, 252), 2.1f);
    ptrPen.SetStartCap(LineCapRound);
    ptrPen.SetEndCap(LineCapRound);
    g.DrawLine(&ptrPen,
               cx + static_cast<float>(std::cos(angleRad)) * (cr * 0.2f),
               cy + static_cast<float>(std::sin(angleRad)) * (cr * 0.2f),
               cx + static_cast<float>(std::cos(angleRad)) * (radius * 0.88f),
               cy + static_cast<float>(std::sin(angleRad)) * (radius * 0.88f));

    // Min / Max tiny markings below knob
    SolidBrush lblBr(Col(255, 232, 238, 246));
    SolidBrush subBr(Col(255, 160, 174, 194));
    StringFormat sfL, sfC;
    sfL.SetAlignment(StringAlignmentNear);
    sfL.SetLineAlignment(StringAlignmentCenter);
    sfC.SetAlignment(StringAlignmentCenter);
    sfC.SetLineAlignment(StringAlignmentCenter);

    if (minLbl && minLbl[0]) {
        RectF mr(cx - radius - 10, cy + radius - 1, 26, 12);
        g.DrawString(minLbl, -1, &fontTiny, mr, &sfC, &subBr);
    }
    if (maxLbl && maxLbl[0]) {
        RectF xr(cx + radius - 16, cy + radius - 1, 28, 12);
        g.DrawString(maxLbl, -1, &fontTiny, xr, &sfC, &subBr);
    }

    if (labelOnRight) {
        if (subLabel && subLabel[0]) {
            RectF lr(cx + radius + 12, cy - 13, 86, 14);
            g.DrawString(label, -1, &fontLbl, lr, &sfL, &lblBr);
            RectF sr(cx + radius + 12, cy + 1, 86, 13);
            g.DrawString(subLabel, -1, &fontTiny, sr, &sfL, &subBr);
        } else {
            RectF lr(cx + radius + 12, cy - 9, 86, 18);
            g.DrawString(label, -1, &fontLbl, lr, &sfL, &lblBr);
        }
    } else {
        RectF lr(cx - 48, cy + radius + 8, 96, 16);
        g.DrawString(label, -1, &fontLbl, lr, &sfC, &lblBr);
    }
}

// Draw a realistic brushed silver or bright red fluted hardware fader
inline void drawHardwareFader(
    Graphics& g,
    float cx,
    float top,
    float height,
    double normVal, // 0.0 (bottom) .. 1.0 (top)
    bool isMasterRed,
    bool drawScale,
    Font& fontTiny
) {
    normVal = std::clamp(normVal, 0.0, 1.0);
    float bot = top + height;

    // Horizontal scale ticks
    Pen tickPen(Col(180, 142, 154, 174), 1.0f);
    Pen zeroPen(Col(240, 224, 232, 244), 1.4f);
    int steps = 10;
    for (int i = 0; i <= steps; ++i) {
        float y = top + (height * i) / steps;
        bool major = (i == 0 || i == 2 || i == 5 || i == 8 || i == 10);
        float len = major ? 13.0f : 8.0f;
        g.DrawLine(i == 5 ? &zeroPen : &tickPen, cx - 6 - len, y, cx - 6, y);
        g.DrawLine(i == 5 ? &zeroPen : &tickPen, cx + 6, y, cx + 6 + len, y);
    }

    if (drawScale) {
        SolidBrush sBr(Col(220, 168, 180, 198));
        StringFormat sf;
        sf.SetAlignment(StringAlignmentNear);
        sf.SetLineAlignment(StringAlignmentCenter);
        const wchar_t* marks[] = { L"+10", L"0", L"-10", L"-20", L"-40", L"-60" };
        const float pos[] = { 0.0f, 0.25f, 0.45f, 0.62f, 0.80f, 0.96f };
        for (int i = 0; i < 6; ++i) {
            RectF tr(cx + 21, top + height * pos[i] - 7, 32, 14);
            g.DrawString(marks[i], -1, &fontTiny, tr, &sf, &sBr);
        }
    }

    // Recessed vertical track slot
    SolidBrush slotBr(Col(255, 8, 10, 14));
    g.FillRectangle(&slotBr, cx - 2.5f, top - 2, 5.0f, height + 4);
    Pen slotRim(Col(160, 62, 72, 88), 1.0f);
    g.DrawRectangle(&slotRim, cx - 2.5f, top - 2, 5.0f, height + 4);

    // Fluted hardware slider cap
    float capW = isMasterRed ? 28.0f : 24.0f;
    float capH = isMasterRed ? 38.0f : 32.0f;
    float capY = bot - static_cast<float>(normVal) * height - capH * 0.5f;
    float capX = cx - capW * 0.5f;

    SolidBrush sh(Col(170, 4, 5, 8));
    g.FillRectangle(&sh, capX - 1, capY + 3, capW + 2, capH);

    Color topC = isMasterRed ? Col(255, 224, 58, 52) : Col(255, 212, 218, 228);
    Color midC = isMasterRed ? Col(255, 168, 30, 26) : Col(255, 146, 154, 166);
    LinearGradientBrush capBr(PointF(capX, capY), PointF(capX, capY + capH), topC, midC);
    g.FillRectangle(&capBr, capX, capY, capW, capH);

    Pen capEdge(isMasterRed ? Col(255, 255, 130, 120) : Col(255, 240, 244, 250), 0.9f);
    g.DrawRectangle(&capEdge, capX, capY, capW, capH);

    // Horizontal fluted grip ridges
    Pen ridgeDark(Col(120, 18, 20, 24), 1.0f);
    for (int r = 1; r <= 3; ++r) {
        float ry = capY + (capH * r) / 4.0f;
        g.DrawLine(&ridgeDark, capX + 2, ry, capX + capW - 2, ry);
    }

    // Center indicator line
    Pen centerLine(isMasterRed ? Col(255, 255, 255, 255) : Col(255, 20, 24, 30), 1.8f);
    g.DrawLine(&centerLine, capX + 2, capY + capH * 0.5f, capX + capW - 2, capY + capH * 0.5f);
}

// Illuminated amber hardware ON button
inline void drawAmberOnButton(Graphics& g, float x, float y, float w, float h, bool isOn, Font& fontLbl) {
    if (isOn) {
        // Warm outer glow
        SolidBrush glow(Col(75, 255, 178, 52));
        g.FillRectangle(&glow, x - 3, y - 3, w + 6, h + 6);
        LinearGradientBrush br(PointF(x, y), PointF(x, y + h),
                               Col(255, 255, 224, 146), Col(255, 242, 162, 54));
        g.FillRectangle(&br, x, y, w, h);
        Pen rim(Col(255, 255, 240, 190), 1.1f);
        g.DrawRectangle(&rim, x, y, w, h);
    } else {
        LinearGradientBrush br(PointF(x, y), PointF(x, y + h),
                               Col(255, 62, 54, 44), Col(255, 36, 32, 26));
        g.FillRectangle(&br, x, y, w, h);
        Pen rim(Col(255, 92, 82, 68), 1.0f);
        g.DrawRectangle(&rim, x, y, w, h);
    }

    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    SolidBrush tb(isOn ? Col(255, 34, 24, 12) : Col(255, 146, 138, 128));
    RectF tr(x, y, w, h);
    g.DrawString(L"ON", -1, &fontLbl, tr, &sf, &tb);
}

// Vector orange 7-segment live crossover readout
inline void draw7SegHz(Graphics& g, float x, float y, float w, float h, int hzValue, Font& fontHz) {
    drawBrushedRect(g, x, y, w, h, 6, Col(255, 12, 14, 18), Col(255, 6, 8, 12), Col(255, 58, 72, 94));

    static constexpr int kDigits[10] = {
        0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F
    };
    int val = std::clamp(hzValue, 0, 9999);
    int d[4] = { (val / 1000) % 10, (val / 100) % 10, (val / 10) % 10, val % 10 };
    bool leading = true;

    Color onCol = Col(255, 255, 152, 34);
    Color offCol = Col(255, 38, 24, 14);
    float sx = x + 16.0f;
    float dy = y + 9.0f;
    float dh = h - 18.0f;
    float dw = 22.0f;
    float t = 4.0f;

    for (int i = 0; i < 4; ++i) {
        int mask = (i < 3 && d[i] == 0 && leading) ? 0x00 : kDigits[d[i]];
        if (mask != 0) leading = false;
        float dx = sx + i * 28.0f;
        float hm = dh * 0.5f;

        auto seg = [&](bool on, float rx, float ry, float rw, float rh) {
            SolidBrush br(on ? onCol : offCol);
            g.FillRectangle(&br, rx, ry, rw, rh);
        };
        seg((mask & 1) != 0,  dx + t, dy,            dw - 2 * t, t);           // a
        seg((mask & 2) != 0,  dx + dw - t, dy + t,   t, hm - t * 1.2f);        // b
        seg((mask & 4) != 0,  dx + dw - t, dy + hm + t * 0.2f, t, hm - t * 1.2f); // c
        seg((mask & 8) != 0,  dx + t, dy + dh - t,   dw - 2 * t, t);           // d
        seg((mask & 16) != 0, dx, dy + hm + t * 0.2f, t, hm - t * 1.2f);       // e
        seg((mask & 32) != 0, dx, dy + t,            t, hm - t * 1.2f);        // f
        seg((mask & 64) != 0, dx + t, dy + hm - t * 0.5f, dw - 2 * t, t);      // g
    }

    SolidBrush hzBr(onCol);
    StringFormat sf;
    sf.SetAlignment(StringAlignmentFar);
    sf.SetLineAlignment(StringAlignmentFar);
    RectF hr(x + w - 42, y + h - 24, 34, 18);
    g.DrawString(L"Hz", -1, &fontHz, hr, &sf, &hzBr);
}

} // namespace console
