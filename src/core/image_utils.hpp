// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <vector>

namespace yomi::img {

struct ImageBGRA {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels; // width * height * 4 (B, G, R, A)
};

// Pure C++23 zero-dependency image geometry & tensor helpers (replaces OpenCV completely):
[[nodiscard]] ImageBGRA crop_bgra(const ImageBGRA& src, int x, int y, int w, int h);
[[nodiscard]] ImageBGRA resize_bilinear_bgra(const ImageBGRA& src, int dst_w, int dst_h);
[[nodiscard]] ImageBGRA prepare_for_winrt_ocr(const ImageBGRA& src, float scale = 2.0f, bool auto_invert_dark = true);
[[nodiscard]] ImageBGRA extract_rotated_rect_upright(
    const ImageBGRA& capture, float cx, float cy, float rect_w, float rect_h, float angle_deg, float upscale = 1.0f);
[[nodiscard]] ImageBGRA rotate_90_cw(const ImageBGRA& src);
[[nodiscard]] ImageBGRA rotate_90_ccw(const ImageBGRA& src);

// Converts BGRA crop to NCHW float32 [0..1] padded into (dst_h, dst_w) for MeikiOCR ONNX Runtime
void bgra_to_nchw_padded_f32(
    const ImageBGRA& src,
    int resized_w,
    int resized_h,
    int tensor_w,
    int tensor_h,
    float* dst_nchw);

} // namespace yomi::img
