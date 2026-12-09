// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "image_utils.hpp"
#include "neural_ocr.hpp"
#include "popup_session.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace yomi::ocr {

struct PpOcrStatus {
    bool dll_present = false;
    bool det_present = false;
    bool rec_present = false;
    bool dict_present = false;
    bool ready = false;
    uint64_t total_bytes = 0;
};

// Pure C++23 PP-OCRv4-Japan Engine (DBNet text detector + SVTR/CTC Japanese sequence recognizer)
// Runs 100% offline via shared ONNX Runtime CPUExecutionProvider (0 MB VRAM).
class PpOcrV4Japan {
public:
    explicit PpOcrV4Japan(
        std::filesystem::path data_dir,
        std::string det_file = "ppocr_v4_det.onnx",
        std::string rec_file = "ppocr_v4_japan_rec.onnx",
        std::string dict_file = "japan_dict.txt",
        std::string log_tag = "PPOCR_V4");
    ~PpOcrV4Japan();

    PpOcrV4Japan(const PpOcrV4Japan&) = delete;
    PpOcrV4Japan& operator=(const PpOcrV4Japan&) = delete;

    [[nodiscard]] bool is_available();
    [[nodiscard]] static PpOcrStatus inspect_models(
        const std::filesystem::path& data_dir,
        const char* det_file = "ppocr_v4_det.onnx",
        const char* rec_file = "ppocr_v4_japan_rec.onnx",
        const char* dict_file = "japan_dict.txt");

    [[nodiscard]] std::vector<DetBox> detect_boxes(
        const img::ImageBGRA& image,
        float prob_thresh = 0.30f,
        float box_thresh = 0.50f);

    [[nodiscard]] bool recognize_line_crop(
        const img::ImageBGRA& crop,
        int gx1, int gy1,
        core::OcrLine& out_line,
        float& out_avg_conf);

    [[nodiscard]] NeuralOcrResult recognize_bgra(
        const img::ImageBGRA& image,
        float prob_thresh = 0.30f,
        float box_thresh = 0.50f);

private:
    std::filesystem::path models_dir_;
    std::string det_file_;
    std::string rec_file_;
    std::string dict_file_;
    std::string log_tag_;
    bool load_attempted_ = false;
    bool ready_ = false;

    void* det_session_ = nullptr;
    void* rec_session_ = nullptr;
    std::vector<std::string> dict_;

    void ensure_loaded();
    void unload();
};

} // namespace yomi::ocr
