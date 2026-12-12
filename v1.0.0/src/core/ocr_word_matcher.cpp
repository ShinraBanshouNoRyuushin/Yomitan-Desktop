// SPDX-License-Identifier: GPL-3.0-or-later
#include "ocr_word_matcher.hpp"
#include "japanese.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace yomi::ocr {

namespace {

bool is_hiragana_cp(char32_t cp) {
    return (cp >= 0x3041 && cp <= 0x3096) || cp == 0x30FC;
}

bool is_katakana_cp(char32_t cp) {
    return (cp >= 0x30A1 && cp <= 0x30FA) || cp == 0x30FC;
}

bool is_kanji_cp(char32_t cp) {
    return (cp >= 0x4E00 && cp <= 0x9FFF) ||
           (cp >= 0x3400 && cp <= 0x4DBF) ||
           cp == 0x3005; // 々
}

bool is_japanese_word_cp(char32_t cp) {
    return is_hiragana_cp(cp) || is_katakana_cp(cp) || is_kanji_cp(cp);
}

// Smart context-aware fallback span before Yomitan Backend returns exact originalTextLength:
// - If hovering Kanji followed by Hiragana okurigana (e.g. 寒い, 買いましょう), includes contiguous okurigana
// - If hovering Kanji compound (e.g. 日本語), includes contiguous Kanji + trailing okurigana
// - If hovering Katakana word (e.g. アニメ), includes contiguous Katakana
size_t estimate_context_word_len(const std::vector<char32_t>& cps, size_t start) {
    if (start >= cps.size()) return 1;
    char32_t first = cps[start];
    if (!is_japanese_word_cp(first)) return 1;

    size_t end = start + 1;
    if (is_kanji_cp(first)) {
        // Consume contiguous Kanji (up to 4)
        while (end < cps.size() && end - start < 4 && is_kanji_cp(cps[end])) {
            ++end;
        }
        // Consume trailing Hiragana okurigana (up to 8 chars, e.g. 寒い, 売って, 買いましょう, 食べられない)
        size_t okuri_limit = std::min(cps.size(), end + 8);
        while (end < okuri_limit && is_hiragana_cp(cps[end])) {
            char32_t c = cps[end];
            if (c == U'は' || c == U'が' || c == U'を' || c == U'に' || c == U'で' || c == U'と' || c == U'の' || c == U'も' || c == U'へ') {
                break;
            }
            ++end;
        }
    } else if (is_katakana_cp(first)) {
        while (end < cps.size() && end - start < 10 && is_katakana_cp(cps[end])) {
            ++end;
        }
    } else if (is_hiragana_cp(first)) {
        while (end < cps.size() && end - start < 5 && is_hiragana_cp(cps[end])) {
            ++end;
        }
    }
    return std::max<size_t>(1, end - start);
}

} // namespace

GlyphSpanBox compute_word_highlight_box(
    const std::vector<GlyphSpanBox>& char_boxes,
    size_t char_offset,
    size_t matched_len) {
    GlyphSpanBox out{};
    if (char_boxes.empty() || char_offset >= char_boxes.size()) return out;
    size_t end = std::min(char_boxes.size(), char_offset + std::max<size_t>(1, matched_len));
    double min_x = std::numeric_limits<double>::max();
    double min_y = std::numeric_limits<double>::max();
    double max_x = std::numeric_limits<double>::lowest();
    double max_y = std::numeric_limits<double>::lowest();
    for (size_t i = char_offset; i < end; ++i) {
        const auto& b = char_boxes[i];
        min_x = std::min(min_x, b.x);
        min_y = std::min(min_y, b.y);
        max_x = std::max(max_x, b.x + b.width);
        max_y = std::max(max_y, b.y + b.height);
    }
    out.x = min_x;
    out.y = min_y;
    out.width = std::max(2.0, max_x - min_x);
    out.height = std::max(2.0, max_y - min_y);
    return out;
}

CursorOcrHit match_cursor_in_ocr(
    const std::vector<core::OcrLine>& lines,
    double cursor_x,
    double cursor_y,
    bool block_english,
    double hit_margin_px) {
    CursorOcrHit best{};
    double best_dist = std::numeric_limits<double>::max();

    for (const auto& line : lines) {
        if (line.words.empty()) continue;

        // Flatten line tokens into per-codepoint glyph boxes
        std::vector<char32_t> cps;
        std::vector<GlyphSpanBox> boxes;
        bool line_has_ja = false;

        for (const auto& tok : line.words) {
            auto tok_cps = utf8::decode(tok.text);
            if (tok_cps.empty()) continue;
            bool vertical_tok = (tok_cps.size() > 1) && (tok.height > tok.width * 1.4);
            for (size_t k = 0; k < tok_cps.size(); ++k) {
                char32_t cp = tok_cps[k];
                if (is_japanese_word_cp(cp)) line_has_ja = true;
                GlyphSpanBox gb{};
                if (vertical_tok) {
                    double step = tok.height / static_cast<double>(tok_cps.size());
                    gb.x = tok.x;
                    gb.y = tok.y + step * static_cast<double>(k);
                    gb.width = tok.width;
                    gb.height = std::max(2.0, step);
                } else {
                    double step = tok.width / static_cast<double>(tok_cps.size());
                    gb.x = tok.x + step * static_cast<double>(k);
                    gb.y = tok.y;
                    gb.width = std::max(2.0, step);
                    gb.height = tok.height;
                }
                cps.push_back(cp);
                boxes.push_back(gb);
            }
        }

        if (block_english && !line_has_ja) continue;

        for (size_t i = 0; i < cps.size(); ++i) {
            if (block_english && !is_japanese_word_cp(cps[i])) continue;
            const auto& b = boxes[i];
            if (cursor_x >= b.x - hit_margin_px && cursor_x <= b.x + b.width + hit_margin_px &&
                cursor_y >= b.y - hit_margin_px && cursor_y <= b.y + b.height + hit_margin_px) {
                double cx = b.x + b.width * 0.5;
                double cy = b.y + b.height * 0.5;
                double d2 = (cursor_x - cx) * (cursor_x - cx) + (cursor_y - cy) * (cursor_y - cy);
                if (d2 < best_dist) {
                    best_dist = d2;
                    best.found = true;
                    best.char_offset = i;
                    best.char_boxes = boxes;
                    best.full_line.clear();
                    for (char32_t c : cps) best.full_line.append(utf8::encode_one(c));
                    best.forward_slice.clear();
                    size_t slice_end = std::min(cps.size(), i + 16);
                    for (size_t j = i; j < slice_end; ++j) best.forward_slice.append(utf8::encode_one(cps[j]));
                    best.fallback_word_len = estimate_context_word_len(cps, i);
                    best.initial_highlight = compute_word_highlight_box(boxes, i, best.fallback_word_len);
                }
            }
        }
    }

    return best;
}

} // namespace yomi::ocr
