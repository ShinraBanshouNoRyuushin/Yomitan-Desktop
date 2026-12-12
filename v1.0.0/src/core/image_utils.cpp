// SPDX-License-Identifier: GPL-3.0-or-later
#include "image_utils.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yomi::img {

namespace {

inline uint8_t clamp_u8(float v) {
    return static_cast<uint8_t>(std::clamp(std::lround(v), 0l, 255l));
}

void sample_bilinear_bgra(const ImageBGRA& src, float sx, float sy, uint8_t out[4]) {
    int w = src.width, h = src.height;
    float cx = std::clamp(sx, 0.0f, static_cast<float>(w - 1));
    float cy = std::clamp(sy, 0.0f, static_cast<float>(h - 1));
    int x0 = static_cast<int>(std::floor(cx));
    int y0 = static_cast<int>(std::floor(cy));
    int x1 = std::min(w - 1, x0 + 1);
    int y1 = std::min(h - 1, y0 + 1);
    float fx = cx - static_cast<float>(x0);
    float fy = cy - static_cast<float>(y0);

    size_t i00 = (static_cast<size_t>(y0) * w + x0) * 4;
    size_t i10 = (static_cast<size_t>(y0) * w + x1) * 4;
    size_t i01 = (static_cast<size_t>(y1) * w + x0) * 4;
    size_t i11 = (static_cast<size_t>(y1) * w + x1) * 4;

    for (int c = 0; c < 3; ++c) {
        float v0 = src.pixels[i00 + c] * (1.0f - fx) + src.pixels[i10 + c] * fx;
        float v1 = src.pixels[i01 + c] * (1.0f - fx) + src.pixels[i11 + c] * fx;
        out[c] = clamp_u8(v0 * (1.0f - fy) + v1 * fy);
    }
    out[3] = 255;
}

bool is_dark_background(const ImageBGRA& src) {
    if (src.width <= 0 || src.height <= 0 || src.pixels.size() < 4) return false;
    uint64_t sum = 0;
    size_t count = static_cast<size_t>(src.width) * static_cast<size_t>(src.height);
    size_t step = std::max<size_t>(1, count / 4096);
    size_t n = 0;
    for (size_t i = 0; i < count; i += step) {
        size_t off = i * 4;
        uint32_t lum = (29u * src.pixels[off] + 150u * src.pixels[off + 1] + 77u * src.pixels[off + 2]) >> 8;
        sum += lum;
        ++n;
    }
    return n > 0 && (static_cast<double>(sum) / static_cast<double>(n)) < 115.0;
}

} // namespace

ImageBGRA crop_bgra(const ImageBGRA& src, int x, int y, int w, int h) {
    ImageBGRA out;
    if (src.width <= 0 || src.height <= 0 || w <= 0 || h <= 0) return out;
    int x0 = std::clamp(x, 0, src.width - 1);
    int y0 = std::clamp(y, 0, src.height - 1);
    int x1 = std::clamp(x + w, x0 + 1, src.width);
    int y1 = std::clamp(y + h, y0 + 1, src.height);
    int ow = x1 - x0;
    int oh = y1 - y0;
    out.width = ow;
    out.height = oh;
    out.pixels.resize(static_cast<size_t>(ow) * static_cast<size_t>(oh) * 4);
    for (int row = 0; row < oh; ++row) {
        std::memcpy(
            out.pixels.data() + static_cast<size_t>(row) * ow * 4,
            src.pixels.data() + (static_cast<size_t>(y0 + row) * src.width + x0) * 4,
            static_cast<size_t>(ow) * 4);
    }
    return out;
}

ImageBGRA resize_bilinear_bgra(const ImageBGRA& src, int dst_w, int dst_h) {
    ImageBGRA out;
    if (src.width <= 0 || src.height <= 0 || dst_w <= 0 || dst_h <= 0) return out;
    out.width = dst_w;
    out.height = dst_h;
    out.pixels.resize(static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h) * 4);
    float sx_scale = static_cast<float>(src.width) / static_cast<float>(dst_w);
    float sy_scale = static_cast<float>(src.height) / static_cast<float>(dst_h);
    for (int y = 0; y < dst_h; ++y) {
        float sy = (static_cast<float>(y) + 0.5f) * sy_scale - 0.5f;
        for (int x = 0; x < dst_w; ++x) {
            float sx = (static_cast<float>(x) + 0.5f) * sx_scale - 0.5f;
            uint8_t px[4];
            sample_bilinear_bgra(src, sx, sy, px);
            size_t di = (static_cast<size_t>(y) * dst_w + x) * 4;
            out.pixels[di + 0] = px[0];
            out.pixels[di + 1] = px[1];
            out.pixels[di + 2] = px[2];
            out.pixels[di + 3] = 255;
        }
    }
    return out;
}

ImageBGRA prepare_for_winrt_ocr(const ImageBGRA& src, float scale, bool auto_invert_dark) {
    ImageBGRA out;
    if (src.width <= 0 || src.height <= 0 || src.pixels.size() < static_cast<size_t>(src.width) * src.height * 4) {
        return out;
    }
    bool invert = auto_invert_dark && is_dark_background(src);
    float s = std::clamp(scale, 1.0f, 3.0f);
    int ow = std::max(1, static_cast<int>(std::round(src.width * s)));
    int oh = std::max(1, static_cast<int>(std::round(src.height * s)));
    out = resize_bilinear_bgra(src, ow, oh);
    if (invert) {
        for (size_t i = 0; i < out.pixels.size(); i += 4) {
            out.pixels[i + 0] = static_cast<uint8_t>(255 - out.pixels[i + 0]);
            out.pixels[i + 1] = static_cast<uint8_t>(255 - out.pixels[i + 1]);
            out.pixels[i + 2] = static_cast<uint8_t>(255 - out.pixels[i + 2]);
        }
    }
    return out;
}

ImageBGRA extract_rotated_rect_upright(
    const ImageBGRA& capture, float cx, float cy, float rect_w, float rect_h, float angle_deg, float upscale) {
    ImageBGRA out;
    if (capture.width <= 0 || capture.height <= 0 || rect_w < 6.0f || rect_h < 6.0f) return out;

    float s = std::clamp(upscale, 1.0f, 3.0f);
    int ow = std::clamp(static_cast<int>(std::round(rect_w * s)), 16, 2048);
    int oh = std::clamp(static_cast<int>(std::round(rect_h * s)), 16, 2048);
    out.width = ow;
    out.height = oh;
    out.pixels.resize(static_cast<size_t>(ow) * static_cast<size_t>(oh) * 4);

    constexpr float PI = 3.14159265358979323846f;
    float rad = angle_deg * PI / 180.0f;
    float cos_a = std::cos(rad);
    float sin_a = std::sin(rad);

    for (int y = 0; y < oh; ++y) {
        float ly = (static_cast<float>(y) + 0.5f) / s - rect_h * 0.5f;
        for (int x = 0; x < ow; ++x) {
            float lx = (static_cast<float>(x) + 0.5f) / s - rect_w * 0.5f;
            float sx = cx + lx * cos_a - ly * sin_a;
            float sy = cy + lx * sin_a + ly * cos_a;
            uint8_t px[4];
            sample_bilinear_bgra(capture, sx, sy, px);
            size_t di = (static_cast<size_t>(y) * ow + x) * 4;
            out.pixels[di + 0] = px[0];
            out.pixels[di + 1] = px[1];
            out.pixels[di + 2] = px[2];
            out.pixels[di + 3] = 255;
        }
    }
    return out;
}

ImageBGRA rotate_90_cw(const ImageBGRA& src) {
    ImageBGRA out;
    if (src.width <= 0 || src.height <= 0) return out;
    out.width = src.height;
    out.height = src.width;
    out.pixels.resize(src.pixels.size());
    for (int y = 0; y < src.height; ++y) {
        for (int x = 0; x < src.width; ++x) {
            int dx = src.height - 1 - y;
            int dy = x;
            size_t si = (static_cast<size_t>(y) * src.width + x) * 4;
            size_t di = (static_cast<size_t>(dy) * out.width + dx) * 4;
            out.pixels[di + 0] = src.pixels[si + 0];
            out.pixels[di + 1] = src.pixels[si + 1];
            out.pixels[di + 2] = src.pixels[si + 2];
            out.pixels[di + 3] = 255;
        }
    }
    return out;
}

ImageBGRA rotate_90_ccw(const ImageBGRA& src) {
    ImageBGRA out;
    if (src.width <= 0 || src.height <= 0) return out;
    out.width = src.height;
    out.height = src.width;
    out.pixels.resize(src.pixels.size());
    for (int y = 0; y < src.height; ++y) {
        for (int x = 0; x < src.width; ++x) {
            int dx = y;
            int dy = src.width - 1 - x;
            size_t si = (static_cast<size_t>(y) * src.width + x) * 4;
            size_t di = (static_cast<size_t>(dy) * out.width + dx) * 4;
            out.pixels[di + 0] = src.pixels[si + 0];
            out.pixels[di + 1] = src.pixels[si + 1];
            out.pixels[di + 2] = src.pixels[si + 2];
            out.pixels[di + 3] = 255;
        }
    }
    return out;
}

void bgra_to_nchw_padded_f32(
    const ImageBGRA& src, int resized_w, int resized_h, int tensor_w, int tensor_h, float* dst_nchw) {
    size_t plane = static_cast<size_t>(tensor_w) * static_cast<size_t>(tensor_h);
    std::memset(dst_nchw, 0, plane * 3 * sizeof(float));
    if (src.width <= 0 || src.height <= 0 || resized_w <= 0 || resized_h <= 0) return;

    ImageBGRA res = (src.width == resized_w && src.height == resized_h)
                        ? src
                        : resize_bilinear_bgra(src, resized_w, resized_h);
    int cw = std::min(resized_w, tensor_w);
    int ch = std::min(resized_h, tensor_h);
    for (int y = 0; y < ch; ++y) {
        for (int x = 0; x < cw; ++x) {
            size_t si = (static_cast<size_t>(y) * res.width + x) * 4;
            size_t di = static_cast<size_t>(y) * tensor_w + x;
            // BGR order (matching cv2 BGR / MeikiOCR training!) normalized to [0..1]
            dst_nchw[0 * plane + di] = static_cast<float>(res.pixels[si + 0]) / 255.0f;
            dst_nchw[1 * plane + di] = static_cast<float>(res.pixels[si + 1]) / 255.0f;
            dst_nchw[2 * plane + di] = static_cast<float>(res.pixels[si + 2]) / 255.0f;
        }
    }
}

} // namespace yomi::img
