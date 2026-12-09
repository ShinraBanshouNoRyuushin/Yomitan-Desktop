// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "image_utils.hpp"
#include "popup_session.hpp"

#include <string>
#include <vector>

namespace yomi::ocr {

struct WinRtOcrOutput {
    bool ok = false;
    double text_angle = 0.0;
    std::string full_text;
    std::vector<core::OcrLine> lines;
    std::string error;
};

// Zero-dependency Pure C++23 Windows 10/11 WinRT Neural Japanese OCR (`Windows.Media.Ocr.OcrEngine`)
// Used as instant built-in fallback when MeikiOCR neural pack is not yet downloaded.
class WinRtJapaneseOcr {
public:
    WinRtJapaneseOcr();
    ~WinRtJapaneseOcr();

    WinRtJapaneseOcr(const WinRtJapaneseOcr&) = delete;
    WinRtJapaneseOcr& operator=(const WinRtJapaneseOcr&) = delete;

    [[nodiscard]] bool is_available() const { return initialized_; }
    [[nodiscard]] WinRtOcrOutput recognize_bgra(const img::ImageBGRA& img);

private:
    bool initialized_ = false;
    void* ocr_engine_ = nullptr;
    void* bitmap_factory_ = nullptr;
    void* buffer_factory_ = nullptr;
};

} // namespace yomi::ocr
