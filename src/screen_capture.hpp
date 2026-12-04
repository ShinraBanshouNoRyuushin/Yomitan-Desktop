// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/image_utils.hpp"

namespace yomi::cap {

struct CaptureRegion {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
    img::ImageBGRA image;
};

// Captures a virtual-desktop screen rectangle (physical pixels) into BGRA image
[[nodiscard]] CaptureRegion capture_screen_rect(int left, int top, int width, int height);

// Captures a cursor-centered ROI clamped to the virtual screen bounds
[[nodiscard]] CaptureRegion capture_cursor_roi(int cursor_x, int cursor_y, int roi_w = 640, int roi_h = 240);

} // namespace yomi::cap
