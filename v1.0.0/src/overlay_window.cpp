// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef _WIN32
#include "overlay_window.hpp"
#include <algorithm>
#include <cmath>

namespace yomi::ui {

namespace {
constexpr COLORREF kColorKey = RGB(255, 0, 255);
constexpr uint32_t kColorKeyBgra = 0x00FF00FFu;
constexpr const wchar_t* kOverlayClass = L"YomiTanDesktopOverlayClass";
constexpr float kPi = 3.14159265358979323846f;
constexpr COLORREF kBoxRed = RGB(239, 68, 68);
constexpr COLORREF kTickGreen = RGB(22, 163, 74);
constexpr COLORREF kTickGreenBorder = RGB(21, 128, 61);
} // namespace

HighlightOverlay::~HighlightOverlay() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

bool HighlightOverlay::create(HINSTANCE hInst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &HighlightOverlay::wnd_proc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kOverlayClass;
    wc.hbrBackground = CreateSolidBrush(kColorKey);
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kOverlayClass, L"", WS_POPUP,
        0, 0, 10, 10, nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;

    SetLayeredWindowAttributes(hwnd_, kColorKey, 0, LWA_COLORKEY);
    ShowWindow(hwnd_, SW_HIDE);
    return true;
}

void HighlightOverlay::set_click_through(bool click_through) {
    if (!hwnd_) return;
    LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    if (click_through) {
        ex |= (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    } else {
        ex &= ~(static_cast<LONG_PTR>(WS_EX_TRANSPARENT) | static_cast<LONG_PTR>(WS_EX_NOACTIVATE));
    }
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
}

void HighlightOverlay::show_glyph_outline(int left, int top, int width, int height,
                                          const std::vector<uint8_t>& mask,
                                          COLORREF color) {
    if (!hwnd_) return;
    if (mode_ == Mode::InteractiveManualBox) return;
    if (width <= 0 || height <= 0 || mask.size() != static_cast<size_t>(width) * static_cast<size_t>(height)) {
        hide();
        return;
    }
    set_click_through(true);
    mode_ = Mode::GlyphOutline;
    border_color_ = color;
    mask_w_ = width;
    mask_h_ = height;

    const uint32_t outline_pixel =
        (static_cast<uint32_t>(GetRValue(color)) << 16) |
        (static_cast<uint32_t>(GetGValue(color)) << 8) |
        static_cast<uint32_t>(GetBValue(color));

    mask_dib_.resize(mask.size());
    for (size_t i = 0; i < mask.size(); ++i) {
        mask_dib_[i] = mask[i] ? outline_pixel : kColorKeyBgra;
    }

    SetWindowPos(hwnd_, HWND_TOPMOST, left, top, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, FALSE);
    UpdateWindow(hwnd_);
}

void HighlightOverlay::start_interactive_manual_box(float cx, float cy, float width, float height,
                                                    ManualScanCallback on_scan,
                                                    ManualCancelCallback on_cancel) {
    if (!hwnd_) return;
    POINT pt{static_cast<LONG>(cx), static_cast<LONG>(cy)};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    mon_left_ = mi.rcMonitor.left;
    mon_top_ = mi.rcMonitor.top;
    int mon_w = mi.rcMonitor.right - mi.rcMonitor.left;
    int mon_h = mi.rcMonitor.bottom - mi.rcMonitor.top;

    m_cx_ = cx - static_cast<float>(mon_left_);
    m_cy_ = cy - static_cast<float>(mon_top_);
    m_w_ = std::max(60.0f, width);
    m_h_ = std::max(60.0f, height);
    m_angle_deg_ = 0.0f;
    drag_op_ = DragOp::None;
    on_scan_ = std::move(on_scan);
    on_cancel_ = std::move(on_cancel);
    mode_ = Mode::InteractiveManualBox;

    set_click_through(false);
    SetWindowPos(hwnd_, HWND_TOPMOST, mon_left_, mon_top_, mon_w, mon_h, SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
    InvalidateRect(hwnd_, nullptr, TRUE);
    UpdateWindow(hwnd_);
}

void HighlightOverlay::hide() {
    mode_ = Mode::Hidden;
    drag_op_ = DragOp::None;
    set_click_through(true);
    if (hwnd_) {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void HighlightOverlay::compute_manual_geometry(
    POINT out_corners[4],
    POINT out_mids[4],
    POINT& out_rot_knob,
    POINT& out_tick_base,
    POINT& out_tick_center) const {
    float hw = m_w_ * 0.5f;
    float hh = m_h_ * 0.5f;
    float rad = m_angle_deg_ * kPi / 180.0f;
    float cs = std::cos(rad);
    float sn = std::sin(rad);

    auto to_world = [&](float lx, float ly) -> POINT {
        return {
            static_cast<LONG>(std::round(m_cx_ + lx * cs - ly * sn)),
            static_cast<LONG>(std::round(m_cy_ + lx * sn + ly * cs))
        };
    };

    // 4 Corners: 0=TL, 1=TR, 2=BR, 3=BL
    out_corners[0] = to_world(-hw, -hh);
    out_corners[1] = to_world(+hw, -hh);
    out_corners[2] = to_world(+hw, +hh);
    out_corners[3] = to_world(-hw, +hh);

    // 4 Edge Midpoints: 0=Top, 1=Right, 2=Bottom, 3=Left
    out_mids[0] = to_world(0.0f, -hh);
    out_mids[1] = to_world(+hw, 0.0f);
    out_mids[2] = to_world(0.0f, +hh);
    out_mids[3] = to_world(-hw, 0.0f);

    // Left-center Rotate icon: extends -28px left from Left midpoint along box's -X axis (180° opposite Tick!)
    out_rot_knob = to_world(-hw - 28.0f, 0.0f);

    // Right-center Tick icon: extends +28px right from Right midpoint along box's +X axis (180° opposite Rotate!)
    out_tick_base = to_world(+hw, 0.0f);
    out_tick_center = to_world(+hw + 28.0f, 0.0f);
}

HighlightOverlay::DragOp HighlightOverlay::hit_test_manual(int x, int y, bool& hit_tick) const {
    hit_tick = false;
    POINT c[4]{}, m[4]{}, rk{}, tb{}, tc{};
    compute_manual_geometry(c, m, rk, tb, tc);

    auto near_pt = [&](const POINT& q, int r) {
        return (x - q.x) * (x - q.x) + (y - q.y) * (y - q.y) <= r * r;
    };

    if (near_pt(tc, 14)) { hit_tick = true; return DragOp::None; }
    if (near_pt(rk, 14)) return DragOp::Rotate;

    // Corners
    if (near_pt(c[0], 11)) return DragOp::ResizeTL;
    if (near_pt(c[1], 11)) return DragOp::ResizeTR;
    if (near_pt(c[2], 11)) return DragOp::ResizeBR;
    if (near_pt(c[3], 11)) return DragOp::ResizeBL;

    // Edge midpoints
    if (near_pt(m[0], 11)) return DragOp::ResizeT;
    if (near_pt(m[1], 11)) return DragOp::ResizeR;
    if (near_pt(m[2], 11)) return DragOp::ResizeB;
    if (near_pt(m[3], 11)) return DragOp::ResizeL;

    // Inside rotated box -> Move
    float dx = static_cast<float>(x) - m_cx_;
    float dy = static_cast<float>(y) - m_cy_;
    float rad = -m_angle_deg_ * kPi / 180.0f;
    float lx = dx * std::cos(rad) - dy * std::sin(rad);
    float ly = dx * std::sin(rad) + dy * std::cos(rad);
    if (std::abs(lx) <= m_w_ * 0.5f + 8.0f && std::abs(ly) <= m_h_ * 0.5f + 8.0f) {
        return DragOp::Move;
    }
    return DragOp::None;
}

LRESULT CALLBACK HighlightOverlay::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<HighlightOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    if (self->mode_ == Mode::InteractiveManualBox) {
        switch (msg) {
            case WM_RBUTTONDOWN: {
                auto cb = self->on_cancel_;
                self->hide();
                if (cb) cb();
                return 0;
            }

            case WM_KEYDOWN:
                if (wp == VK_ESCAPE) {
                    auto cb = self->on_cancel_;
                    self->hide();
                    if (cb) cb();
                    return 0;
                } else if (wp == VK_RETURN) {
                    float scx = self->m_cx_ + static_cast<float>(self->mon_left_);
                    float scy = self->m_cy_ + static_cast<float>(self->mon_top_);
                    float sw = self->m_w_, sh = self->m_h_, sang = self->m_angle_deg_;
                    auto cb = self->on_scan_;
                    self->hide();
                    if (cb) cb(scx, scy, sw, sh, sang);
                    return 0;
                } else if (wp == 'Q' || wp == 'E') {
                    self->m_angle_deg_ += (wp == 'E') ? 3.0f : -3.0f;
                    if (self->m_angle_deg_ > 180.0f) self->m_angle_deg_ -= 360.0f;
                    if (self->m_angle_deg_ < -180.0f) self->m_angle_deg_ += 360.0f;
                    InvalidateRect(hwnd, nullptr, TRUE);
                    return 0;
                }
                break;

            case WM_MOUSEWHEEL: {
                short delta = GET_WHEEL_DELTA_WPARAM(wp);
                self->m_angle_deg_ += (delta > 0) ? 3.0f : -3.0f;
                if (self->m_angle_deg_ > 180.0f) self->m_angle_deg_ -= 360.0f;
                if (self->m_angle_deg_ < -180.0f) self->m_angle_deg_ += 360.0f;
                InvalidateRect(hwnd, nullptr, TRUE);
                return 0;
            }

            case WM_LBUTTONDOWN: {
                int x = static_cast<int>(static_cast<short>(LOWORD(lp)));
                int y = static_cast<int>(static_cast<short>(HIWORD(lp)));
                bool hit_tick = false;
                DragOp op = self->hit_test_manual(x, y, hit_tick);
                if (hit_tick) {
                    float scx = self->m_cx_ + static_cast<float>(self->mon_left_);
                    float scy = self->m_cy_ + static_cast<float>(self->mon_top_);
                    float sw = self->m_w_, sh = self->m_h_, sang = self->m_angle_deg_;
                    auto cb = self->on_scan_;
                    self->hide();
                    if (cb) cb(scx, scy, sw, sh, sang);
                    return 0;
                }
                if (op != DragOp::None) {
                    self->drag_op_ = op;
                    self->drag_last_ = {x, y};
                    SetCapture(hwnd);
                }
                return 0;
            }

            case WM_MOUSEMOVE: {
                int x = static_cast<int>(static_cast<short>(LOWORD(lp)));
                int y = static_cast<int>(static_cast<short>(HIWORD(lp)));
                if (self->drag_op_ != DragOp::None) {
                    if (self->drag_op_ == DragOp::Move) {
                        self->m_cx_ += static_cast<float>(x - self->drag_last_.x);
                        self->m_cy_ += static_cast<float>(y - self->drag_last_.y);
                    } else if (self->drag_op_ == DragOp::Rotate) {
                        // Left-center rotate icon aligns with -X axis (angle = atan2(-dy, -dx))
                        float dx = static_cast<float>(x) - self->m_cx_;
                        float dy = static_cast<float>(y) - self->m_cy_;
                        self->m_angle_deg_ = std::atan2(-dy, -dx) * 180.0f / kPi;
                    } else {
                        float dx = static_cast<float>(x) - self->m_cx_;
                        float dy = static_cast<float>(y) - self->m_cy_;
                        float rad = -self->m_angle_deg_ * kPi / 180.0f;
                        float lx = dx * std::cos(rad) - dy * std::sin(rad);
                        float ly = dx * std::sin(rad) + dy * std::cos(rad);
                        if (self->drag_op_ == DragOp::ResizeL || self->drag_op_ == DragOp::ResizeR) {
                            self->m_w_ = std::clamp(std::abs(lx) * 2.0f, 36.0f, 1600.0f);
                        } else if (self->drag_op_ == DragOp::ResizeT || self->drag_op_ == DragOp::ResizeB) {
                            self->m_h_ = std::clamp(std::abs(ly) * 2.0f, 36.0f, 1000.0f);
                        } else {
                            self->m_w_ = std::clamp(std::abs(lx) * 2.0f, 36.0f, 1600.0f);
                            self->m_h_ = std::clamp(std::abs(ly) * 2.0f, 36.0f, 1000.0f);
                        }
                    }
                    self->drag_last_ = {x, y};
                    InvalidateRect(hwnd, nullptr, TRUE);
                    return 0;
                }
                break;
            }

            case WM_LBUTTONUP:
                if (self->drag_op_ != DragOp::None) {
                    self->drag_op_ = DragOp::None;
                    ReleaseCapture();
                }
                return 0;

            case WM_SETCURSOR: {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                bool ht = false;
                DragOp op = self->hit_test_manual(pt.x, pt.y, ht);
                if (ht || op == DragOp::Rotate) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
                if (op == DragOp::ResizeTL || op == DragOp::ResizeBR) { SetCursor(LoadCursorW(nullptr, IDC_SIZENWSE)); return TRUE; }
                if (op == DragOp::ResizeTR || op == DragOp::ResizeBL) { SetCursor(LoadCursorW(nullptr, IDC_SIZENESW)); return TRUE; }
                if (op == DragOp::ResizeL || op == DragOp::ResizeR) { SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return TRUE; }
                if (op == DragOp::ResizeT || op == DragOp::ResizeB) { SetCursor(LoadCursorW(nullptr, IDC_SIZENS)); return TRUE; }
                if (op == DragOp::Move) { SetCursor(LoadCursorW(nullptr, IDC_SIZEALL)); return TRUE; }
                break;
            }
        }
    }

    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);

        if (self->mode_ == Mode::GlyphOutline && self->mask_w_ > 0 && self->mask_h_ > 0 && !self->mask_dib_.empty()) {
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = self->mask_w_;
            bmi.bmiHeader.biHeight = -self->mask_h_;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            SetDIBitsToDevice(
                hdc, 0, 0,
                static_cast<DWORD>(self->mask_w_), static_cast<DWORD>(self->mask_h_),
                0, 0, 0, static_cast<UINT>(self->mask_h_),
                self->mask_dib_.data(), &bmi, DIB_RGB_COLORS);
            EndPaint(hwnd, &ps);
            return 0;
        }

        HBRUSH keyBrush = CreateSolidBrush(kColorKey);
        FillRect(hdc, &rc, keyBrush);
        DeleteObject(keyBrush);

        if (self->mode_ == Mode::InteractiveManualBox) {
            POINT c[4]{}, m[4]{}, rk{}, tb{}, tc{};
            self->compute_manual_geometry(c, m, rk, tb, tc);

            // 1. Crisp 2px red box border (matches image_2f2a06.png)
            HPEN redPen = CreatePen(PS_SOLID, 2, kBoxRed);
            HGDIOBJ oldPen = SelectObject(hdc, redPen);
            HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Polygon(hdc, c, 4);

            // 2. Short dashed stem extending left from left-midpoint (m[3]) to Rotate icon badge (180° opposite Tick)
            HPEN dashPen = CreatePen(PS_DOT, 1, RGB(220, 220, 220));
            SelectObject(hdc, dashPen);
            SetBkMode(hdc, TRANSPARENT);
            MoveToEx(hdc, m[3].x, m[3].y, nullptr);
            LineTo(hdc, rk.x, rk.y);
            DeleteObject(dashPen);

            // 3. Short red stem extending right from right-midpoint (m[1]) to Emerald Green ✓ Tick button (180° opposite Rotate)
            SelectObject(hdc, redPen);
            MoveToEx(hdc, tb.x, tb.y, nullptr);
            LineTo(hdc, tc.x, tc.y);

            // 4. 8 solid white circular resize dots (4 corners + 4 edge midpoints)
            HBRUSH whiteBrush = CreateSolidBrush(RGB(255, 255, 255));
            HPEN whitePen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
            SelectObject(hdc, whiteBrush);
            SelectObject(hdc, whitePen);
            for (int i = 0; i < 4; ++i) {
                Ellipse(hdc, c[i].x - 5, c[i].y - 5, c[i].x + 6, c[i].y + 6);
                Ellipse(hdc, m[i].x - 5, m[i].y - 5, m[i].x + 6, m[i].y + 6);
            }
            DeleteObject(whiteBrush);
            DeleteObject(whitePen);

            // 4b. Crisp Blue circular Rotate (↻) icon badge at left-midpoint stem tip
            HBRUSH rotBrush = CreateSolidBrush(RGB(37, 99, 235));
            HPEN rotBorderPen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
            SelectObject(hdc, rotBrush);
            SelectObject(hdc, rotBorderPen);
            Ellipse(hdc, rk.x - 11, rk.y - 11, rk.x + 12, rk.y + 12);
            HPEN rotIconPen = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
            SelectObject(hdc, rotIconPen);
            // Draw 270-degree circular arc + arrowhead (↻)
            Arc(hdc, rk.x - 5, rk.y - 5, rk.x + 6, rk.y + 6, rk.x + 4, rk.y - 3, rk.x, rk.y - 5);
            POINT arr[3] = {
                {rk.x + 1, rk.y - 6},
                {rk.x + 5, rk.y - 5},
                {rk.x + 4, rk.y - 1}
            };
            Polyline(hdc, arr, 3);
            DeleteObject(rotIconPen);
            DeleteObject(rotBrush);
            DeleteObject(rotBorderPen);

            // 5. Crisp Emerald Green circular ✓ Tick scan icon at right-midpoint stem tip
            HBRUSH greenBrush = CreateSolidBrush(kTickGreen);
            HPEN greenPen = CreatePen(PS_SOLID, 1, kTickGreenBorder);
            SelectObject(hdc, greenBrush);
            SelectObject(hdc, greenPen);
            Ellipse(hdc, tc.x - 11, tc.y - 11, tc.x + 12, tc.y + 12);

            HPEN chkPen = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
            SelectObject(hdc, chkPen);
            POINT chk[3] = {
                {tc.x - 5, tc.y},
                {tc.x - 1, tc.y + 4},
                {tc.x + 6, tc.y - 4}
            };
            Polyline(hdc, chk, 3);
            DeleteObject(chkPen);
            DeleteObject(greenBrush);
            DeleteObject(greenPen);

            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(redPen);
        }

        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace yomi::ui
#endif
