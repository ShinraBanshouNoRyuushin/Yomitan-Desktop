// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "image_utils.hpp"
#include "manga_ocr.hpp"
#include "ndlocr_v2.hpp"
#include "neural_ocr.hpp"
#include "popup_session.hpp"
#include "ppocr_v4.hpp"
#include "winrt_ocr.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace yomi::ocr {

struct HybridModelStatus {
    bool ort_dll_ready = false;
    bool meiki_ready = false;
    bool ppocr6_ready = false;
    bool ndlocr2_ready = false;
    bool ppocr_ready = false;
    bool manga_ready = false;
    bool winrt_ready = true;
    int installed_neural_count = 0;
    uint64_t total_bytes = 0;
};

struct ModelCandidate {
    std::string engine;          // "PP-OCRv4", "MeikiOCR", "Manga-OCR", "WinRT"
    std::string text;
    core::OcrLine line;          // Optional per-character boxes
    float avg_conf = 0.0f;
    bool is_vertical = false;
    float aspect_ratio = 1.0f;   // width / height
};

struct HybridConsensusResult {
    bool ok = false;
    std::string text;
    core::OcrLine line;
    std::string winning_engines; // e.g. "Hybrid [PP-OCRv4 + MeikiOCR]"
    float fused_score = 0.0f;
};

struct HybridScanOutput {
    bool ok = false;
    std::string full_text;
    std::vector<core::OcrLine> lines;
    std::string engine_label;
};

// Pure platform-independent neural consensus & box projection helpers (unit-tested on Linux & Windows!)
[[nodiscard]] double normalized_char_similarity(const std::string& a, const std::string& b);
[[nodiscard]] double japanese_script_density(const std::string& utf8_text);
[[nodiscard]] HybridConsensusResult fuse_model_candidates(
    const std::vector<ModelCandidate>& cands,
    int box_x1, int box_y1, int box_w, int box_h,
    bool is_vertical,
    bool block_english);

// True 4-Engine Hybrid Multi-Model Neural OCR Suite:
// Combines PP-OCRv4-Japan (DBNet + SVTR/CTC) + Fixed MeikiOCR (Det + H/V Rec) +
// Manga-OCR INT8 (ViT + Japanese BERT) + Windows 11 Native WinRT OCR.
class HybridOcrEngine {
public:
    explicit HybridOcrEngine(std::filesystem::path data_dir);
    ~HybridOcrEngine() = default;

    HybridOcrEngine(const HybridOcrEngine&) = delete;
    HybridOcrEngine& operator=(const HybridOcrEngine&) = delete;

    [[nodiscard]] static HybridModelStatus inspect_all_models(const std::filesystem::path& data_dir);
    void warmup_all();

    // Under-cursor hover OCR (Shift): multi-detector union + multi-recognizer consensus on hovered line
    // mode: "hybrid" (default, all 4 engines), "ppocr", "meiki", "manga", "winrt"
    [[nodiscard]] HybridScanOutput recognize_under_cursor(
        const img::ImageBGRA& roi_bgra,
        double local_cx,
        double local_cy,
        const std::string& mode,
        bool block_english,
        const DetBox* exclude_roi_rect = nullptr);

    // Manual rotated box OCR (Shift+M): runs all installed engines and fuses via cross-model consensus
    [[nodiscard]] HybridScanOutput recognize_manual_crop(
        const img::ImageBGRA& upright_bgra,
        const std::string& mode,
        bool block_english);

private:
    std::filesystem::path data_dir_;
    std::mutex mu_;
    std::unique_ptr<PpOcrV4Japan> ppocr6_;
    std::unique_ptr<NdlOcrV2Parseq> ndlocr2_;
    std::unique_ptr<PpOcrV4Japan> ppocr_;
    std::unique_ptr<NeuralMeikiOcr> meiki_;
    std::unique_ptr<MangaOcrInt8> manga_;
    std::unique_ptr<WinRtJapaneseOcr> winrt_;
};

} // namespace yomi::ocr
