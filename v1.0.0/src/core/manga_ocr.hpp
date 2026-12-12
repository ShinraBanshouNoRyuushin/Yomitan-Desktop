// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "image_utils.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace yomi::ocr {

struct MangaOcrStatus {
    bool dll_present = false;
    bool encoder_present = false;
    bool decoder_present = false;
    bool vocab_present = false;
    bool ready = false;
    uint64_t total_bytes = 0;
};

// Pure C++23 Manga-OCR INT8 Engine (ViT 224x224 encoder + Japanese BERT autoregressive decoder)
// Runs 100% offline via shared ONNX Runtime CPUExecutionProvider (0 MB VRAM).
// Excels at vertical Japanese text, furigana-heavy manga bubbles, stylized anime logos, and low-contrast scenes!
class MangaOcrInt8 {
public:
    explicit MangaOcrInt8(std::filesystem::path data_dir);
    ~MangaOcrInt8();

    MangaOcrInt8(const MangaOcrInt8&) = delete;
    MangaOcrInt8& operator=(const MangaOcrInt8&) = delete;

    [[nodiscard]] bool is_available();
    [[nodiscard]] static MangaOcrStatus inspect_models(const std::filesystem::path& data_dir);

    [[nodiscard]] bool recognize_crop(
        const img::ImageBGRA& crop,
        std::string& out_text,
        float& out_avg_conf,
        int max_tokens = 48);

private:
    std::filesystem::path models_dir_;
    bool load_attempted_ = false;
    bool ready_ = false;

    void* enc_session_ = nullptr;
    void* dec_session_ = nullptr;
    std::vector<std::string> vocab_;

    void ensure_loaded();
    void unload();
};

} // namespace yomi::ocr
