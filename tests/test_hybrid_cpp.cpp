#include "src/core/hybrid_ocr.hpp"
#include "src/core/ocr_word_matcher.hpp"
#include "src/core/japanese.hpp"
#include "src/core/utf8.hpp"
#include <cassert>
#include <iostream>

int main() {
    using namespace yomi::ocr;

    // Test 1: Horizontal sentence consensus (PP-OCRv4 + MeikiOCR agree, Manga-OCR squished)
    {
        std::vector<ModelCandidate> cands = {
            {"PP-OCRv4", "「町でこのかさを売って、おもちを買いましょう。」", {}, 0.9999f, false, 12.0f},
            {"MeikiOCR", "「町でこのかさを売って、おもちを買いましょう。」", {}, 0.91f, false, 12.0f},
            {"Manga-OCR", "PCでのかさを売って、おおおお買いましょう。」", {}, 0.72f, false, 12.0f}
        };
        auto res = fuse_model_candidates(cands, 10, 20, 800, 40, false, true);
        assert(res.ok);
        assert(res.text == "「町でこのかさを売って、おもちを買いましょう。」");
        assert(res.winning_engines.find("PP-OCRv4") != std::string::npos);
        assert(res.winning_engines.find("MeikiOCR") != std::string::npos);
        assert(res.line.words.size() == yomi::utf8::char_count(res.text));
        std::cout << "[PASS] Test 1 Horizontal Consensus: " << res.text << " (" << res.winning_engines << ")\n";
    }

    // Test 2: Vertical Japanese column (Manga-OCR INT8 leads)
    {
        std::vector<ModelCandidate> cands = {
            {"Manga-OCR", "今日は甘口です", {}, 0.98f, true, 0.24f},
            {"MeikiOCR", "今日は甘計出日です", {}, 0.65f, true, 0.24f}
        };
        auto res = fuse_model_candidates(cands, 20, 10, 50, 360, true, true);
        assert(res.ok);
        assert(res.text == "今日は甘口です");
        assert(res.line.words.size() == 7);
        std::cout << "[PASS] Test 2 Vertical Consensus: " << res.text << " (" << res.winning_engines << ")\n";
    }

    // Test 3: Stylized Anime/Manga title (PP-OCRv4 + Manga-OCR agree)
    {
        std::vector<ModelCandidate> cands = {
            {"PP-OCRv4", "かぐや様は告らせたい", {}, 0.9998f, false, 4.7f},
            {"Manga-OCR", "かぐや様は告らせたい", {}, 0.99f, false, 4.7f},
            {"MeikiOCR", "かぐや様は告借らせたい", {}, 0.74f, false, 4.7f}
        };
        auto res = fuse_model_candidates(cands, 0, 0, 480, 90, false, true);
        assert(res.ok);
        assert(res.text == "かぐや様は告らせたい");
        assert(res.winning_engines.find("PP-OCRv4") != std::string::npos);
        assert(res.winning_engines.find("Manga-OCR") != std::string::npos);
        std::cout << "[PASS] Test 3 Stylized Consensus: " << res.text << " (" << res.winning_engines << ")\n";
    }

    // Test 4: Strict English/Latin UI gibberish rejection
    {
        std::vector<ModelCandidate> cands = {
            {"MeikiOCR", "ersislmaailSoS@", {}, 0.65f, false, 4.0f},
            {"WinRT", "Settings", {}, 0.95f, false, 4.0f}
        };
        auto res = fuse_model_candidates(cands, 0, 0, 200, 30, false, true);
        assert(!res.ok);
        std::cout << "[PASS] Test 4 English/Gibberish Strictly Blocked\n";
    }

    // Test 5: Pinpoint under-cursor Okurigana matching on projected hybrid line
    {
        std::vector<ModelCandidate> cands = {
            {"PP-OCRv4", "「町でこのかさを売って、おもちを買いましょう。」", {}, 0.9999f, false, 12.0f}
        };
        auto res = fuse_model_candidates(cands, 0, 0, 720, 30, false, true);
        std::vector<yomi::core::OcrLine> lines = {res.line};
        // Hover over 「買」 (index 16 out of 23 chars -> x ~= 16.5 * 30 = 495)
        auto hit = match_cursor_in_ocr(lines, 495.0, 15.0, true, 1.5);
        assert(hit.found);
        std::cout << "  got offset=" << hit.char_offset << " slice=" << hit.forward_slice << "\n"; assert(hit.forward_slice.rfind("買いましょう", 0) == 0);
        std::cout << "[PASS] Test 5 Under-Cursor Okurigana Slice: " << hit.forward_slice << "\n";
    }

    std::cout << "ALL 5 C++23 HYBRID ENSEMBLE UNIT TESTS PASSED!\n";
    return 0;
}
