// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/image_utils.hpp"

#include <string>

namespace yomi::cap {

struct CaptureRegion {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
    img::ImageBGRA image;
    std::string capture_source = "screen"; // "window" (PrintWindow) or "screen" (BitBlt)
};

// Captures a virtual-desktop screen rectangle (physical pixels) into BGRA image
[[nodiscard]] CaptureRegion capture_screen_rect(int left, int top, int width, int height);

// Captures a cursor-centered ROI clamped to the virtual screen bounds via GDI BitBlt
[[nodiscard]] CaptureRegion capture_cursor_roi(int cursor_x, int cursor_y, int roi_w = 640, int roi_h = 240);

// Window-first smart capture: tries PrintWindow(PW_RENDERFULLCONTENT) on the target window
// first (cleanly bypassing cursor/overlay interference), validates non-blank pixels, and
// falls back seamlessly to GDI BitBlt on exclusive/DRM/black-frame surfaces.
[[nodiscard]] CaptureRegion capture_cursor_roi_smart(
    int cursor_x,
    int cursor_y,
    int roi_w = 1080,
    int roi_h = 760,
    bool prefer_window = true);

} // namespace yomi::cap
