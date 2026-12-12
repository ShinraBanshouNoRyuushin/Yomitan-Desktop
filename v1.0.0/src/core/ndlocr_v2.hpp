// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "image_utils.hpp"
#include "popup_session.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace yomi::ocr {

struct NdlOcrV2Status {
    bool dll_present = false;
    bool rec_present = false;
    bool charset_present = false;
    bool ready = false;
    uint64_t total_bytes = 0;
};

// Pure C++23 National Diet Library NDLOCR-Lite v2.0.0 PARSeq Japanese Recognizer
// Runs 100% offline via shared ONNX Runtime CPUExecutionProvider (0 MB VRAM).
// Natively handles vertical + horizontal Japanese, furigana-dense print, handwriting, and English.
class NdlOcrV2Parseq {
public:
    explicit NdlOcrV2Parseq(std::filesystem::path data_dir);
    ~NdlOcrV2Parseq();

    NdlOcrV2Parseq(const NdlOcrV2Parseq&) = delete;
    NdlOcrV2Parseq& operator=(const NdlOcrV2Parseq&) = delete;

    [[nodiscard]] bool is_available();
    [[nodiscard]] static NdlOcrV2Status inspect_models(const std::filesystem::path& data_dir);

    [[nodiscard]] bool recognize_crop(
        const img::ImageBGRA& crop,
        std::string& out_text,
        float& out_avg_conf);

private:
    std::filesystem::path models_dir_;
    bool load_attempted_ = false;
    bool ready_ = false;

    void* rec_session_ = nullptr;
    std::vector<std::string> charset_;

    void ensure_loaded();
    void unload();
};

} // namespace yomi::ocr
