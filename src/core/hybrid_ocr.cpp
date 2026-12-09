// SPDX-License-Identifier: GPL-3.0-or-later
#include "hybrid_ocr.hpp"
#include "japanese.hpp"
#include "logger.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>

namespace yomi::ocr {

namespace {

std::string strip_whitespace_utf8(const std::string& s) {
    auto cps = utf8::decode(s);
    std::string out;
    out.reserve(s.size());
    for (char32_t cp : cps) {
        if (cp == U' ' || cp == U'\t' || cp == U'\r' || cp == U'\n' || cp == U'\u3000') continue;
        out.append(utf8::encode_one(cp));
    }
    return out;
}

bool is_ja_or_cjk_punct(char32_t cp) {
    if (ja::is_codepoint_japanese(cp)) return true;
    return cp == U'。' || cp == U'、' || cp == U'「' || cp == U'」' || cp == U'『' || cp == U'』' ||
           cp == U'ー' || cp == U'・' || cp == U'！' || cp == U'？' || cp == U'（' || cp == U'）' ||
           cp == U'〜' || cp == U'…';
}

double box_iou(const DetBox& a, const DetBox& b) {
    int ix1 = std::max(a.x1, b.x1);
    int iy1 = std::max(a.y1, b.y1);
    int ix2 = std::min(a.x2, b.x2);
    int iy2 = std::min(a.y2, b.y2);
    if (ix2 <= ix1 || iy2 <= iy1) return 0.0;
    double inter = static_cast<double>(ix2 - ix1) * (iy2 - iy1);
    double aa = static_cast<double>(a.x2 - a.x1) * (a.y2 - a.y1);
    double ba = static_cast<double>(b.x2 - b.x1) * (b.y2 - b.y1);
    double uni = aa + ba - inter;
    return (uni > 0.0) ? (inter / uni) : 0.0;
}

double point_to_box_dist(double px, double py, const DetBox& b) {
    double dx = 0.0;
    if (px < b.x1) dx = b.x1 - px;
    else if (px > b.x2) dx = px - b.x2;
    double dy = 0.0;
    if (py < b.y1) dy = b.y1 - py;
    else if (py > b.y2) dy = py - b.y2;
    return std::hypot(dx, dy);
}

core::OcrLine build_projected_line(
    const std::string& text,
    int x1, int y1, int w, int h,
    bool is_vertical,
    float conf) {
    core::OcrLine line;
    line.text = text;
    auto cps = utf8::decode(text);
    if (cps.empty()) return line;
    const size_t n = cps.size();
    line.words.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        core::OcrToken tok;
        tok.text = utf8::encode_one(cps[i]);
        tok.confidence = conf;
        if (!is_vertical) {
            double step = static_cast<double>(std::max(4, w)) / static_cast<double>(n);
            tok.x = x1 + i * step;
            tok.y = y1;
            tok.width = std::max(2.0, step);
            tok.height = std::max(4.0, static_cast<double>(h));
        } else {
            double step = static_cast<double>(std::max(4, h)) / static_cast<double>(n);
            tok.x = x1;
            tok.y = y1 + i * step;
            tok.width = std::max(4.0, static_cast<double>(w));
            tok.height = std::max(2.0, step);
        }
        line.words.push_back(std::move(tok));
    }
    return line;
}

} // namespace

double normalized_char_similarity(const std::string& a, const std::string& b) {
    auto ca = utf8::decode(strip_whitespace_utf8(a));
    auto cb = utf8::decode(strip_whitespace_utf8(b));
    if (ca.empty() && cb.empty()) return 1.0;
    if (ca.empty() || cb.empty()) return 0.0;
    const size_t n = ca.size();
    const size_t m = cb.size();
    std::vector<size_t> prev(m + 1), cur(m + 1);
    std::iota(prev.begin(), prev.end(), 0);
    for (size_t i = 1; i <= n; ++i) {
        cur[0] = i;
        for (size_t j = 1; j <= m; ++j) {
            size_t cost = (ca[i - 1] == cb[j - 1]) ? 0 : 1;
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost});
        }
        std::swap(prev, cur);
    }
    size_t max_len = std::max(n, m);
    return 1.0 - (static_cast<double>(prev[m]) / static_cast<double>(max_len));
}

double japanese_script_density(const std::string& utf8_text) {
    auto cps = utf8::decode(strip_whitespace_utf8(utf8_text));
    if (cps.empty()) return 0.0;
    size_t ja_cnt = 0;
    for (char32_t cp : cps) {
        if (is_ja_or_cjk_punct(cp)) ++ja_cnt;
    }
    return static_cast<double>(ja_cnt) / static_cast<double>(cps.size());
}

HybridConsensusResult fuse_model_candidates(
    const std::vector<ModelCandidate>& cands,
    int box_x1, int box_y1, int box_w, int box_h,
    bool is_vertical,
    bool block_english) {
    HybridConsensusResult out;
    if (cands.empty()) return out;

    // Filter out empty or non-Japanese gibberish candidates when block_english is enabled
    std::vector<const ModelCandidate*> valid;
    for (const auto& c : cands) {
        std::string stripped = strip_whitespace_utf8(c.text);
        if (stripped.empty()) continue;
        if (block_english && !ja::is_string_partially_japanese(stripped)) continue;
        valid.push_back(&c);
    }
    if (valid.empty()) return out;

    double best_score = -1e9;
    size_t best_idx = 0;
    std::vector<std::string> best_supporters;

    for (size_t i = 0; i < valid.size(); ++i) {
        const auto& ci = *valid[i];
        double ja_dens = japanese_script_density(ci.text);
        double conf = std::clamp(static_cast<double>(ci.avg_conf), 0.0, 1.0);

        // Compute cross-model peer agreement
        double max_peer_sim = 0.0;
        int agree_count = 0;
        std::vector<std::string> supporters = {ci.engine};
        for (size_t j = 0; j < valid.size(); ++j) {
            if (i == j) continue;
            double sim = normalized_char_similarity(ci.text, valid[j]->text);
            if (sim > max_peer_sim) max_peer_sim = sim;
            if (sim >= 0.80) {
                ++agree_count;
                supporters.push_back(valid[j]->engine);
            }
        }

        // Context-aware engine prior based on empirical benchmarks
        double prior = 0.0;
        if (is_vertical || ci.aspect_ratio < 2.2f) {
            // Vertical columns & compact manga/anime boxes: NDLOCR-Lite v2 + Manga-OCR INT8 + PP-OCRv6 lead
            if (ci.engine == "NDLOCR-v2") prior = 0.10;
            else if (ci.engine == "Manga-OCR") prior = 0.10;
            else if (ci.engine == "PP-OCRv6") prior = 0.08;
            else if (ci.engine == "MeikiOCR") prior = 0.05;
            else if (ci.engine == "PP-OCRv4") prior = 0.04;
            else prior = 0.01;
        } else {
            // Standard & wide horizontal lines: PP-OCRv6 medium (34.5M) leads, backed by NDLOCR-v2 & PP-OCRv4
            if (ci.engine == "PP-OCRv6") prior = 0.11;
            else if (ci.engine == "NDLOCR-v2") prior = 0.07;
            else if (ci.engine == "PP-OCRv4") prior = 0.06;
            else if (ci.engine == "MeikiOCR") prior = 0.05;
            else if (ci.engine == "Manga-OCR") {
                prior = (ci.aspect_ratio > 6.5f) ? -0.06 : 0.03;
            } else {
                prior = 0.02;
            }
        }

        // Majority consensus boost when 2+ independent neural models agree!
        double consensus_boost = (agree_count >= 2) ? 0.30 : (agree_count == 1 ? 0.20 : 0.0);
        double score = 0.38 * conf + 0.32 * ja_dens + 0.30 * max_peer_sim + prior + consensus_boost;

        if (score > best_score) {
            best_score = score;
            best_idx = i;
            best_supporters = std::move(supporters);
        }
    }

    const auto& winner = *valid[best_idx];
    out.ok = true;
    out.text = winner.text;
    out.fused_score = static_cast<float>(best_score);

    // Format active ensemble attribution
    std::string engines_str;
    for (size_t k = 0; k < best_supporters.size(); ++k) {
        if (k > 0) engines_str += " + ";
        engines_str += best_supporters[k];
    }
    out.winning_engines = (best_supporters.size() > 1)
        ? ("Hybrid [" + engines_str + "]")
        : ("Hybrid (" + engines_str + ")");

    // Pinpoint per-character bounding box alignment:
    // ALWAYS prefer MeikiOCR's pixel-exact 2D glyph boxes when they align with the winning text!
    size_t win_cp_count = utf8::char_count(winner.text);
    bool aligned = false;
    for (const auto* peer : valid) {
        if (peer->engine == "MeikiOCR" && peer->line.words.size() >= win_cp_count &&
            peer->line.words.size() <= win_cp_count + 1) {
            // Match exact prefix if MeikiOCR added a tiny trailing punctuation dot
            out.line.text = winner.text;
            out.line.words.clear();
            auto cps = utf8::decode(winner.text);
            for (size_t k = 0; k < cps.size(); ++k) {
                auto tok = peer->line.words[k];
                tok.text = utf8::encode_one(cps[k]);
                out.line.words.push_back(std::move(tok));
            }
            aligned = true;
            break;
        }
    }
    if (!aligned && !winner.line.words.empty() && winner.line.words.size() == win_cp_count) {
        out.line = winner.line;
        aligned = true;
    }
    if (!aligned) {
        for (const auto* peer : valid) {
            if (!peer->line.words.empty() && peer->line.words.size() == win_cp_count) {
                out.line = peer->line;
                out.line.text = winner.text;
                auto cps = utf8::decode(winner.text);
                for (size_t k = 0; k < cps.size() && k < out.line.words.size(); ++k) {
                    out.line.words[k].text = utf8::encode_one(cps[k]);
                }
                aligned = true;
                break;
            }
        }
    }
    if (!aligned) {
        out.line = build_projected_line(winner.text, box_x1, box_y1, box_w, box_h, is_vertical, winner.avg_conf);
    }
    return out;
}

HybridOcrEngine::HybridOcrEngine(std::filesystem::path data_dir)
    : data_dir_(std::move(data_dir)),
      ppocr6_(std::make_unique<PpOcrV4Japan>(data_dir_, "ppocr_v6_det.onnx", "ppocr_v6_rec.onnx", "ppocr_v6_dict.txt", "PPOCR_V6")),
      ndlocr2_(std::make_unique<NdlOcrV2Parseq>(data_dir_)),
      ppocr_(std::make_unique<PpOcrV4Japan>(data_dir_)),
      meiki_(std::make_unique<NeuralMeikiOcr>(data_dir_)),
      manga_(std::make_unique<MangaOcrInt8>(data_dir_)),
      winrt_(std::make_unique<WinRtJapaneseOcr>()) {}


void HybridOcrEngine::warmup_all() {
    std::lock_guard<std::mutex> lk(mu_);
    if (ppocr6_) (void)ppocr6_->is_available();
    if (ndlocr2_) (void)ndlocr2_->is_available();
    if (ppocr_) (void)ppocr_->is_available();
    if (meiki_) (void)meiki_->is_available();
    if (manga_) (void)manga_->is_available();
    YOMI_INFO("HYBRID_OCR", "Background async warmup complete — all 5 offline ONNX engines (PP-OCRv6 + NDLOCR-v2 + PP-OCRv4 + MeikiOCR + Manga-OCR) hot in RAM!");
}

HybridModelStatus HybridOcrEngine::inspect_all_models(const std::filesystem::path& data_dir) {
    HybridModelStatus st;
    auto m_st = NeuralMeikiOcr::inspect_models(data_dir);
    auto p6_st = PpOcrV4Japan::inspect_models(data_dir, "ppocr_v6_det.onnx", "ppocr_v6_rec.onnx", "ppocr_v6_dict.txt");
    auto ndl_st = NdlOcrV2Parseq::inspect_models(data_dir);
    auto p_st = PpOcrV4Japan::inspect_models(data_dir);
    auto g_st = MangaOcrInt8::inspect_models(data_dir);

    st.ort_dll_ready = m_st.dll_present || p6_st.dll_present || ndl_st.dll_present || p_st.dll_present || g_st.dll_present;
    st.meiki_ready = m_st.ready;
    st.ppocr6_ready = p6_st.ready;
    st.ndlocr2_ready = ndl_st.ready;
    st.ppocr_ready = p_st.ready;
    st.manga_ready = g_st.ready;
    st.winrt_ready = true;
    st.installed_neural_count = (st.ppocr6_ready ? 1 : 0) + (st.ndlocr2_ready ? 1 : 0) +
                                (st.ppocr_ready ? 1 : 0) + (st.meiki_ready ? 1 : 0) + (st.manga_ready ? 1 : 0);

    // Sum unique model files in data/models without double-counting onnxruntime.dll
    std::error_code ec;
    auto mdir = data_dir / "models";
    if (std::filesystem::exists(mdir, ec)) {
        for (const auto& ent : std::filesystem::directory_iterator(mdir, ec)) {
            if (ent.is_regular_file(ec)) st.total_bytes += ent.file_size(ec);
        }
    }
    return st;
}

HybridScanOutput HybridOcrEngine::recognize_under_cursor(
    const img::ImageBGRA& roi_bgra,
    double local_cx,
    double local_cy,
    const std::string& mode,
    bool block_english,
    const DetBox* exclude_roi_rect) {
    HybridScanOutput out;
    if (roi_bgra.width <= 4 || roi_bgra.height <= 4) return out;

    std::lock_guard<std::mutex> lk(mu_);

    // Single-engine explicit modes
    if (mode == "winrt") {
        auto wr = winrt_->recognize_bgra(roi_bgra);
        if (wr.ok && !wr.lines.empty()) {
            out.ok = true;
            out.full_text = std::move(wr.full_text);
            out.lines = std::move(wr.lines);
            out.engine_label = "WinRT OCR";
        }
        return out;
    }
    if (mode == "meiki") {
        auto mr = meiki_->recognize_bgra(roi_bgra, 0.38f, 0.30f);
        if (mr.ok && !mr.lines.empty()) {
            out.ok = true;
            out.full_text = std::move(mr.full_text);
            out.lines = std::move(mr.lines);
            out.engine_label = "MeikiOCR";
        }
        return out;
    }
    if ((mode == "ppocr6" || mode == "ppocr5")) {
        auto pr = ppocr6_->recognize_bgra(roi_bgra, 0.30f, 0.50f);
        if (pr.ok && !pr.lines.empty()) {
            out.ok = true;
            out.full_text = std::move(pr.full_text);
            out.lines = std::move(pr.lines);
            out.engine_label = "PP-OCRv6";
        }
        return out;
    }
    if (mode == "ppocr") {
        auto pr = ppocr_->recognize_bgra(roi_bgra, 0.30f, 0.50f);
        if (pr.ok && !pr.lines.empty()) {
            out.ok = true;
            out.full_text = std::move(pr.full_text);
            out.lines = std::move(pr.lines);
            out.engine_label = "PP-OCRv4-Japan";
        }
        return out;
    }
    if (mode == "manga") {
        // Detect target box near cursor using PP-OCRv4 or MeikiOCR, else tight cursor crop
        auto boxes = ppocr_->is_available() ? ppocr_->detect_boxes(roi_bgra, 0.30f, 0.45f) : std::vector<DetBox>{};
        if (boxes.empty() && meiki_->is_available()) boxes = meiki_->detect_boxes(roi_bgra, 0.35f);
        DetBox target{
            std::max(0, static_cast<int>(local_cx) - 110),
            std::max(0, static_cast<int>(local_cy) - 55),
            std::min(roi_bgra.width, static_cast<int>(local_cx) + 110),
            std::min(roi_bgra.height, static_cast<int>(local_cy) + 55),
            1.0f
        };
        double best_d = 1e9;
        for (const auto& b : boxes) {
            double d = point_to_box_dist(local_cx, local_cy, b);
            if (d < best_d && d <= 48.0) { best_d = d; target = b; }
        }
        auto crop = img::crop_bgra(roi_bgra, target.x1, target.y1, target.x2 - target.x1, target.y2 - target.y1);
        std::string txt;
        float conf = 0.0f;
        if (manga_->recognize_crop(crop, txt, conf) && (!block_english || ja::is_string_partially_japanese(txt))) {
            bool is_vert = (crop.height > crop.width);
            out.ok = true;
            out.full_text = txt;
            out.lines.push_back(build_projected_line(txt, target.x1, target.y1, crop.width, crop.height, is_vert, conf));
            out.engine_label = "Manga-OCR INT8";
        }
        return out;
    }

    // === TRUE HYBRID MULTI-MODEL NEURAL ENSEMBLE ("hybrid" / "auto") ===
    // Step 1: Fast-Path Detection (MeikiOCR Det handles BOTH horizontal lines & vertical manga columns in ~45ms!)
    std::vector<DetBox> raw_boxes;
    if (meiki_->is_available()) {
        auto mb = meiki_->detect_boxes(roi_bgra, 0.35f);
        raw_boxes.insert(raw_boxes.end(), mb.begin(), mb.end());
    }
    // Only invoke PP-OCRv5/v4 DBNet if MeikiOCR found no box near the cursor (saves ~80ms per scan!)
    bool has_near_cursor = false;
    for (const auto& b : raw_boxes) {
        if (point_to_box_dist(local_cx, local_cy, b) <= 45.0) { has_near_cursor = true; break; }
    }
    if (!has_near_cursor) {
        if (ppocr6_->is_available()) {
            auto p5b = ppocr6_->detect_boxes(roi_bgra, 0.30f, 0.48f);
            raw_boxes.insert(raw_boxes.end(), p5b.begin(), p5b.end());
        } else if (ppocr_->is_available()) {
            auto pb = ppocr_->detect_boxes(roi_bgra, 0.30f, 0.48f);
            raw_boxes.insert(raw_boxes.end(), pb.begin(), pb.end());
        }
    }
    std::vector<DetBox> all_boxes;
    for (const auto& b : raw_boxes) {
        int bw = b.x2 - b.x1, bh = b.y2 - b.y1;
        bool b_vert = (bh > bw * 1.15);
        bool merged = false;
        for (auto& ex : all_boxes) {
            int exw = ex.x2 - ex.x1, exh = ex.y2 - ex.y1;
            bool ex_vert = (exh > exw * 1.15);
            // CRITICAL FIX: NEVER merge vertical columns horizontally!
            if (b_vert || ex_vert) {
                if (box_iou(ex, b) > 0.45) {
                    ex.x1 = std::min(ex.x1, b.x1); ex.y1 = std::min(ex.y1, b.y1);
                    ex.x2 = std::max(ex.x2, b.x2); ex.y2 = std::max(ex.y2, b.y2);
                    ex.conf = std::max(ex.conf, b.conf);
                    merged = true;
                    break;
                }
                continue;
            }
            int oy1 = std::max(ex.y1, b.y1);
            int oy2 = std::min(ex.y2, b.y2);
            int min_h = std::max(1, std::min(exh, bh));
            double v_ov = (oy2 > oy1) ? (static_cast<double>(oy2 - oy1) / min_h) : 0.0;
            int h_gap = std::max(b.x1 - ex.x2, ex.x1 - b.x2);
            // Only merge horizontally-adjacent boxes when BOTH are horizontal lines
            if (box_iou(ex, b) > 0.35 || (v_ov > 0.55 && h_gap <= static_cast<int>(min_h * 0.55))) {
                ex.x1 = std::min(ex.x1, b.x1);
                ex.y1 = std::min(ex.y1, b.y1);
                ex.x2 = std::max(ex.x2, b.x2);
                ex.y2 = std::max(ex.y2, b.y2);
                ex.conf = std::max(ex.conf, b.conf);
                merged = true;
                break;
            }
        }
        if (!merged) all_boxes.push_back(b);
    }

    // Find the text line box containing or closest to the cursor (skipping any box inside our own visible popup!)
    const DetBox* hit_box = nullptr;
    double best_dist = 42.0;
    for (const auto& b : all_boxes) {
        if (exclude_roi_rect && exclude_roi_rect->x2 > exclude_roi_rect->x1) {
            double bcx = 0.5 * (b.x1 + b.x2);
            double bcy = 0.5 * (b.y1 + b.y2);
            if (bcx >= exclude_roi_rect->x1 && bcx <= exclude_roi_rect->x2 &&
                bcy >= exclude_roi_rect->y1 && bcy <= exclude_roi_rect->y2) {
                continue;
            }
        }
        double d = point_to_box_dist(local_cx, local_cy, b);
        if (d < best_dist) {
            best_dist = d;
            hit_box = &b;
        }
    }

    if (hit_box) {
        int cw = hit_box->x2 - hit_box->x1;
        int ch = hit_box->y2 - hit_box->y1;
        bool is_vert = (ch > cw * 1.15);
        float aspect = static_cast<float>(cw) / static_cast<float>(std::max(1, ch));
        auto crop = img::crop_bgra(roi_bgra, hit_box->x1, hit_box->y1, cw, ch);

        std::vector<ModelCandidate> cands;

        // Fast-Path Vote 1: PP-OCRv5 (horizontal) + MeikiOCR (horizontal or vertical)
        float pp_conf = 0.0f;
        std::string pp_text;
        if (!is_vert && ppocr6_->is_available()) {
            core::OcrLine pl5;
            float p5_conf = 0.0f;
            if (ppocr6_->recognize_line_crop(crop, hit_box->x1, hit_box->y1, pl5, p5_conf)) {
                pp_text = pl5.text;
                pp_conf = p5_conf;
                cands.push_back({"PP-OCRv6", pl5.text, std::move(pl5), p5_conf, false, aspect});
            }
        }

        float mk_conf = 0.0f;
        std::string mk_text;
        if (meiki_->is_available()) {
            core::OcrLine ml;
            if (meiki_->recognize_line_crop(crop, hit_box->x1, hit_box->y1, is_vert, 0.30f, ml, mk_conf)) {
                mk_text = ml.text;
                cands.push_back({"MeikiOCR", ml.text, std::move(ml), mk_conf, is_vert, aspect});
            }
        }

        // Fast-Path Early Exit: if horizontal PP-OCRv5 and MeikiOCR strongly agree, skip PP-OCRv4 & Manga-OCR (~120ms total!)
        bool fast_agreed = (!is_vert && !pp_text.empty() && !mk_text.empty() &&
                            pp_conf >= 0.90f && normalized_char_similarity(pp_text, mk_text) >= 0.88);

        // Vote 2: PP-OCRv4-Japan (only when horizontal fast-path didn't already reach high-confidence consensus)
        if (!is_vert && !fast_agreed && ppocr_->is_available()) {
            core::OcrLine pl;
            float p4_conf = 0.0f;
            if (ppocr_->recognize_line_crop(crop, hit_box->x1, hit_box->y1, pl, p4_conf)) {
                if (pp_text.empty()) { pp_text = pl.text; pp_conf = p4_conf; }
                cands.push_back({"PP-OCRv4", pl.text, std::move(pl), p4_conf, false, aspect});
            }
        }

        // Vote 2B: NDLOCR-Lite v2.0.0 PARSeq (0 MB VRAM) — runs on ALL vertical columns and horizontal disagreements!
        bool need_ndl = is_vert || (!fast_agreed && (cands.empty() || pp_conf < 0.90f ||
            (!pp_text.empty() && !mk_text.empty() && normalized_char_similarity(pp_text, mk_text) < 0.88)));
        if (need_ndl && ndlocr2_->is_available()) {
            std::string ndl_text;
            float ndl_conf = 0.0f;
            if (ndlocr2_->recognize_crop(crop, ndl_text, ndl_conf)) {
                cands.push_back({"NDLOCR-v2", ndl_text, {}, ndl_conf, is_vert, aspect});
            }
        }

        // Also run PP-OCRv6 rotated 90 deg CCW on vertical columns for ultra-strong 4-model vertical consensus!
        if (is_vert && ppocr6_->is_available()) {
            auto rot_crop = img::rotate_90_ccw(crop);
            core::OcrLine pl6v;
            float p6v_conf = 0.0f;
            if (ppocr6_->recognize_line_crop(rot_crop, hit_box->x1, hit_box->y1, pl6v, p6v_conf)) {
                cands.push_back({"PP-OCRv6", pl6v.text, {}, p6v_conf, true, aspect});
            }
        }

        // Vote 3: Manga-OCR INT8 — ALWAYS run on vertical columns, or on horizontal disagreement/low-confidence!
        bool need_manga = is_vert || (!fast_agreed && (cands.empty() || pp_conf < 0.88f ||
            (!pp_text.empty() && !mk_text.empty() && normalized_char_similarity(pp_text, mk_text) < 0.85)));

        if (need_manga && manga_->is_available()) {
            std::string mg_text;
            float mg_conf = 0.0f;
            if (manga_->recognize_crop(crop, mg_text, mg_conf, 48)) {
                cands.push_back({"Manga-OCR", mg_text, {}, mg_conf, is_vert, aspect});
            }
        }

        auto fused = fuse_model_candidates(cands, hit_box->x1, hit_box->y1, cw, ch, is_vert, block_english);
        if (fused.ok) {
            out.ok = true;
            out.full_text = fused.text;
            out.lines.push_back(std::move(fused.line));
            out.engine_label = fused.winning_engines;
            YOMI_TRACE("HYBRID_OCR", "Under-cursor fused (" + out.engine_label + ", score=" +
                       std::to_string(fused.fused_score) + "): \"" + out.full_text + "\"");
            return out;
        }
    }

    // Step 1B (Point 6): Automatic tilted / non-pure vertical & horizontal deskew fallback!
    // If 0-deg detection missed or yielded no high-confidence hit, test compact +/-15 deg & +/-30 deg deskewed crops around cursor.
    {
        float best_tilt_score = 0.78f;
        HybridConsensusResult best_tilt;
        float best_ang = 0.0f;
        const int crop_w = std::min(220, roi_bgra.width);
        const int crop_h = std::min(220, roi_bgra.height);
        static constexpr float kAngles[4] = {-15.0f, 15.0f, -30.0f, 30.0f};
        for (float ang : kAngles) {
            auto deskew = img::extract_rotated_rect_upright(
                roi_bgra, static_cast<float>(local_cx), static_cast<float>(local_cy),
                static_cast<float>(crop_w), static_cast<float>(crop_h), ang, 1.0f);
            if (deskew.width < 16 || deskew.height < 16) continue;
            std::vector<ModelCandidate> tcands;
            if (ndlocr2_->is_available()) {
                std::string nt; float nc = 0.0f;
                if (ndlocr2_->recognize_crop(deskew, nt, nc) && nc >= 0.72f) {
                    tcands.push_back({"NDLOCR-v2", nt, {}, nc, false, 1.0f});
                }
            }
            if (manga_->is_available()) {
                std::string mt; float mc = 0.0f;
                if (manga_->recognize_crop(deskew, mt, mc, 28) && mc >= 0.72f) {
                    tcands.push_back({"Manga-OCR", mt, {}, mc, false, 1.0f});
                }
            }
            if (!tcands.empty()) {
                auto tf = fuse_model_candidates(
                    tcands,
                    std::max(0, static_cast<int>(local_cx) - crop_w / 2),
                    std::max(0, static_cast<int>(local_cy) - crop_h / 2),
                    crop_w, crop_h, false, block_english);
                if (tf.ok && tf.fused_score > best_tilt_score) {
                    best_tilt_score = tf.fused_score;
                    best_tilt = std::move(tf);
                    best_ang = ang;
                }
            }
        }
        if (best_tilt.ok) {
            out.ok = true;
            out.full_text = best_tilt.text;
            out.lines.push_back(std::move(best_tilt.line));
            out.engine_label = best_tilt.winning_engines + " (Auto-Deskew " + std::to_string(static_cast<int>(best_ang)) + "°)";
            YOMI_TRACE("HYBRID_OCR", "Auto-deskew (" + std::to_string(static_cast<int>(best_ang)) + " deg) fused: "" + out.full_text + """);
            return out;
        }
    }

    // Step 2: Fast native WinRT fallback if neural detectors found no box under cursor
    auto wr = winrt_->recognize_bgra(roi_bgra);
    if (wr.ok && !wr.lines.empty()) {
        out.ok = true;
        out.full_text = std::move(wr.full_text);
        out.lines = std::move(wr.lines);
        out.engine_label = "Hybrid (WinRT Fallback)";
        return out;
    }

    return out;
}

HybridScanOutput HybridOcrEngine::recognize_manual_crop(
    const img::ImageBGRA& upright_bgra,
    const std::string& mode,
    bool block_english) {
    HybridScanOutput out;
    if (upright_bgra.width <= 4 || upright_bgra.height <= 4) return out;

    std::lock_guard<std::mutex> lk(mu_);
    const int cw = upright_bgra.width;
    const int ch = upright_bgra.height;
    const bool is_vert = (ch > cw * 1.15);
    const float aspect = static_cast<float>(cw) / static_cast<float>(std::max(1, ch));

    if (mode == "winrt") {
        auto wr = winrt_->recognize_bgra(upright_bgra);
        if (wr.ok && !wr.full_text.empty()) {
            out.ok = true;
            out.full_text = wr.full_text;
            out.lines = std::move(wr.lines);
            out.engine_label = "WinRT Manual";
        }
        return out;
    }
    if (mode == "manga") {
        std::string txt;
        float conf = 0.0f;
        if (manga_->recognize_crop(upright_bgra, txt, conf, 64)) {
            out.ok = true;
            out.full_text = txt;
            out.lines.push_back(build_projected_line(txt, 0, 0, cw, ch, is_vert, conf));
            out.engine_label = "Manga-OCR Manual";
        }
        return out;
    }
    if (mode == "meiki") {
        auto mr = meiki_->recognize_crop_direct(upright_bgra, 0.30f);
        if (mr.ok && !mr.full_text.empty()) {
            out.ok = true;
            out.full_text = mr.full_text;
            out.lines = std::move(mr.lines);
            out.engine_label = "MeikiOCR Manual";
        }
        return out;
    }
    if ((mode == "ppocr6" || mode == "ppocr5")) {
        auto pr = ppocr6_->recognize_bgra(upright_bgra, 0.25f, 0.45f);
        if (pr.ok && !pr.full_text.empty()) {
            out.ok = true;
            out.full_text = pr.full_text;
            out.lines = std::move(pr.lines);
            out.engine_label = "PP-OCRv6 Manual";
            return out;
        }
        core::OcrLine pl;
        float conf = 0.0f;
        if (ppocr6_->recognize_line_crop(upright_bgra, 0, 0, pl, conf)) {
            out.ok = true;
            out.full_text = pl.text;
            out.lines.push_back(std::move(pl));
            out.engine_label = "PP-OCRv6 Direct";
        }
        return out;
    }
    if (mode == "ppocr") {
        auto pr = ppocr_->recognize_bgra(upright_bgra, 0.25f, 0.45f);
        if (pr.ok && !pr.full_text.empty()) {
            out.ok = true;
            out.full_text = pr.full_text;
            out.lines = std::move(pr.lines);
            out.engine_label = "PP-OCRv4 Manual";
            return out;
        }
        core::OcrLine pl;
        float conf = 0.0f;
        if (ppocr_->recognize_line_crop(upright_bgra, 0, 0, pl, conf)) {
            out.ok = true;
            out.full_text = pl.text;
            out.lines.push_back(std::move(pl));
            out.engine_label = "PP-OCRv4 Direct";
        }
        return out;
    }

    // === TRUE 4-MODEL HYBRID ENSEMBLE FOR MANUAL BOX (Shift + M) ===
    std::vector<ModelCandidate> cands;

    // 0. NDLOCR-Lite v2.0.0 PARSeq (Vertical + horizontal Japanese, furigana, handwriting, 0 MB VRAM!)
    if (ndlocr2_->is_available()) {
        std::string ndl_text;
        float ndl_conf = 0.0f;
        if (ndlocr2_->recognize_crop(upright_bgra, ndl_text, ndl_conf)) {
            cands.push_back({"NDLOCR-v2", ndl_text, {}, ndl_conf, is_vert, aspect});
        }
    }

    // 1. Manga-OCR INT8 (King of manga bubbles, stylized anime titles, vertical text!)
    if (manga_->is_available()) {
        std::string mg_text;
        float mg_conf = 0.0f;
        if (manga_->recognize_crop(upright_bgra, mg_text, mg_conf, 64)) {
            cands.push_back({"Manga-OCR", mg_text, {}, mg_conf, is_vert, aspect});
        }
    }

    // 1B. PP-OCRv5 (latest multilingual CJK/Japanese recognizer)
    if (ppocr6_->is_available()) {
        auto pr5 = ppocr6_->recognize_bgra(upright_bgra, 0.25f, 0.45f);
        if (pr5.ok && !pr5.full_text.empty()) {
            core::OcrLine ml5 = pr5.lines.size() == 1 ? pr5.lines[0] : build_projected_line(pr5.full_text, 0, 0, cw, ch, is_vert, 0.92f);
            float avg_c = 0.92f;
            if (!ml5.words.empty()) {
                double s = 0.0;
                for (const auto& w : ml5.words) s += w.confidence;
                avg_c = static_cast<float>(s / ml5.words.size());
            }
            cands.push_back({"PP-OCRv6", pr5.full_text, std::move(ml5), avg_c, is_vert, aspect});
        } else if (!is_vert) {
            core::OcrLine pl5;
            float p5c = 0.0f;
            if (ppocr6_->recognize_line_crop(upright_bgra, 0, 0, pl5, p5c)) {
                cands.push_back({"PP-OCRv6", pl5.text, std::move(pl5), p5c, false, aspect});
            }
        }
    }

    // 2. PP-OCRv4-Japan (both multi-line DBNet and direct horizontal single-line)
    if (ppocr_->is_available()) {
        auto pr = ppocr_->recognize_bgra(upright_bgra, 0.25f, 0.45f);
        if (pr.ok && !pr.full_text.empty()) {
            core::OcrLine merged_line = pr.lines.size() == 1 ? pr.lines[0] : build_projected_line(pr.full_text, 0, 0, cw, ch, is_vert, 0.90f);
            float avg_c = 0.90f;
            if (!merged_line.words.empty()) {
                double s = 0.0;
                for (const auto& w : merged_line.words) s += w.confidence;
                avg_c = static_cast<float>(s / merged_line.words.size());
            }
            cands.push_back({"PP-OCRv4", pr.full_text, std::move(merged_line), avg_c, is_vert, aspect});
        } else if (!is_vert) {
            core::OcrLine pl;
            float pconf = 0.0f;
            if (ppocr_->recognize_line_crop(upright_bgra, 0, 0, pl, pconf)) {
                cands.push_back({"PP-OCRv4", pl.text, std::move(pl), pconf, false, aspect});
            }
        }
    }

    // 3. Fixed MeikiOCR
    if (meiki_->is_available()) {
        auto mr = meiki_->recognize_crop_direct(upright_bgra, 0.30f);
        if (mr.ok && !mr.full_text.empty()) {
            core::OcrLine ml = mr.lines.size() == 1 ? mr.lines[0] : build_projected_line(mr.full_text, 0, 0, cw, ch, is_vert, 0.85f);
            float avg_c = 0.85f;
            if (!ml.words.empty()) {
                double s = 0.0;
                for (const auto& w : ml.words) s += w.confidence;
                avg_c = static_cast<float>(s / ml.words.size());
            }
            cands.push_back({"MeikiOCR", mr.full_text, std::move(ml), avg_c, is_vert, aspect});
        }
    }

    // 4. Windows 11 Native WinRT OCR
    {
        auto wr = winrt_->recognize_bgra(upright_bgra);
        if (wr.ok && !wr.full_text.empty()) {
            core::OcrLine wl = wr.lines.size() == 1 ? wr.lines[0] : build_projected_line(wr.full_text, 0, 0, cw, ch, is_vert, 0.82f);
            cands.push_back({"WinRT", wr.full_text, std::move(wl), 0.82f, is_vert, aspect});
        }
    }

    auto fused = fuse_model_candidates(cands, 0, 0, cw, ch, is_vert, block_english);
    if (fused.ok) {
        out.ok = true;
        out.full_text = fused.text;
        out.lines.push_back(std::move(fused.line));
        out.engine_label = fused.winning_engines;
        YOMI_INFO("HYBRID_OCR", "Manual box fused (" + out.engine_label + ", candidates=" +
                  std::to_string(cands.size()) + "): \"" + out.full_text + "\"");
    }
    return out;
}

} // namespace yomi::ocr
