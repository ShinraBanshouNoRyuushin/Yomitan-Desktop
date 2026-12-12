// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "image_utils.hpp"
#include "manga_ocr.hpp"
#include "ndlocr_v2.hpp"
#include "neural_ocr.hpp"
#include "popup_session.hpp"
#include "ppocr_v4.hpp"
#include "winrt_ocr.hpp"

#include <chrono>
#include <cstdint>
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
    std::string engine;          // "PP-OCRv6", "NDLOCR-v2", "PP-OCRv4", "MeikiOCR", "Manga-OCR", "WinRT"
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
    std::string winning_engines; // e.g. "Hybrid [PP-OCRv6 + MeikiOCR]"
    float fused_score = 0.0f;
};

struct HybridScanOutput {
    bool ok = false;
    std::string full_text;
    std::vector<core::OcrLine> lines;
    std::string engine_label;
    bool detection_cache_hit = false;
    double elapsed_ms = 0.0;
};

// Pure platform-independent neural consensus & ROI fingerprint helpers (unit-tested on Linux & Windows!)
[[nodiscard]] uint64_t compute_roi_fingerprint(const img::ImageBGRA& roi);
[[nodiscard]] double normalized_char_similarity(const std::string& a, const std::string& b);
[[nodiscard]] double japanese_script_density(const std::string& utf8_text);
[[nodiscard]] HybridConsensusResult fuse_model_candidates(
    const std::vector<ModelCandidate>& cands,
    int box_x1, int box_y1, int box_w, int box_h,
    bool is_vertical,
    bool block_english);

// Parallel 6-Engine Hybrid Multi-Model Neural OCR Suite with ROI Pixel-Hash Detection Caching:
// Combines PP-OCRv6 + NDLOCR-Lite v2.0.0 + PP-OCRv4-Japan + MeikiOCR + Manga-OCR INT8 + WinRT OCR.
class HybridOcrEngine {
public:
    explicit HybridOcrEngine(std::filesystem::path data_dir);
    ~HybridOcrEngine() = default;

    HybridOcrEngine(const HybridOcrEngine&) = delete;
    HybridOcrEngine& operator=(const HybridOcrEngine&) = delete;

    [[nodiscard]] static HybridModelStatus inspect_all_models(const std::filesystem::path& data_dir);
    void warmup_all();
    void clear_detection_cache();

    // Under-cursor hover OCR: parallel dual-detector union (with ROI hash cache) + parallel recognizer voting
    [[nodiscard]] HybridScanOutput recognize_under_cursor(
        const img::ImageBGRA& roi_bgra,
        double local_cx,
        double local_cy,
        const std::string& mode,
        bool block_english,
        const DetBox* exclude_roi_rect = nullptr);

    // Manual rotated box OCR (Shift+M): parallel multi-engine consensus
    [[nodiscard]] HybridScanOutput recognize_manual_crop(
        const img::ImageBGRA& upright_bgra,
        const std::string& mode,
        bool block_english);

private:
    struct CachedDetEntry {
        uint64_t hash = 0;
        int width = 0;
        int height = 0;
        std::chrono::steady_clock::time_point timestamp{};
        std::vector<DetBox> boxes;
        bool valid = false;
    };

    std::filesystem::path data_dir_;
    std::mutex mu_;
    CachedDetEntry det_cache_;
    std::unique_ptr<PpOcrV4Japan> ppocr6_;
    std::unique_ptr<NdlOcrV2Parseq> ndlocr2_;
    std::unique_ptr<PpOcrV4Japan> ppocr_;
    std::unique_ptr<NeuralMeikiOcr> meiki_;
    std::unique_ptr<MangaOcrInt8> manga_;
    std::unique_ptr<WinRtJapaneseOcr> winrt_;
};

} // namespace yomi::ocr
