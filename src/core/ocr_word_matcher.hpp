// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "winrt_ocr.hpp"
#include <string>
#include <vector>

namespace yomi::ocr {

struct GlyphSpanBox {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
};

struct CursorOcrHit {
    bool found = false;
    std::string full_line;           // Full recognized Japanese line (UTF-8)
    size_t char_offset = 0;          // Codepoint index of the hovered character inside full_line
    std::string forward_slice;       // Up to 16 codepoints starting at char_offset (for Yomitan termsFind)
    size_t fallback_word_len = 1;    // Smart Kanji + okurigana fallback span before Yomitan refines length
    std::vector<GlyphSpanBox> char_boxes; // Per-codepoint bounding boxes (in ROI coordinates)
    GlyphSpanBox initial_highlight;  // Bounding box covering [char_offset, char_offset + fallback_word_len)
};

// Strictly hit-tests cursor (cursor_x, cursor_y in ROI coordinates) against OCR lines/tokens:
// - Rejects non-Japanese / English-only lines completely when block_english is true
// - Tight hit margin (default 1.5 px) so hovering whitespace never snaps to distant characters
// - Computes exact hovered codepoint offset + full line + smart Kanji+okurigana fallback span
[[nodiscard]] CursorOcrHit match_cursor_in_ocr(
    const std::vector<core::OcrLine>& lines,
    double cursor_x,
    double cursor_y,
    bool block_english = true,
    double hit_margin_px = 1.5);

// Computes the union bounding box for [char_offset, char_offset + matched_len)
[[nodiscard]] GlyphSpanBox compute_word_highlight_box(
    const std::vector<GlyphSpanBox>& char_boxes,
    size_t char_offset,
    size_t matched_len);

} // namespace yomi::ocr
