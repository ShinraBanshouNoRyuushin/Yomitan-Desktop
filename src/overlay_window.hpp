// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>
#include <functional>
#include <vector>

namespace yomi::ui {

// Transparent topmost overlay HWND (visible to ShareX & Windows Snipping Tool).
// Modes:
//  1. GlyphOutline (click-through): Pixel-accurate 1px stroke-hugging red outline per recognized character.
//  2. InteractiveManualBox (interactive): Minimalist red rotatable/scalable box matching user's exact layout:
//     - 8 solid white circular resize handles (4 corners + 4 edge midpoints)
//     - Dashed right-center stem + white circular rotation handle
//     - Red bottom-right stem + Emerald Green circular ✓ Tick scan button (Esc / Right-click cancels)
class HighlightOverlay {
public:
    using ManualScanCallback = std::function<void(float cx, float cy, float width, float height, float angle_deg)>;
    using ManualCancelCallback = std::function<void()>;

    HighlightOverlay() = default;
    ~HighlightOverlay();

    bool create(HINSTANCE hInst);
    void show_glyph_outline(int left, int top, int width, int height,
                            const std::vector<uint8_t>& mask,
                            COLORREF color = RGB(235, 30, 50));
    void start_interactive_manual_box(float cx, float cy, float width, float height,
                                      ManualScanCallback on_scan,
                                      ManualCancelCallback on_cancel);
    [[nodiscard]] bool is_manual_interactive() const { return mode_ == Mode::InteractiveManualBox; }
    void hide();
    [[nodiscard]] HWND hwnd() const { return hwnd_; }

private:
    enum class Mode { Hidden, GlyphOutline, InteractiveManualBox };
    enum class DragOp {
        None, Move, Rotate,
        ResizeTL, ResizeTR, ResizeBR, ResizeBL,
        ResizeT, ResizeR, ResizeB, ResizeL
    };

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void set_click_through(bool click_through);
    void compute_manual_geometry(
        POINT out_corners[4],
        POINT out_mids[4],
        POINT& out_rot_knob,
        POINT& out_tick_base,
        POINT& out_tick_center) const;
    DragOp hit_test_manual(int x, int y, bool& hit_tick) const;

    HWND hwnd_ = nullptr;
    COLORREF border_color_ = RGB(235, 30, 50);
    Mode mode_ = Mode::Hidden;

    // Glyph outline DIB buffer
    int mask_w_ = 0;
    int mask_h_ = 0;
    std::vector<uint32_t> mask_dib_;

    // Interactive manual box state (in overlay client coordinates + monitor offset)
    int mon_left_ = 0;
    int mon_top_ = 0;
    float m_cx_ = 200.0f;
    float m_cy_ = 200.0f;
    float m_w_ = 220.0f;
    float m_h_ = 280.0f;
    float m_angle_deg_ = 0.0f;
    DragOp drag_op_ = DragOp::None;
    POINT drag_last_{0, 0};
    ManualScanCallback on_scan_;
    ManualCancelCallback on_cancel_;
};

} // namespace yomi::ui
#endif
