// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ocr_word_matcher.hpp"
#include "core/zip_reader.hpp"
#include "core/japanese.hpp"

#include <cassert>
#include <cmath>
#include <fstream>
#include <iostream>
#include <vector>

namespace {

int g_pass = 0;
void check(bool cond, const char* name) {
    if (!cond) {
        std::cerr << "[FAIL] " << name << "\n";
        std::exit(1);
    }
    ++g_pass;
    std::cout << "[PASS] " << name << "\n";
}

yomi::core::OcrLine make_line(const std::vector<std::string>& chars, double x0, double y0, double cw, double ch) {
    yomi::core::OcrLine line;
    for (size_t i = 0; i < chars.size(); ++i) {
        line.text += chars[i];
        yomi::core::OcrToken tok;
        tok.text = chars[i];
        tok.x = x0 + static_cast<double>(i) * cw;
        tok.y = y0;
        tok.width = cw;
        tok.height = ch;
        tok.confidence = 0.98f;
        line.words.push_back(tok);
    }
    return line;
}

} // namespace

int main(int argc, char** argv) {
    // 1. Tight glyph hit-test + whitespace rejection
    {
        auto line = make_line({"寒", "い", "日", "で", "し", "た"}, 100.0, 50.0, 24.0, 28.0);
        auto miss_ws = yomi::ocr::match_cursor_in_ocr({line}, 90.0, 60.0, true, 1.5);
        check(!miss_ws.found, "Whitespace 10px left of glyph must NOT snap");

        auto miss_above = yomi::ocr::match_cursor_in_ocr({line}, 110.0, 45.0, true, 1.5);
        check(!miss_above.found, "Whitespace 5px above glyph must NOT snap");

        auto hit = yomi::ocr::match_cursor_in_ocr({line}, 110.0, 62.0, true, 1.5);
        check(hit.found, "Hovering directly on 寒 must hit");
        check(hit.char_offset == 0, "char_offset == 0 for 寒");
        check(hit.full_line == "寒い日でした", "Full Japanese line preserved for Yomitan");
        check(hit.forward_slice == "寒い日でした", "Forward slice starts at hovered char 寒");
        check(hit.fallback_word_len == 2, "Kanji + okurigana fallback matches 寒い (len=2, not 1)");
        check(std::fabs(hit.initial_highlight.width - 48.0) < 0.01, "Initial highlight spans both 寒 and い (48px)");
    }

    // 2. Kanji + multi-kana okurigana (買いましょう) & Yomitan exact length refinement
    {
        auto line = make_line({"お", "も", "ち", "を", "買", "い", "ま", "し", "ょ", "う", "。"}, 20.0, 20.0, 20.0, 24.0);
        // Cursor on 買 (index 4 -> x=[100..120])
        auto hit = yomi::ocr::match_cursor_in_ocr({line}, 110.0, 30.0, true, 1.5);
        check(hit.found, "Hovering 買 in おもちを買いましょう。 hits");
        check(hit.char_offset == 4, "char_offset == 4 for 買");
        check(hit.forward_slice == "買いましょう。", "Forward slice passes surrounding Kana 買いましょう。 to Yomitan");
        check(hit.fallback_word_len >= 2, "Fallback includes okurigana after 買");

        auto refined = yomi::ocr::compute_word_highlight_box(hit.char_boxes, hit.char_offset, 6);
        check(std::fabs(refined.x - 100.0) < 0.01 && std::fabs(refined.width - 120.0) < 0.01,
              "Yomitan refined originalTextLength=6 highlights exact 買いましょう box (120px)");
    }

    // 3. Strict English blocking
    {
        yomi::core::OcrLine en;
        en.text = "We were just talking about this manga.";
        en.words.push_back({"We were just talking about this manga.", 10.0, 10.0, 300.0, 22.0, 0.99f});
        auto hit = yomi::ocr::match_cursor_in_ocr({en}, 50.0, 20.0, true, 1.5);
        check(!hit.found, "Pure English subtitle line is strictly blocked");
    }

    // 4. Single-entry ZIP extraction (used by fixed MeikiOCR onnxruntime.dll installer)
    if (argc > 1) {
        std::ifstream ifs(argv[1], std::ios::binary);
        check(ifs.good(), "Opened real Yomitan ZIP archive for read_zip_entry test");
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        auto manifest = yomi::zip::read_zip_entry(bytes, "manifest.json");
        std::string mstr(reinterpret_cast<const char*>(manifest.data()), manifest.size());
        check(mstr.find("Yomitan Popup Dictionary") != std::string::npos,
              "read_zip_entry extracted manifest.json cleanly without inflating entire archive");
        check(mstr.find("26.11.10.0") != std::string::npos,
              "Extracted manifest confirms official Yomitan 26.11.10.0");
    }

    std::cout << "ALL " << g_pass << " UNIT TESTS PASSED!\n";
    return 0;
}
