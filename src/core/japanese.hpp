// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace yomi::ja {

struct FuriganaSegment {
    std::string text;
    std::string reading;
};

struct SentenceResult {
    std::string text;
    size_t offset = 0; // character offset of target word inside sentence
};

struct SentenceOptions {
    int scan_extent = 200;
    bool terminate_at_newlines = true;
    std::string termination_mode = "custom"; // "custom", "custom-no-newlines", "newlines", "none"
};

[[nodiscard]] bool is_codepoint_hiragana(char32_t cp);
[[nodiscard]] bool is_codepoint_katakana(char32_t cp);
[[nodiscard]] bool is_codepoint_kana(char32_t cp);
[[nodiscard]] bool is_codepoint_kanji(char32_t cp);
[[nodiscard]] bool is_codepoint_japanese(char32_t cp);
[[nodiscard]] bool is_codepoint_japanese_letter(char32_t cp);
[[nodiscard]] bool is_string_entirely_kana(std::string_view str);
[[nodiscard]] bool is_string_partially_japanese(std::string_view str);

[[nodiscard]] std::string convert_katakana_to_hiragana(std::string_view text, bool keep_prolonged_sound_marks = false);
[[nodiscard]] std::string convert_hiragana_to_katakana(std::string_view text);
[[nodiscard]] std::string convert_half_width_kana_to_full_width(std::string_view text);
[[nodiscard]] std::string convert_full_width_alphanumeric_to_normal(std::string_view text);
[[nodiscard]] std::string convert_alphanumeric_to_full_width(std::string_view text);
[[nodiscard]] std::string normalize_combining_characters(std::string_view text);
[[nodiscard]] std::string collapse_emphatic_sequences(std::string_view text, bool full_collapse);
[[nodiscard]] std::string convert_romaji_to_hiragana(std::string_view text);

// JL-inspired advanced Japanese normalization:
// - Iteration marks: 々, 〻, ゝ, ヽ, ゞ (voiced), ヾ (voiced)
// - CJK Compatibility squares: ㍿ -> 株式会社, ㌀ -> アパート, ㌔ -> キロ, ㍍ -> メートル, etc.
[[nodiscard]] std::string expand_iteration_marks(std::string_view text);
[[nodiscard]] std::string normalize_cjk_compatibility(std::string_view text);

[[nodiscard]] std::vector<std::string> get_kana_morae(std::string_view text);
[[nodiscard]] bool is_mora_pitch_high(size_t mora_index, int pitch_position);
[[nodiscard]] std::string get_pitch_category(std::string_view reading, int pitch_position, bool is_verb_or_adj);

[[nodiscard]] std::vector<FuriganaSegment> distribute_furigana(std::string_view term, std::string_view reading);
[[nodiscard]] std::string furigana_to_html(const std::vector<FuriganaSegment>& segments);
[[nodiscard]] std::string furigana_to_anki(const std::vector<FuriganaSegment>& segments);

[[nodiscard]] SentenceResult extract_sentence(std::string_view full_text, size_t byte_offset, size_t match_char_len, const SentenceOptions& opts = {});

} // namespace yomi::ja
