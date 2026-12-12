// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ocr_word_matcher.hpp"

#include <string>
#include <vector>

namespace yomi::native_text {

struct NativeTextHit {
    bool found = false;
    std::string full_line;
    std::string forward_slice;
    size_t char_offset = 0;
    ocr::GlyphSpanBox char_rect{}; // Screen-space physical pixel bounding box of hovered character
    std::string provider;          // "UIA.TextPattern", "UIA.TextChild", "IA2.Text"
    std::string process_name;
    double elapsed_ms = 0.0;
};

// Tier 0 In-Process Native Text Extraction (<5 ms, 100% character accuracy):
// 1. Queries Windows UI Automation (IUIAutomation TextPattern + TextChildPattern)
// 2. Falls back to IAccessible2 (IAccessibleText via oleacc.dll + IServiceProvider)
// Automatically protects password fields, skips own process windows, and falls through
// to OCR on canvas/image placeholder codepoints (U+FFFC / U+FFFD) or empty/whitespace hits.
[[nodiscard]] NativeTextHit read_text_at_point(
    int screen_x,
    int screen_y,
    int context_chars = 80,
    bool skip_own_process = true);

// Helper: returns lowercase executable stem (e.g. "mpv", "vlc", "chrome") for the window at (x, y)
[[nodiscard]] std::string get_process_name_at_point(int screen_x, int screen_y);

} // namespace yomi::native_text
