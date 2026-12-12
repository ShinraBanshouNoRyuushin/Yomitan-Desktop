// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "image_utils.hpp"
#include "popup_session.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace yomi::ocr {

struct DetBox {
    int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    float conf = 0.0f;
};

struct NeuralOcrResult {
    bool ok = false;
    std::string full_text;
    std::vector<core::OcrLine> lines;
    std::string error;
};

struct NeuralOcrStatus {
    bool dll_present = false;
    bool det_present = false;
    bool rec_h_present = false;
    bool rec_v_present = false;
    bool ready = false;
    uint64_t total_bytes = 0;
};

// Pure C++23 Neural MeikiOCR Engine (rtr46/meiki.text.detect.v0 + meiki.txt.recognition.v0)
// Fixed int32 char_codes tensor decoding + shared CPUExecutionProvider + per-line/per-box APIs
class NeuralMeikiOcr {
public:
    explicit NeuralMeikiOcr(std::filesystem::path data_dir);
    ~NeuralMeikiOcr();

    NeuralMeikiOcr(const NeuralMeikiOcr&) = delete;
    NeuralMeikiOcr& operator=(const NeuralMeikiOcr&) = delete;

    [[nodiscard]] bool is_available();
    [[nodiscard]] static NeuralOcrStatus inspect_models(const std::filesystem::path& data_dir);

    static bool download_neural_pack(
        const std::filesystem::path& data_dir,
        const std::function<void(double, const std::string&)>& progress_cb,
        std::string& out_error);

    [[nodiscard]] std::vector<DetBox> detect_boxes(
        const img::ImageBGRA& image,
        float det_threshold = 0.40f);

    [[nodiscard]] bool recognize_line_crop(
        const img::ImageBGRA& crop,
        int gx1, int gy1,
        bool is_vertical,
        float rec_threshold,
        core::OcrLine& out_line,
        float& out_avg_conf);

    [[nodiscard]] NeuralOcrResult recognize_bgra(
        const img::ImageBGRA& image,
        float det_threshold = 0.40f,
        float rec_threshold = 0.30f);

    [[nodiscard]] NeuralOcrResult recognize_crop_direct(
        const img::ImageBGRA& crop,
        float rec_threshold = 0.30f);

private:
    std::filesystem::path models_dir_;
    bool load_attempted_ = false;
    bool ready_ = false;

    void* det_session_ = nullptr;
    void* rec_h_session_ = nullptr;
    void* rec_v_session_ = nullptr;

    void ensure_loaded();
    void unload();
};

} // namespace yomi::ocr
