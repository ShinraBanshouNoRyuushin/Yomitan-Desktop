// SPDX-License-Identifier: GPL-3.0-or-later
#include "screen_capture.hpp"

#include <algorithm>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

namespace yomi::cap {

namespace {

bool has_non_black_content(const img::ImageBGRA& img_bgra) {
    if (img_bgra.width <= 0 || img_bgra.height <= 0 || img_bgra.pixels.empty()) return false;
    const size_t total_px = static_cast<size_t>(img_bgra.width) * static_cast<size_t>(img_bgra.height);
    const size_t step = std::max<size_t>(1, total_px / 512);
    size_t non_black = 0;
    for (size_t p = 0; p < total_px; p += step) {
        size_t idx = p * 4;
        if (img_bgra.pixels[idx] > 4 || img_bgra.pixels[idx + 1] > 4 || img_bgra.pixels[idx + 2] > 4) {
            if (++non_black >= 8) return true;
        }
    }
    return false;
}

bool try_capture_window_roi(HWND root, int x1, int y1, int cw, int ch, CaptureRegion& out) {
    if (!root || !IsWindow(root) || !IsWindowVisible(root) || IsIconic(root)) return false;
    RECT wr{};
    if (!GetWindowRect(root, &wr)) return false;
    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;
    if (ww <= 4 || wh <= 4 || static_cast<int64_t>(ww) * wh > 32000000LL) return false;

    // Intersect desired ROI with target window bounds
    int ix1 = std::max(x1, static_cast<int>(wr.left));
    int iy1 = std::max(y1, static_cast<int>(wr.top));
    int ix2 = std::min(x1 + cw, static_cast<int>(wr.right));
    int iy2 = std::min(y1 + ch, static_cast<int>(wr.bottom));
    int iw = ix2 - ix1;
    int ih = iy2 - iy1;
    if (iw <= 4 || ih <= 4) return false;

    HDC hScreen = GetDC(nullptr);
    if (!hScreen) return false;
    HDC hWinDC = CreateCompatibleDC(hScreen);
    if (!hWinDC) { ReleaseDC(nullptr, hScreen); return false; }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = ww;
    bmi.bmiHeader.biHeight = -wh; // Top-down BGRA
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(hScreen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp || !bits) {
        if (hBmp) DeleteObject(hBmp);
        DeleteDC(hWinDC);
        ReleaseDC(nullptr, hScreen);
        return false;
    }

    HGDIOBJ oldObj = SelectObject(hWinDC, hBmp);
    BOOL printed = PrintWindow(root, hWinDC, PW_RENDERFULLCONTENT);
    SelectObject(hWinDC, oldObj);

    bool ok = false;
    if (printed) {
        out.left = ix1;
        out.top = iy1;
        out.width = iw;
        out.height = ih;
        out.image.width = iw;
        out.image.height = ih;
        out.image.pixels.resize(static_cast<size_t>(iw) * static_cast<size_t>(ih) * 4);
        const uint8_t* src = static_cast<const uint8_t*>(bits);
        int src_ox = ix1 - static_cast<int>(wr.left);
        int src_oy = iy1 - static_cast<int>(wr.top);
        for (int row = 0; row < ih; ++row) {
            const uint8_t* srow = src + (static_cast<size_t>(src_oy + row) * static_cast<size_t>(ww) + static_cast<size_t>(src_ox)) * 4;
            uint8_t* drow = out.image.pixels.data() + static_cast<size_t>(row) * static_cast<size_t>(iw) * 4;
            std::memcpy(drow, srow, static_cast<size_t>(iw) * 4);
        }
        if (has_non_black_content(out.image)) {
            out.capture_source = "window";
            ok = true;
        } else {
            out = {};
        }
    }

    DeleteObject(hBmp);
    DeleteDC(hWinDC);
    ReleaseDC(nullptr, hScreen);
    return ok;
}

} // namespace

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
    out.capture_source = "screen";

    DeleteObject(hBmp);
    DeleteDC(hMem);
    ReleaseDC(nullptr, hScreen);
    return out;
}

CaptureRegion capture_cursor_roi(int cursor_x, int cursor_y, int roi_w, int roi_h) {
    return capture_screen_rect(cursor_x - roi_w / 2, cursor_y - roi_h / 2, roi_w, roi_h);
}

CaptureRegion capture_cursor_roi_smart(int cursor_x, int cursor_y, int roi_w, int roi_h, bool prefer_window) {
    if (prefer_window) {
        POINT pt{cursor_x, cursor_y};
        HWND hw = WindowFromPoint(pt);
        HWND root = hw ? GetAncestor(hw, GA_ROOT) : nullptr;
        DWORD pid = 0;
        if (root) GetWindowThreadProcessId(root, &pid);
        if (root && pid != GetCurrentProcessId()) {
            CaptureRegion win_cap;
            if (try_capture_window_roi(root, cursor_x - roi_w / 2, cursor_y - roi_h / 2, roi_w, roi_h, win_cap)) {
                return win_cap;
            }
        }
    }
    return capture_cursor_roi(cursor_x, cursor_y, roi_w, roi_h);
}

} // namespace yomi::cap

#else
namespace yomi::cap {
CaptureRegion capture_screen_rect(int, int, int, int) { return {}; }
CaptureRegion capture_cursor_roi(int, int, int, int) { return {}; }
CaptureRegion capture_cursor_roi_smart(int, int, int, int, bool) { return {}; }
} // namespace yomi::cap
#endif
