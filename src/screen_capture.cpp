// SPDX-License-Identifier: GPL-3.0-or-later
#include "screen_capture.hpp"

#include <algorithm>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace yomi::cap {

CaptureRegion capture_screen_rect(int left, int top, int width, int height) {
    CaptureRegion out{};
    if (width <= 2 || height <= 2) return out;

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    int x1 = std::clamp(left, vx, vx + vw - 1);
    int y1 = std::clamp(top, vy, vy + vh - 1);
    int x2 = std::clamp(left + width, vx + 1, vx + vw);
    int y2 = std::clamp(top + height, vy + 1, vy + vh);
    int cw = x2 - x1;
    int ch = y2 - y1;
    if (cw <= 2 || ch <= 2) return out;

    HDC hScreen = GetDC(nullptr);
    if (!hScreen) return out;
    HDC hMem = CreateCompatibleDC(hScreen);
    if (!hMem) { ReleaseDC(nullptr, hScreen); return out; }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = cw;
    bmi.bmiHeader.biHeight = -ch; // Top-down BGRA
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(hScreen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp || !bits) {
        if (hBmp) DeleteObject(hBmp);
        DeleteDC(hMem);
        ReleaseDC(nullptr, hScreen);
        return out;
    }

    HGDIOBJ oldObj = SelectObject(hMem, hBmp);
    BitBlt(hMem, 0, 0, cw, ch, hScreen, x1, y1, SRCCOPY | CAPTUREBLT);
    SelectObject(hMem, oldObj);

    out.left = x1;
    out.top = y1;
    out.width = cw;
    out.height = ch;
    out.image.width = cw;
    out.image.height = ch;
    out.image.pixels.resize(static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4);
    std::memcpy(out.image.pixels.data(), bits, out.image.pixels.size());

    DeleteObject(hBmp);
    DeleteDC(hMem);
    ReleaseDC(nullptr, hScreen);
    return out;
}

CaptureRegion capture_cursor_roi(int cursor_x, int cursor_y, int roi_w, int roi_h) {
    return capture_screen_rect(cursor_x - roi_w / 2, cursor_y - roi_h / 2, roi_w, roi_h);
}

} // namespace yomi::cap

#else
namespace yomi::cap {
CaptureRegion capture_screen_rect(int, int, int, int) { return {}; }
CaptureRegion capture_cursor_roi(int, int, int, int) { return {}; }
} // namespace yomi::cap
#endif
