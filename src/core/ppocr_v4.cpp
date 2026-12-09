// SPDX-License-Identifier: GPL-3.0-or-later
#include "ppocr_v4.hpp"
#include "logger.hpp"
#include "ort_shared.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <utility>

#ifdef _WIN32

namespace yomi::ocr {

namespace {

// Bilinear sample from BGRA image at floating-point (fx, fy)
inline void sample_bgra_bilinear(const img::ImageBGRA& src, float fx, float fy, float& b, float& g, float& r) {
    fx = std::clamp(fx, 0.0f, static_cast<float>(src.width - 1));
    fy = std::clamp(fy, 0.0f, static_cast<float>(src.height - 1));
    int x0 = static_cast<int>(fx);
    int y0 = static_cast<int>(fy);
    int x1 = std::min(x0 + 1, src.width - 1);
    int y1 = std::min(y0 + 1, src.height - 1);
    float dx = fx - x0;
    float dy = fy - y0;
    const uint8_t* p00 = &src.pixels[(static_cast<size_t>(y0) * src.width + x0) * 4];
    const uint8_t* p10 = &src.pixels[(static_cast<size_t>(y0) * src.width + x1) * 4];
    const uint8_t* p01 = &src.pixels[(static_cast<size_t>(y1) * src.width + x0) * 4];
    const uint8_t* p11 = &src.pixels[(static_cast<size_t>(y1) * src.width + x1) * 4];
    float w00 = (1.0f - dx) * (1.0f - dy);
    float w10 = dx * (1.0f - dy);
    float w01 = (1.0f - dx) * dy;
    float w11 = dx * dy;
    b = p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11;
    g = p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11;
    r = p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11;
}

} // namespace

PpOcrV4Japan::PpOcrV4Japan(std::filesystem::path data_dir, std::string det_file, std::string rec_file, std::string dict_file, std::string log_tag)
    : models_dir_(std::move(data_dir) / "models"), det_file_(std::move(det_file)), rec_file_(std::move(rec_file)), dict_file_(std::move(dict_file)), log_tag_(std::move(log_tag)) {}

PpOcrV4Japan::~PpOcrV4Japan() {
    unload();
}

PpOcrStatus PpOcrV4Japan::inspect_models(const std::filesystem::path& data_dir, const char* det_file, const char* rec_file, const char* dict_file) {
    PpOcrStatus st;
    auto mdir = data_dir / "models";
    std::error_code ec;
    auto check_file = [&](const char* name, bool& flag, uint64_t min_bytes) {
        auto p = mdir / name;
        if (std::filesystem::exists(p, ec)) {
            uint64_t sz = std::filesystem::file_size(p, ec);
            if (sz >= min_bytes) {
                flag = true;
                st.total_bytes += sz;
            }
        }
    };
    check_file("onnxruntime.dll", st.dll_present, 1000000);
    check_file(det_file, st.det_present, 1000000);
    check_file(rec_file, st.rec_present, 1000000);
    check_file(dict_file, st.dict_present, 5000);
    st.ready = st.dll_present && st.det_present && st.rec_present && st.dict_present;
    return st;
}

void PpOcrV4Japan::ensure_loaded() {
    if (ready_ || load_attempted_) return;
    load_attempted_ = true;

    auto st = inspect_models(models_dir_.parent_path(), det_file_.c_str(), rec_file_.c_str(), dict_file_.c_str());
    if (!st.ready) return;

    // Load japan_dict.txt
    dict_.clear();
    {
        std::ifstream ifs(models_dir_ / dict_file_, std::ios::binary);
        if (!ifs) return;
        std::string line;
        while (std::getline(ifs, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            dict_.push_back(line);
        }
    }
    if (dict_.size() < 1000) {
        YOMI_ERR("PPOCR_V4", "japan_dict.txt too small: " + std::to_string(dict_.size()));
        return;
    }

    auto& rt = OrtSharedRuntime::instance();
    if (!rt.ensure_initialized(models_dir_)) return;

    const OrtApi* api = rt.api();
    OrtEnv* env = rt.env();
    OrtSessionOptions* opts = rt.opts();

    OrtSession *s_det = nullptr, *s_rec = nullptr;
    OrtStatus* st1 = api->CreateSession(env, (models_dir_ / det_file_).wstring().c_str(), opts, &s_det);
    OrtStatus* st2 = api->CreateSession(env, (models_dir_ / rec_file_).wstring().c_str(), opts, &s_rec);
    if (st1 || st2 || !s_det || !s_rec) {
        OrtSharedRuntime::check_status(api, st1, "PPOCR_V4");
        OrtSharedRuntime::check_status(api, st2, "PPOCR_V4");
        if (s_det) api->ReleaseSession(s_det);
        if (s_rec) api->ReleaseSession(s_rec);
        return;
    }

    det_session_ = s_det;
    rec_session_ = s_rec;
    ready_ = true;
    YOMI_INFO(log_tag_, log_tag_ + " (DBNet Det + SVTR/CTC Rec, dict=" + std::to_string(dict_.size()) + ") loaded offline!");
}

void PpOcrV4Japan::unload() {
    const OrtApi* api = OrtSharedRuntime::instance().api();
    if (api) {
        if (det_session_) api->ReleaseSession(reinterpret_cast<OrtSession*>(det_session_));
        if (rec_session_) api->ReleaseSession(reinterpret_cast<OrtSession*>(rec_session_));
    }
    det_session_ = rec_session_ = nullptr;
    ready_ = false;
}

bool PpOcrV4Japan::is_available() {
    if (!ready_ && !load_attempted_) ensure_loaded();
    return ready_;
}

std::vector<DetBox> PpOcrV4Japan::detect_boxes(
    const img::ImageBGRA& image, float prob_thresh, float box_thresh) {
    std::vector<DetBox> boxes;
    if (!is_available() || image.width <= 4 || image.height <= 4) return boxes;

    const int limit_side = 960;
    float ratio = 1.0f;
    int max_dim = std::max(image.width, image.height);
    if (max_dim > limit_side) ratio = static_cast<float>(limit_side) / static_cast<float>(max_dim);
    int rw = std::max(32, static_cast<int>(std::lround(image.width * ratio / 32.0f)) * 32);
    int rh = std::max(32, static_cast<int>(std::lround(image.height * ratio / 32.0f)) * 32);

    // ImageNet normalization (RGB order verified live on ppocr_v4_det.onnx)
    constexpr float kMean[3] = {0.485f, 0.456f, 0.406f};
    constexpr float kStd[3]  = {0.229f, 0.224f, 0.225f};
    const size_t plane = static_cast<size_t>(rw) * rh;
    std::vector<float> buf(3 * plane, 0.0f);

    float sx_in = static_cast<float>(image.width) / static_cast<float>(rw);
    float sy_in = static_cast<float>(image.height) / static_cast<float>(rh);
    for (int y = 0; y < rh; ++y) {
        float fy = (y + 0.5f) * sy_in - 0.5f;
        for (int x = 0; x < rw; ++x) {
            float fx = (x + 0.5f) * sx_in - 0.5f;
            float b, g, r;
            sample_bgra_bilinear(image, fx, fy, b, g, r);
            size_t idx = static_cast<size_t>(y) * rw + x;
            buf[0 * plane + idx] = (r / 255.0f - kMean[0]) / kStd[0];
            buf[1 * plane + idx] = (g / 255.0f - kMean[1]) / kStd[1];
            buf[2 * plane + idx] = (b / 255.0f - kMean[2]) / kStd[2];
        }
    }

    const OrtApi* api = OrtSharedRuntime::instance().api();
    OrtMemoryInfo* mem_info = nullptr;
    if (api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_info) != nullptr || !mem_info) return boxes;

    int64_t in_shape[4] = {1, 3, rh, rw};
    OrtValue* in_val = nullptr;
    api->CreateTensorWithDataAsOrtValue(mem_info, buf.data(), buf.size() * sizeof(float),
                                       in_shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_val);

    std::vector<std::string> dyn_in, dyn_out;
    OrtSharedRuntime::query_io_names(api, reinterpret_cast<OrtSession*>(det_session_), dyn_in, dyn_out);
    if (in_val && !dyn_in.empty() && !dyn_out.empty()) {
        const char* in_name = dyn_in[0].c_str();
        const char* out_name = dyn_out[0].c_str();
        OrtValue* out_val = nullptr;
        OrtStatus* st = api->Run(reinterpret_cast<OrtSession*>(det_session_), nullptr,
                                 &in_name, &in_val, 1, &out_name, 1, &out_val);
        if (st == nullptr && out_val) {
            float* prob = nullptr;
            api->GetTensorMutableData(out_val, reinterpret_cast<void**>(&prob));
            if (prob) {
                std::vector<uint8_t> visited(plane, 0);
                std::vector<std::pair<int, int>> stack;
                stack.reserve(1024);

                for (int y = 0; y < rh; ++y) {
                    for (int x = 0; x < rw; ++x) {
                        size_t idx0 = static_cast<size_t>(y) * rw + x;
                        if (visited[idx0] || prob[idx0] <= prob_thresh) continue;
                        visited[idx0] = 1;
                        stack.clear();
                        stack.emplace_back(y, x);
                        int min_x = x, max_x = x, min_y = y, max_y = y;
                        int area = 0;
                        double score_sum = 0.0;

                        while (!stack.empty()) {
                            auto [cy, cx] = stack.back();
                            stack.pop_back();
                            ++area;
                            score_sum += prob[static_cast<size_t>(cy) * rw + cx];
                            if (cx < min_x) min_x = cx;
                            if (cx > max_x) max_x = cx;
                            if (cy < min_y) min_y = cy;
                            if (cy > max_y) max_y = cy;

                            const int dirs[4][2] = {{-1,0},{1,0},{0,-1},{0,1}};
                            for (const auto& d : dirs) {
                                int ny = cy + d[0], nx = cx + d[1];
                                if (ny >= 0 && ny < rh && nx >= 0 && nx < rw) {
                                    size_t nidx = static_cast<size_t>(ny) * rw + nx;
                                    if (!visited[nidx] && prob[nidx] > prob_thresh) {
                                        visited[nidx] = 1;
                                        stack.emplace_back(ny, nx);
                                    }
                                }
                            }
                        }

                        if (area < 12) continue;
                        float mean_scr = static_cast<float>(score_sum / area);
                        if (mean_scr < box_thresh) continue;

                        int bw = max_x - min_x + 1;
                        int bh = max_y - min_y + 1;
                        int min_side = std::min(bw, bh);
                        int pad_x = std::max(3, static_cast<int>(std::lround(min_side * 0.72f)));
                        int pad_y = std::max(3, static_cast<int>(std::lround(min_side * 0.55f)));

                        int gx1 = std::clamp(static_cast<int>(std::lround((min_x - pad_x) * sx_in)), 0, image.width - 1);
                        int gy1 = std::clamp(static_cast<int>(std::lround((min_y - pad_y) * sy_in)), 0, image.height - 1);
                        int gx2 = std::clamp(static_cast<int>(std::lround((max_x + 1 + pad_x) * sx_in)), gx1 + 1, image.width);
                        int gy2 = std::clamp(static_cast<int>(std::lround((max_y + 1 + pad_y) * sy_in)), gy1 + 1, image.height);
                        if (gx2 - gx1 >= 4 && gy2 - gy1 >= 4) {
                            boxes.push_back({gx1, gy1, gx2, gy2, mean_scr});
                        }
                    }
                }
            }
        } else if (st) {
            OrtSharedRuntime::check_status(api, st, "PPOCR_V4");
        }
        if (out_val) api->ReleaseValue(out_val);
    }

    if (in_val) api->ReleaseValue(in_val);
    api->ReleaseMemoryInfo(mem_info);

    // Group vertically-stacked single-glyph boxes (common in vertical Japanese columns)
    std::sort(boxes.begin(), boxes.end(), [](const DetBox& a, const DetBox& b) {
        return a.y1 < b.y1;
    });
    std::vector<DetBox> merged;
    std::vector<bool> used(boxes.size(), false);
    for (size_t i = 0; i < boxes.size(); ++i) {
        if (used[i]) continue;
        DetBox cur = boxes[i];
        int cw = cur.x2 - cur.x1;
        int ch = cur.y2 - cur.y1;
        bool square_like = (cw <= ch * 1.6f && ch <= cw * 1.6f);
        if (square_like) {
            bool grew = true;
            while (grew) {
                grew = false;
                for (size_t j = i + 1; j < boxes.size(); ++j) {
                    if (used[j]) continue;
                    const auto& b = boxes[j];
                    int bw = b.x2 - b.x1;
                    int bh = b.y2 - b.y1;
                    if (bw > bh * 1.8f) continue;
                    float cur_cx = (cur.x1 + cur.x2) * 0.5f;
                    float b_cx = (b.x1 + b.x2) * 0.5f;
                    float avg_w = std::max(8.0f, static_cast<float>(std::min(cw, bw)));
                    int vgap = b.y1 - cur.y2;
                    if (std::fabs(cur_cx - b_cx) < avg_w * 0.65f && vgap >= -bh && vgap <= static_cast<int>(bh * 0.85f)) {
                        cur.x1 = std::min(cur.x1, b.x1);
                        cur.y1 = std::min(cur.y1, b.y1);
                        cur.x2 = std::max(cur.x2, b.x2);
                        cur.y2 = std::max(cur.y2, b.y2);
                        cur.conf = std::max(cur.conf, b.conf);
                        used[j] = true;
                        grew = true;
                    }
                }
            }
        }
        used[i] = true;
        merged.push_back(cur);
    }

    return merged;
}

bool PpOcrV4Japan::recognize_line_crop(
    const img::ImageBGRA& crop, int gx1, int gy1,
    core::OcrLine& out_line, float& out_avg_conf) {
    out_avg_conf = 0.0f;
    out_line.text.clear();
    out_line.words.clear();
    if (!is_available() || crop.width <= 2 || crop.height <= 2) return false;

    constexpr int kRecH = 48;
    int new_w = std::clamp(static_cast<int>(std::lround(crop.width * (static_cast<double>(kRecH) / crop.height))), 8, 1920);
    const size_t plane = static_cast<size_t>(new_w) * kRecH;
    std::vector<float> buf(3 * plane, 0.0f);

    float sx = static_cast<float>(crop.width) / static_cast<float>(new_w);
    float sy = static_cast<float>(crop.height) / static_cast<float>(kRecH);
    for (int y = 0; y < kRecH; ++y) {
        float fy = (y + 0.5f) * sy - 0.5f;
        for (int x = 0; x < new_w; ++x) {
            float fx = (x + 0.5f) * sx - 0.5f;
            float b, g, r;
            sample_bgra_bilinear(crop, fx, fy, b, g, r);
            size_t idx = static_cast<size_t>(y) * new_w + x;
            // BGR order normalized to [-1, 1] — verified 99.99% exact on ppocr_v4_japan_rec.onnx
            buf[0 * plane + idx] = (b / 255.0f - 0.5f) / 0.5f;
            buf[1 * plane + idx] = (g / 255.0f - 0.5f) / 0.5f;
            buf[2 * plane + idx] = (r / 255.0f - 0.5f) / 0.5f;
        }
    }

    const OrtApi* api = OrtSharedRuntime::instance().api();
    OrtMemoryInfo* mem_info = nullptr;
    if (api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_info) != nullptr || !mem_info) return false;

    int64_t in_shape[4] = {1, 3, kRecH, new_w};
    OrtValue* in_val = nullptr;
    api->CreateTensorWithDataAsOrtValue(mem_info, buf.data(), buf.size() * sizeof(float),
                                       in_shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_val);

    std::vector<std::string> dyn_in, dyn_out;
    OrtSharedRuntime::query_io_names(api, reinterpret_cast<OrtSession*>(rec_session_), dyn_in, dyn_out);
    bool ok = false;
    if (in_val && !dyn_in.empty() && !dyn_out.empty()) {
        const char* in_name = dyn_in[0].c_str();
        const char* out_name = dyn_out[0].c_str();
        OrtValue* out_val = nullptr;
        OrtStatus* st = api->Run(reinterpret_cast<OrtSession*>(rec_session_), nullptr,
                                 &in_name, &in_val, 1, &out_name, 1, &out_val);
        if (st == nullptr && out_val) {
            OrtTensorTypeAndShapeInfo* info = nullptr;
            if (api->GetTensorTypeAndShape(out_val, &info) == nullptr && info) {
                size_t ndims = 0;
                api->GetDimensionsCount(info, &ndims);
                std::vector<int64_t> dims(ndims, 0);
                api->GetDimensions(info, dims.data(), ndims);
                api->ReleaseTensorTypeAndShapeInfo(info);

                if (ndims == 3 && dims[1] > 0 && dims[2] > 0) {
                    const int64_t T = dims[1];
                    const int64_t V = dims[2];
                    float* logits = nullptr;
                    api->GetTensorMutableData(out_val, reinterpret_cast<void**>(&logits));
                    if (logits) {
                        int64_t prev_idx = 0;
                        double conf_sum = 0.0;
                        int conf_cnt = 0;
                        double step_w = static_cast<double>(crop.width) / static_cast<double>(T);

                        for (int64_t t = 0; t < T; ++t) {
                            const float* row = logits + t * V;
                            int64_t best_idx = 0;
                            float best_p = row[0];
                            for (int64_t v = 1; v < V; ++v) {
                                if (row[v] > best_p) {
                                    best_p = row[v];
                                    best_idx = v;
                                }
                            }
                            if (best_idx != 0 && best_idx != prev_idx) {
                                std::string ch;
                                if (best_idx >= 1 && static_cast<size_t>(best_idx) <= dict_.size()) {
                                    ch = dict_[static_cast<size_t>(best_idx - 1)];
                                } else if (static_cast<size_t>(best_idx) == dict_.size() + 1) {
                                    ch = " ";
                                }
                                if (!ch.empty()) {
                                    out_line.text.append(ch);
                                    core::OcrToken tok;
                                    tok.text = std::move(ch);
                                    tok.x = gx1 + t * step_w;
                                    tok.y = gy1;
                                    tok.width = std::max(4.0, step_w * 1.4);
                                    tok.height = std::max(4.0, static_cast<double>(crop.height));
                                    tok.confidence = best_p;
                                    out_line.words.push_back(std::move(tok));
                                    conf_sum += best_p;
                                    ++conf_cnt;
                                }
                            }
                            prev_idx = best_idx;
                        }
                        if (conf_cnt > 0) {
                            out_avg_conf = static_cast<float>(conf_sum / conf_cnt);
                            // CRITICAL FIX: CTC timesteps mark the CENTER of each glyph, not its left edge!
                            // Compute pixel-centered character boxes via midpoints between adjacent CTC centers.
                            const size_t n = out_line.words.size();
                            std::vector<double> centers(n);
                            for (size_t i = 0; i < n; ++i) {
                                centers[i] = out_line.words[i].x + 0.5 * step_w;
                            }
                            double avg_pitch = (n > 1)
                                ? ((centers.back() - centers.front()) / static_cast<double>(n - 1))
                                : static_cast<double>(crop.width);
                            avg_pitch = std::clamp(avg_pitch, 6.0, static_cast<double>(crop.width));
                            for (size_t i = 0; i < n; ++i) {
                                double lx = (i == 0)
                                    ? std::max(static_cast<double>(gx1), centers[0] - 0.5 * avg_pitch)
                                    : 0.5 * (centers[i - 1] + centers[i]);
                                double rx = (i + 1 == n)
                                    ? std::min(static_cast<double>(gx1 + crop.width), centers[n - 1] + 0.5 * avg_pitch)
                                    : 0.5 * (centers[i] + centers[i + 1]);
                                out_line.words[i].x = lx;
                                out_line.words[i].width = std::max(4.0, rx - lx);
                            }
                            ok = true;
                        }
                    }
                }
            }
        } else if (st) {
            OrtSharedRuntime::check_status(api, st, "PPOCR_V4");
        }
        if (out_val) api->ReleaseValue(out_val);
    }

    if (in_val) api->ReleaseValue(in_val);
    api->ReleaseMemoryInfo(mem_info);
    return ok;
}

NeuralOcrResult PpOcrV4Japan::recognize_bgra(
    const img::ImageBGRA& image, float prob_thresh, float box_thresh) {
    NeuralOcrResult res;
    if (!is_available() || image.width <= 4 || image.height <= 4) {
        res.error = "PP-OCRv4-Japan not ready";
        return res;
    }
    auto boxes = detect_boxes(image, prob_thresh, box_thresh);
    for (const auto& tb : boxes) {
        int cw = tb.x2 - tb.x1;
        int ch = tb.y2 - tb.y1;
        if (ch > cw * 1.5) continue; // Horizontal CTC recognizer; vertical handled by Manga-OCR + MeikiOCR
        auto crop = img::crop_bgra(image, tb.x1, tb.y1, cw, ch);
        core::OcrLine line;
        float avg_conf = 0.0f;
        if (recognize_line_crop(crop, tb.x1, tb.y1, line, avg_conf)) {
            if (!res.full_text.empty()) res.full_text.push_back('\n');
            res.full_text.append(line.text);
            res.lines.push_back(std::move(line));
        }
    }
    res.ok = true;
    return res;
}

} // namespace yomi::ocr

#else

namespace yomi::ocr {
PpOcrV4Japan::PpOcrV4Japan(std::filesystem::path data_dir, std::string det_file, std::string rec_file, std::string dict_file, std::string log_tag) : models_dir_(std::move(data_dir) / "models"), det_file_(std::move(det_file)), rec_file_(std::move(rec_file)), dict_file_(std::move(dict_file)), log_tag_(std::move(log_tag)) {}
PpOcrV4Japan::~PpOcrV4Japan() = default;
PpOcrStatus PpOcrV4Japan::inspect_models(const std::filesystem::path&, const char*, const char*, const char*) { return {}; }
bool PpOcrV4Japan::is_available() { return false; }
std::vector<DetBox> PpOcrV4Japan::detect_boxes(const img::ImageBGRA&, float, float) { return {}; }
bool PpOcrV4Japan::recognize_line_crop(const img::ImageBGRA&, int, int, core::OcrLine&, float&) { return false; }
NeuralOcrResult PpOcrV4Japan::recognize_bgra(const img::ImageBGRA&, float, float) { return {false, {}, {}, "Win32 only"}; }
} // namespace yomi::ocr

#endif
