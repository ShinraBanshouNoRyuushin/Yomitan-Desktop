// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "image_utils.hpp"
#include "ocr_word_matcher.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <queue>
#include <vector>

namespace yomi::img {

struct GlyphOutlineBitmap {
    int screen_left = 0;
    int screen_top = 0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> mask; // 1 = crisp 1px red outline pixel, 0 = transparent
};

// Pinnacle-grade stroke-hugging outer contour extractor for horizontal & vertical Japanese text:
// 1. Gutter-aware median background + MAD noise-floor estimation (rejects JPEG ringing, gradients & screentones).
// 2. Per-character adaptive Otsu contrast thresholding clamped above the measured background noise floor.
// 3. Morphological despeckling (drops 1-2px noise confetti) & 1px anti-alias pinhole closing.
// 4. Column/row-bounded connected-component ownership with anti-bleed border/frame rejection.
// 5. Razor-crisp 1px 4-connected outer stroke contour (zero rectangular fallback, zero jagged lumps).
inline GlyphOutlineBitmap extract_glyph_outline_mask(
    const ImageBGRA& roi_img,
    int roi_left,
    int roi_top,
    const std::vector<yomi::ocr::GlyphSpanBox>& screen_boxes,
    int outline_thickness = 1) {
    GlyphOutlineBitmap out;
    if (screen_boxes.empty() || roi_img.width <= 0 || roi_img.height <= 0 || roi_img.pixels.empty()) {
        return out;
    }

    // Detect if boxes are arranged vertically (multi-box vertical column or tall single box)
    bool is_vertical_layout = false;
    if (screen_boxes.size() >= 2) {
        double dx = std::abs(screen_boxes.back().x - screen_boxes.front().x);
        double dy = std::abs(screen_boxes.back().y - screen_boxes.front().y);
        is_vertical_layout = (dy > dx * 1.35);
    } else {
        is_vertical_layout = (screen_boxes[0].height > screen_boxes[0].width * 1.15);
    }

    const int cc_pad_x = is_vertical_layout ? 5 : 9;
    const int cc_pad_y = is_vertical_layout ? 11 : 5;
    const int pad = std::clamp(outline_thickness, 1, 2) + std::max(cc_pad_x, cc_pad_y) + 2;

    double min_x = 1e9, min_y = 1e9, max_x = -1e9, max_y = -1e9;
    for (const auto& b : screen_boxes) {
        min_x = std::min(min_x, b.x);
        min_y = std::min(min_y, b.y);
        max_x = std::max(max_x, b.x + b.width);
        max_y = std::max(max_y, b.y + b.height);
    }

    out.screen_left = static_cast<int>(std::floor(min_x)) - pad;
    out.screen_top = static_cast<int>(std::floor(min_y)) - pad;
    out.width = std::max(8, static_cast<int>(std::ceil(max_x - min_x)) + pad * 2);
    out.height = std::max(8, static_cast<int>(std::ceil(max_y - min_y)) + pad * 2);
    out.mask.assign(static_cast<size_t>(out.width) * static_cast<size_t>(out.height), 0);

    std::vector<uint8_t> fg(static_cast<size_t>(out.width) * static_cast<size_t>(out.height), 0);
    size_t fg_count = 0;

    auto sample_rgb = [&](int rx, int ry, int& r, int& g, int& b) {
        int cx = std::clamp(rx, 0, roi_img.width - 1);
        int cy = std::clamp(ry, 0, roi_img.height - 1);
        size_t idx = (static_cast<size_t>(cy) * static_cast<size_t>(roi_img.width) + static_cast<size_t>(cx)) * 4;
        b = roi_img.pixels[idx];
        g = roi_img.pixels[idx + 1];
        r = roi_img.pixels[idx + 2];
    };

    auto color_dist = [](int r, int g, int b, int bg_r, int bg_g, int bg_b) -> float {
        int dr = std::abs(r - bg_r);
        int dg = std::abs(g - bg_g);
        int db = std::abs(b - bg_b);
        float max_c = static_cast<float>(std::max({dr, dg, db}));
        float rms_luma = std::sqrt(0.299f * dr * dr + 0.587f * dg * dg + 0.114f * db * db);
        return 0.50f * max_c + 0.50f * rms_luma;
    };

    auto median_int = [](std::vector<int>& v) -> int {
        size_t mid = v.size() / 2;
        std::nth_element(v.begin(), v.begin() + mid, v.end());
        return v[mid];
    };

    auto median_float = [](std::vector<float>& v) -> float {
        size_t mid = v.size() / 2;
        std::nth_element(v.begin(), v.begin() + mid, v.end());
        return v[mid];
    };

    for (const auto& box : screen_boxes) {
        int bx0 = std::max(0, static_cast<int>(std::floor(box.x)) - roi_left);
        int by0 = std::max(0, static_cast<int>(std::floor(box.y)) - roi_top);
        int bx1 = std::min(roi_img.width - 1, static_cast<int>(std::ceil(box.x + box.width)) - roi_left);
        int by1 = std::min(roi_img.height - 1, static_cast<int>(std::ceil(box.y + box.height)) - roi_top);
        if (bx1 <= bx0 || by1 <= by0) continue;

        int box_w = bx1 - bx0 + 1;
        int box_h = by1 - by0 + 1;
        int box_area = std::max(1, box_w * box_h);

        // Expanded local search window for connected-component stroke completion (column/row bounded)
        int ex_x = is_vertical_layout ? std::min(5, std::max(2, box_w / 8)) : std::min(9, std::max(3, box_w / 4));
        int ex_y = is_vertical_layout ? std::min(11, std::max(4, box_h / 4)) : std::min(5, std::max(2, box_h / 8));
        int sx0 = std::max(0, bx0 - ex_x);
        int sy0 = std::max(0, by0 - ex_y);
        int sx1 = std::min(roi_img.width - 1, bx1 + ex_x);
        int sy1 = std::min(roi_img.height - 1, by1 + ex_y);

        // Gutter-aware background sampling (2px ring in pure gutter directions + corners)
        std::vector<int> br, bg, bb;
        std::vector<std::pair<int, int>> gutter_pts;
        auto push_bg = [&](int x, int y) {
            int r, g, b;
            sample_rgb(x, y, r, g, b);
            br.push_back(r);
            bg.push_back(g);
            bb.push_back(b);
            gutter_pts.emplace_back(x, y);
        };
        if (is_vertical_layout) {
            for (int off : {2, 4}) {
                int gx_l = std::max(0, bx0 - off);
                int gx_r = std::min(roi_img.width - 1, bx1 + off);
                for (int y = by0; y <= by1; ++y) { push_bg(gx_l, y); push_bg(gx_r, y); }
            }
        } else {
            for (int off : {2, 4}) {
                int gy_t = std::max(0, by0 - off);
                int gy_b = std::min(roi_img.height - 1, by1 + off);
                for (int x = bx0; x <= bx1; ++x) { push_bg(x, gy_t); push_bg(x, gy_b); }
            }
        }
        if (br.empty()) continue;

        int bg_r = median_int(br);
        int bg_g = median_int(bg);
        int bg_b = median_int(bb);

        // Compute background noise floor (MAD) so JPEG ringing / anime texture never triggers false strokes
        std::vector<float> bg_devs;
        bg_devs.reserve(gutter_pts.size());
        for (const auto& pt : gutter_pts) {
            int r, g, b;
            sample_rgb(pt.first, pt.second, r, g, b);
            bg_devs.push_back(color_dist(r, g, b, bg_r, bg_g, bg_b));
        }
        float bg_mad = bg_devs.empty() ? 0.0f : median_float(bg_devs);

        int sw = sx1 - sx0 + 1;
        int sh = sy1 - sy0 + 1;
        std::vector<float> dists(static_cast<size_t>(sw) * static_cast<size_t>(sh), 0.0f);
        float max_dist = 0.0f;
        int hist[256] = {0};
        int hist_total = 0;

        for (int y = sy0; y <= sy1; ++y) {
            for (int x = sx0; x <= sx1; ++x) {
                int r, g, b;
                sample_rgb(x, y, r, g, b);
                float d = color_dist(r, g, b, bg_r, bg_g, bg_b);
                dists[static_cast<size_t>(y - sy0) * static_cast<size_t>(sw) + static_cast<size_t>(x - sx0)] = d;
                if (x >= bx0 && x <= bx1 && y >= by0 && y <= by1) {
                    if (d > max_dist) max_dist = d;
                    int bin_idx = std::clamp(static_cast<int>(std::round(d)), 0, 255);
                    ++hist[bin_idx];
                    ++hist_total;
                }
            }
        }

        float noise_floor = std::clamp(bg_mad * 2.4f + 22.0f, 26.0f, 92.0f);
        if (max_dist < std::max(28.0f, noise_floor + 8.0f)) continue;

        // Local Otsu threshold on distance histogram inside [bx0..bx1, by0..by1]
        float otsu_thr = max_dist * 0.42f;
        if (hist_total >= 16) {
            double total_sum = 0.0;
            for (int i = 0; i < 256; ++i) total_sum += static_cast<double>(i) * hist[i];
            double wB = 0.0, sumB = 0.0, best_var = -1.0;
            int best_t = static_cast<int>(otsu_thr);
            for (int t = 1; t < 255; ++t) {
                wB += hist[t - 1];
                if (wB <= 0.0) continue;
                double wF = static_cast<double>(hist_total) - wB;
                if (wF <= 0.0) break;
                sumB += static_cast<double>(t - 1) * hist[t - 1];
                double mB = sumB / wB;
                double mF = (total_sum - sumB) / wF;
                double between = wB * wF * (mB - mF) * (mB - mF);
                if (between > best_var) {
                    best_var = between;
                    best_t = t;
                }
            }
            otsu_thr = static_cast<float>(best_t);
        }

        float thr = std::clamp(otsu_thr, noise_floor, std::max(noise_floor, max_dist * 0.62f));
        std::vector<uint8_t> bin(static_cast<size_t>(sw) * static_cast<size_t>(sh), 0);
        for (size_t i = 0; i < dists.size(); ++i) {
            if (dists[i] >= thr) bin[i] = 1;
        }

        // Morphological cleanup: drop isolated 1-pixel noise confetti & close 1-pixel anti-alias pinholes
        std::vector<uint8_t> clean = bin;
        for (int ly = 1; ly + 1 < sh; ++ly) {
            for (int lx = 1; lx + 1 < sw; ++lx) {
                int idx = ly * sw + lx;
                int nb = bin[(ly - 1) * sw + (lx - 1)] + bin[(ly - 1) * sw + lx] + bin[(ly - 1) * sw + (lx + 1)] +
                         bin[ly * sw + (lx - 1)]                                 + bin[ly * sw + (lx + 1)] +
                         bin[(ly + 1) * sw + (lx - 1)] + bin[(ly + 1) * sw + lx] + bin[(ly + 1) * sw + (lx + 1)];
                if (bin[idx] && nb <= 1) clean[idx] = 0;
                else if (!bin[idx] && nb >= 7) clean[idx] = 1;
            }
        }
        bin.swap(clean);

        // Connected-component ownership test + anti-bleed panel-border rejection
        std::vector<uint8_t> visited(bin.size(), 0);
        std::vector<int> comp_pts;
        std::queue<int> q;
        for (int ly = 0; ly < sh; ++ly) {
            for (int lx = 0; lx < sw; ++lx) {
                int start_idx = ly * sw + lx;
                if (!bin[start_idx] || visited[start_idx]) continue;

                comp_pts.clear();
                visited[start_idx] = 1;
                q.push(start_idx);
                int in_box = 0;
                double sum_x = 0.0, sum_y = 0.0;
                bool touches_left = false, touches_right = false, touches_top = false, touches_bottom = false;

                while (!q.empty()) {
                    int cur = q.front();
                    q.pop();
                    comp_pts.push_back(cur);
                    int cy = cur / sw;
                    int cx = cur % sw;
                    if (cx == 0) touches_left = true;
                    if (cx == sw - 1) touches_right = true;
                    if (cy == 0) touches_top = true;
                    if (cy == sh - 1) touches_bottom = true;
                    int rx = sx0 + cx;
                    int ry = sy0 + cy;
                    sum_x += rx;
                    sum_y += ry;
                    if (rx >= bx0 && rx <= bx1 && ry >= by0 && ry <= by1) ++in_box;

                    for (int dy = -1; dy <= 1; ++dy) {
                        int ny = cy + dy;
                        if (ny < 0 || ny >= sh) continue;
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (dx == 0 && dy == 0) continue;
                            int nx = cx + dx;
                            if (nx < 0 || nx >= sw) continue;
                            int nidx = ny * sw + nx;
                            if (bin[nidx] && !visited[nidx]) {
                                visited[nidx] = 1;
                                q.push(nidx);
                            }
                        }
                    }
                }

                if (comp_pts.size() < 3 || in_box == 0) continue;
                // Anti-bleed guard: reject giant background patches or panel borders spanning both outer window edges
                if (static_cast<int>(comp_pts.size()) > static_cast<int>(box_area * 1.65)) continue;
                if ((touches_left && touches_right) && (touches_top && touches_bottom)) continue;

                double mean_x = sum_x / static_cast<double>(comp_pts.size());
                double mean_y = sum_y / static_cast<double>(comp_pts.size());
                bool centroid_in = (mean_x >= bx0 - 1.5 && mean_x <= bx1 + 1.5 &&
                                    mean_y >= by0 - 1.5 && mean_y <= by1 + 1.5);
                double frac_in = static_cast<double>(in_box) / static_cast<double>(comp_pts.size());
                if (!centroid_in && frac_in < 0.42) continue;

                for (int idx : comp_pts) {
                    int cy = idx / sw;
                    int cx = idx % sw;
                    int ox = (roi_left + sx0 + cx) - out.screen_left;
                    int oy = (roi_top + sy0 + cy) - out.screen_top;
                    if (ox >= 0 && ox < out.width && oy >= 0 && oy < out.height) {
                        size_t oidx = static_cast<size_t>(oy) * static_cast<size_t>(out.width) + static_cast<size_t>(ox);
                        if (!fg[oidx]) {
                            fg[oidx] = 1;
                            ++fg_count;
                        }
                    }
                }
            }
        }
    }

    // Razor-crisp 1px 4-connected stroke-hugging outer contour (zero jagged diagonal lumps, zero rectangular fallback!)
    if (fg_count >= 4) {
        const int r = std::clamp(outline_thickness, 1, 2);
        const int r2 = (r == 1) ? 1 : 4; // r=1 -> pure 4-connected 1px hairline contour!
        for (int y = 0; y < out.height; ++y) {
            for (int x = 0; x < out.width; ++x) {
                size_t idx = static_cast<size_t>(y) * static_cast<size_t>(out.width) + static_cast<size_t>(x);
                if (fg[idx]) continue;
                bool near_fg = false;
                for (int dy = -r; dy <= r && !near_fg; ++dy) {
                    int ny = y + dy;
                    if (ny < 0 || ny >= out.height) continue;
                    for (int dx = -r; dx <= r; ++dx) {
                        if (dx * dx + dy * dy > r2) continue;
                        int nx = x + dx;
                        if (nx < 0 || nx >= out.width) continue;
                        if (fg[static_cast<size_t>(ny) * static_cast<size_t>(out.width) + static_cast<size_t>(nx)]) {
                            near_fg = true;
                            break;
                        }
                    }
                }
                if (near_fg) out.mask[idx] = 1;
            }
        }
    }

    return out;
}

} // namespace yomi::img
