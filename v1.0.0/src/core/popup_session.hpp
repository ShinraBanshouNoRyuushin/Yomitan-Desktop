// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <vector>

namespace yomi::core {

struct OcrToken {
    std::string text;
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
    float confidence = 1.0f;
};

struct OcrLine {
    std::string text;
    std::vector<OcrToken> words;
};

} // namespace yomi::core
