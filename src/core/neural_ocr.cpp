// SPDX-License-Identifier: GPL-3.0-or-later
#include "neural_ocr.hpp"
#include "http_client.hpp"
#include "japanese.hpp"
#include "logger.hpp"
#include "ort_shared.hpp"
#include "utf8.hpp"
#include "zip_reader.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <unordered_map>

#ifdef _WIN32

namespace yomi::ocr {

namespace {

constexpr int kDetW = 960;
constexpr int kDetH = 544;
constexpr int kRecHW = 960;
constexpr int kRecHH = 32;
constexpr int kRecVW = 32;
constexpr int kRecVH = 480;
constexpr int kVRecMaxH = 420;
constexpr int kVRecOverlap = 64;

struct CharCand {
    char32_t cp = 0;
    double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    double i1 = 0, i2 = 0;
    float conf = 0.0f;
};

bool is_cjk_punct(char32_t cp) {
    return cp == U'。' || cp == U'、' || cp == U'「' || cp == U'」' || cp == U'『' || cp == U'』' ||
           cp == U'（' || cp == U'）' || cp == U'・' || cp == U'！' || cp == U'？' ||
           cp == U'.' || cp == U',' || cp == U'!' || cp == U'?' || cp == U':' || cp == U';';
}

void fix_swapped_pairs(std::string& text, std::vector<core::OcrToken>& words) {
    static const std::pair<const char*, const char*> pairs[] = {
        {"儡傀", "傀儡"}, {"談冗", "冗談"}, {"汰淘", "淘汰"}, {"沱滂", "滂沱"},
        {"攣痙", "痙攣"}, {"酊酩", "酩酊"}, {"麭麺", "麺麭"}, {"哭慟", "慟哭"}
    };
    for (const auto& [wrong, right] : pairs) {
        size_t pos = text.find(wrong);
        if (pos != std::string::npos) {
            size_t char_idx = utf8::char_count(std::string_view(text.data(), pos));
            text.replace(pos, std::strlen(wrong), right);
            if (char_idx + 1 < words.size()) {
                std::swap(words[char_idx].text, words[char_idx + 1].text);
            }
        }
    }
}

bool save_bytes_atomic(const std::filesystem::path& dest, const std::vector<uint8_t>& bytes) {
    std::error_code ec;
    std::filesystem::create_directories(dest.parent_path(), ec);
    auto tmp = dest;
    tmp += ".tmp";
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!ofs.good()) return false;
    }
    std::filesystem::rename(tmp, dest, ec);
    if (ec) {
        std::filesystem::remove(dest, ec);
        ec.clear();
        std::filesystem::rename(tmp, dest, ec);
    }
    YOMI_IO("FILE_WRITE", dest.string(), bytes.size(), "neural_ocr_pack");
    return !ec;
}

bool run_rec_box(
    const OrtApi* api,
    OrtSession* session,
    OrtMemoryInfo* mem_info,
    const img::ImageBGRA& crop,
    int gx1, int gy1, int crop_w, int crop_h,
    bool is_vertical,
    float rec_threshold,
    core::OcrLine& out_line,
    float& out_avg_conf) {

    out_avg_conf = 0.0f;
    if (!api || !session || crop.width <= 0 || crop.height <= 0) return false;

    const int tensor_w = is_vertical ? kRecVW : kRecHW;
    const int tensor_h = is_vertical ? kRecVH : kRecHH;

    struct Segment {
        img::ImageBGRA img;
        int sy1 = 0, sy2 = 0;
        int eff_w = 0, eff_h = 0;
    };
    std::vector<Segment> segs;

    if (!is_vertical) {
        int new_h = kRecHH;
        double scale = static_cast<double>(new_h) / static_cast<double>(crop_h);
        int new_w = std::max(1, static_cast<int>(std::llround(crop_w * scale)));
        if (new_w > kRecHW) {
            double sw = static_cast<double>(kRecHW) / static_cast<double>(new_w);
            new_w = kRecHW;
            new_h = std::max(1, static_cast<int>(std::llround(new_h * sw)));
        }
        segs.push_back({crop, gy1, gy1 + crop_h, new_w, new_h});
    } else {
        double scale = static_cast<double>(kRecVW) / static_cast<double>(crop_w);
        double h_scaled = crop_h * scale;
        if (h_scaled > kRecVH) {
            double seg_h_orig = static_cast<double>(kVRecMaxH) / scale;
            double stride = static_cast<double>(kVRecMaxH - kVRecOverlap) / scale;
            std::vector<double> y_starts;
            double cy = 0.0;
            while (cy + seg_h_orig < crop_h) {
                y_starts.push_back(cy);
                cy += stride;
            }
            double last_y = std::max(0.0, static_cast<double>(crop_h) - seg_h_orig);
            if (y_starts.empty() || last_y > y_starts.back() + 1.0) y_starts.push_back(last_y);
            for (double sy_f : y_starts) {
                int sy1 = std::clamp(static_cast<int>(std::llround(sy_f)), 0, crop_h - 1);
                int sy2 = std::clamp(static_cast<int>(std::llround(sy_f + seg_h_orig)), sy1 + 1, crop_h);
                int sh = sy2 - sy1;
                int eff_h = std::min(kVRecMaxH, std::max(1, static_cast<int>(std::llround(sh * scale))));
                segs.push_back({img::crop_bgra(crop, 0, sy1, crop_w, sh), gy1 + sy1, gy1 + sy2, kRecVW, eff_h});
            }
        } else {
            int eff_h = std::min(kRecVH, std::max(1, static_cast<int>(std::llround(h_scaled))));
            segs.push_back({crop, gy1, gy1 + crop_h, kRecVW, eff_h});
        }
    }

    std::vector<CharCand> cands;
    std::vector<float> tensor_buf(static_cast<size_t>(3) * tensor_h * tensor_w, 0.0f);
    int64_t img_shape[4] = {1, 3, tensor_h, tensor_w};
    int64_t sz_data[2] = {tensor_w, tensor_h};
    int64_t sz_shape[2] = {1, 2};
    std::vector<std::string> dyn_in, dyn_out;
    OrtSharedRuntime::query_io_names(api, session, dyn_in, dyn_out);
    if (dyn_in.size() < 2 || dyn_out.size() < 3) {
        YOMI_ERR("MEIKI_OCR", "Unexpected rec model IO count");
        return false;
    }
    const char* in_names[2] = {dyn_in[0].c_str(), dyn_in[1].c_str()};
    const char* out_names[3] = {dyn_out[0].c_str(), dyn_out[1].c_str(), dyn_out[2].c_str()};

    for (const auto& seg : segs) {
        img::bgra_to_nchw_padded_f32(seg.img, seg.eff_w, seg.eff_h, tensor_w, tensor_h, tensor_buf.data());

        OrtValue* in_vals[2] = {nullptr, nullptr};
        OrtStatus* st1 = api->CreateTensorWithDataAsOrtValue(
            mem_info, tensor_buf.data(), tensor_buf.size() * sizeof(float),
            img_shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_vals[0]);
        OrtStatus* st2 = api->CreateTensorWithDataAsOrtValue(
            mem_info, sz_data, sizeof(sz_data),
            sz_shape, 2, ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &in_vals[1]);
        if (st1 || st2 || !in_vals[0] || !in_vals[1]) {
            if (st1) api->ReleaseStatus(st1);
            if (st2) api->ReleaseStatus(st2);
            if (in_vals[0]) api->ReleaseValue(in_vals[0]);
            if (in_vals[1]) api->ReleaseValue(in_vals[1]);
            continue;
        }

        OrtValue* out_vals[3] = {nullptr, nullptr, nullptr};
        OrtStatus* st_run = api->Run(session, nullptr, in_names, in_vals, 2, out_names, 3, out_vals);
        api->ReleaseValue(in_vals[0]);
        api->ReleaseValue(in_vals[1]);
        if (st_run) {
            OrtSharedRuntime::check_status(api, st_run, "MEIKI_OCR");
            for (auto* v : out_vals) if (v) api->ReleaseValue(v);
            continue;
        }

        OrtTensorTypeAndShapeInfo* info = nullptr;
        size_t count = 0;
        ONNXTensorElementDataType code_dtype = ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32;
        if (out_vals[0] && out_vals[1] && out_vals[2] &&
            api->GetTensorTypeAndShape(out_vals[0], &info) == nullptr && info) {
            api->GetTensorShapeElementCount(info, &count);
            api->GetTensorElementType(info, &code_dtype);
            api->ReleaseTensorTypeAndShapeInfo(info);

            void* raw_codes = nullptr;
            float* boxes = nullptr;
            float* scores = nullptr;
            api->GetTensorMutableData(out_vals[0], &raw_codes);
            api->GetTensorMutableData(out_vals[1], reinterpret_cast<void**>(&boxes));
            api->GetTensorMutableData(out_vals[2], reinterpret_cast<void**>(&scores));

            if (raw_codes && boxes && scores) {
                int seg_h = seg.sy2 - seg.sy1;
                for (size_t k = 0; k < count; ++k) {
                    float scr = scores[k];
                    if (scr < rec_threshold) continue;
                    // CRITICAL FIX: meiki.text.rec outputs tensor(int32) char_codes, NOT int64!
                    char32_t cp = 0;
                    if (code_dtype == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32) {
                        cp = static_cast<char32_t>(static_cast<const int32_t*>(raw_codes)[k]);
                    } else if (code_dtype == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64) {
                        cp = static_cast<char32_t>(static_cast<const int64_t*>(raw_codes)[k]);
                    } else {
                        continue;
                    }
                    if (cp < 0x20 || cp > 0x10FFFF) continue;

                    double rx1 = boxes[k * 4 + 0];
                    double ry1 = boxes[k * 4 + 1];
                    double rx2 = boxes[k * 4 + 2];
                    double ry2 = boxes[k * 4 + 3];

                    if (!is_vertical) {
                        if (rx1 >= seg.eff_w) continue;
                        rx1 = std::clamp<double>(rx1, 0.0, seg.eff_w);
                        rx2 = std::clamp<double>(rx2, 0.0, seg.eff_w);
                        double cx1 = gx1 + (rx1 / std::max(1, seg.eff_w)) * crop_w;
                        double cx2 = gx1 + (rx2 / std::max(1, seg.eff_w)) * crop_w;
                        double cy1 = seg.sy1 + (ry1 / static_cast<double>(kRecHH)) * seg_h;
                        double cy2 = seg.sy1 + (ry2 / static_cast<double>(kRecHH)) * seg_h;
                        if (cx2 <= cx1) continue;
                        float adj_scr = is_cjk_punct(cp) ? scr * 0.75f : scr;
                        cands.push_back({cp, cx1, cy1, cx2, cy2, cx1, cx2, adj_scr});
                    } else {
                        if (ry1 >= seg.eff_h) continue;
                        ry1 = std::clamp<double>(ry1, 0.0, seg.eff_h);
                        ry2 = std::clamp<double>(ry2, 0.0, seg.eff_h);
                        double cx1 = gx1 + (rx1 / static_cast<double>(kRecVW)) * crop_w;
                        double cx2 = gx1 + (rx2 / static_cast<double>(kRecVW)) * crop_w;
                        double cy1 = seg.sy1 + (ry1 / std::max(1, seg.eff_h)) * seg_h;
                        double cy2 = seg.sy1 + (ry2 / std::max(1, seg.eff_h)) * seg_h;
                        if (cy2 <= cy1) continue;
                        float adj_scr = is_cjk_punct(cp) ? scr * 0.75f : scr;
                        cands.push_back({cp, cx1, cy1, cx2, cy2, cy1, cy2, adj_scr});
                    }
                }
            }
        }
        for (auto* v : out_vals) if (v) api->ReleaseValue(v);
    }

    if (cands.empty()) return false;

    std::sort(cands.begin(), cands.end(), [](const CharCand& a, const CharCand& b) {
        return a.conf > b.conf;
    });

    std::vector<CharCand> accepted;
    for (const auto& c : cands) {
        double len_c = (c.i2 - c.i1) + 1e-6;
        bool overlap = false;
        for (const auto& a : accepted) {
            if (c.i1 >= a.i2 || a.i1 >= c.i2) continue;
            double inter = std::max(0.0, std::min(c.i2, a.i2) - std::max(c.i1, a.i1));
            double min_len = std::min(len_c, (a.i2 - a.i1) + 1e-6);
            if ((inter / min_len) > 0.30) {
                overlap = true;
                break;
            }
        }
        if (!overlap) accepted.push_back(c);
    }

    std::sort(accepted.begin(), accepted.end(), [](const CharCand& a, const CharCand& b) {
        return a.i1 < b.i1;
    });

    out_line.text.clear();
    out_line.words.clear();
    double conf_sum = 0.0;
    for (const auto& a : accepted) {
        std::string ch = utf8::encode_one(a.cp);
        out_line.text.append(ch);
        core::OcrToken tok;
        tok.text = std::move(ch);
        tok.x = a.x1;
        tok.y = a.y1;
        tok.width = std::max(2.0, a.x2 - a.x1);
        tok.height = std::max(2.0, a.y2 - a.y1);
        tok.confidence = a.conf;
        conf_sum += a.conf;
        out_line.words.push_back(std::move(tok));
    }
    fix_swapped_pairs(out_line.text, out_line.words);
    out_avg_conf = accepted.empty() ? 0.0f : static_cast<float>(conf_sum / accepted.size());
    return !out_line.words.empty();
}

} // namespace

NeuralMeikiOcr::NeuralMeikiOcr(std::filesystem::path data_dir)
    : models_dir_(std::move(data_dir) / "models") {}

NeuralMeikiOcr::~NeuralMeikiOcr() {
    unload();
}

NeuralOcrStatus NeuralMeikiOcr::inspect_models(const std::filesystem::path& data_dir) {
    NeuralOcrStatus st;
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
    check_file("meiki.text.detect.v0.1.960x544.onnx", st.det_present, 1000000);
    check_file("meiki.text.rec.v0.960x32.onnx", st.rec_h_present, 1000000);
    check_file("meiki.text.rec.v0.vertical.32x480.onnx", st.rec_v_present, 1000000);
    st.ready = st.dll_present && st.det_present && st.rec_h_present && st.rec_v_present;
    return st;
}

bool NeuralMeikiOcr::download_neural_pack(
    const std::filesystem::path& data_dir,
    const std::function<void(double, const std::string&)>& progress_cb,
    std::string& out_error) {
    auto mdir = data_dir / "models";
    std::error_code ec;
    std::filesystem::create_directories(mdir, ec);

    if (!std::filesystem::exists(mdir / "onnxruntime.dll", ec)) {
        if (progress_cb) progress_cb(0.05, "Downloading ONNX Runtime 1.32.0 x64 DLL...");
        auto dl = net::http_get_bytes(
            "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/1.32.0/microsoft.ml.onnxruntime.1.32.0.nupkg",
            360, nullptr, 512ULL * 1024 * 1024);
        if (!dl.ok) {
            out_error = "ONNX Runtime download failed: " + dl.error;
            return false;
        }
        try {
            auto dll_bytes = zip::read_zip_entry(dl.body, "runtimes/win-x64/native/onnxruntime.dll");
            if (!save_bytes_atomic(mdir / "onnxruntime.dll", dll_bytes)) return false;
            try {
                auto prov_bytes = zip::read_zip_entry(dl.body, "runtimes/win-x64/native/onnxruntime_providers_shared.dll");
                save_bytes_atomic(mdir / "onnxruntime_providers_shared.dll", prov_bytes);
            } catch (...) {}
        } catch (const std::exception& e) {
            out_error = std::string("ONNX Runtime extract error: ") + e.what();
            return false;
        }
    }

    struct ModelSpec { const char* name; const char* url; double p0; double p1; };
    const ModelSpec specs[3] = {
        {"meiki.text.detect.v0.1.960x544.onnx", "https://huggingface.co/rtr46/meiki.text.detect.v0/resolve/main/meiki.text.detect.v0.1.960x544.onnx", 0.30, 0.55},
        {"meiki.text.rec.v0.960x32.onnx", "https://huggingface.co/rtr46/meiki.txt.recognition.v0/resolve/main/meiki.text.rec.v0.960x32.onnx", 0.55, 0.80},
        {"meiki.text.rec.v0.vertical.32x480.onnx", "https://huggingface.co/rtr46/meiki.txt.recognition.v0/resolve/main/meiki.text.rec.v0.vertical.32x480.onnx", 0.80, 0.99}
    };
    for (const auto& s : specs) {
        auto dest = mdir / s.name;
        if (std::filesystem::exists(dest, ec) && std::filesystem::file_size(dest, ec) > 1000000) continue;
        if (progress_cb) progress_cb(s.p0, std::string("Downloading ") + s.name + "...");
        auto dl = net::http_get_bytes(s.url, 240);
        if (!dl.ok || dl.body.size() < 1000000) {
            out_error = std::string("Failed downloading ") + s.name + ": " + dl.error;
            return false;
        }
        if (!save_bytes_atomic(dest, dl.body)) return false;
    }
    if (progress_cb) progress_cb(1.0, "Neural MeikiOCR Pack ready!");
    return true;
}

void NeuralMeikiOcr::ensure_loaded() {
    if (ready_ || load_attempted_) return;
    load_attempted_ = true;

    auto st = inspect_models(models_dir_.parent_path());
    if (!st.ready) return;

    auto& rt = OrtSharedRuntime::instance();
    if (!rt.ensure_initialized(models_dir_)) return;

    const OrtApi* api = rt.api();
    OrtEnv* env = rt.env();
    OrtSessionOptions* opts = rt.opts();

    OrtSession *s_det = nullptr, *s_rh = nullptr, *s_rv = nullptr;
    OrtStatus* st1 = api->CreateSession(env, (models_dir_ / "meiki.text.detect.v0.1.960x544.onnx").wstring().c_str(), opts, &s_det);
    OrtStatus* st2 = api->CreateSession(env, (models_dir_ / "meiki.text.rec.v0.960x32.onnx").wstring().c_str(), opts, &s_rh);
    OrtStatus* st3 = api->CreateSession(env, (models_dir_ / "meiki.text.rec.v0.vertical.32x480.onnx").wstring().c_str(), opts, &s_rv);

    if (st1 || st2 || st3 || !s_det || !s_rh || !s_rv) {
        OrtSharedRuntime::check_status(api, st1, "MEIKI_OCR");
        OrtSharedRuntime::check_status(api, st2, "MEIKI_OCR");
        OrtSharedRuntime::check_status(api, st3, "MEIKI_OCR");
        if (s_det) api->ReleaseSession(s_det);
        if (s_rh) api->ReleaseSession(s_rh);
        if (s_rv) api->ReleaseSession(s_rv);
        return;
    }

    det_session_ = s_det;
    rec_h_session_ = s_rh;
    rec_v_session_ = s_rv;
    ready_ = true;
    YOMI_INFO("MEIKI_OCR", "MeikiOCR (int32-fixed Det + H-Rec + V-Rec) loaded offline!");
}

void NeuralMeikiOcr::unload() {
    const OrtApi* api = OrtSharedRuntime::instance().api();
    if (api) {
        if (det_session_) api->ReleaseSession(reinterpret_cast<OrtSession*>(det_session_));
        if (rec_h_session_) api->ReleaseSession(reinterpret_cast<OrtSession*>(rec_h_session_));
        if (rec_v_session_) api->ReleaseSession(reinterpret_cast<OrtSession*>(rec_v_session_));
    }
    det_session_ = rec_h_session_ = rec_v_session_ = nullptr;
    ready_ = false;
}

bool NeuralMeikiOcr::is_available() {
    if (!ready_ && !load_attempted_) ensure_loaded();
    return ready_;
}

std::vector<DetBox> NeuralMeikiOcr::detect_boxes(const img::ImageBGRA& image, float det_threshold) {
    std::vector<DetBox> text_boxes;
    if (!is_available() || image.width <= 4 || image.height <= 4) return text_boxes;

    const OrtApi* api = OrtSharedRuntime::instance().api();
    OrtMemoryInfo* mem_info = nullptr;
    if (api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_info) != nullptr || !mem_info) return text_boxes;

    double scale = std::min(static_cast<double>(kDetW) / image.width, static_cast<double>(kDetH) / image.height);
    int w_res = std::max(1, static_cast<int>(image.width * scale));
    int h_res = std::max(1, static_cast<int>(image.height * scale));

    std::vector<float> det_buf(static_cast<size_t>(3) * kDetH * kDetW, 0.0f);
    img::bgra_to_nchw_padded_f32(image, w_res, h_res, kDetW, kDetH, det_buf.data());

    int64_t det_shape[4] = {1, 3, kDetH, kDetW};
    int64_t sz_data[2] = {static_cast<int64_t>(std::llround(kDetW / scale)),
                          static_cast<int64_t>(std::llround(kDetH / scale))};
    int64_t sz_shape[2] = {1, 2};

    OrtValue* in_vals[2] = {nullptr, nullptr};
    api->CreateTensorWithDataAsOrtValue(mem_info, det_buf.data(), det_buf.size() * sizeof(float),
                                       det_shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_vals[0]);
    api->CreateTensorWithDataAsOrtValue(mem_info, sz_data, sizeof(sz_data),
                                       sz_shape, 2, ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &in_vals[1]);

    std::vector<std::string> det_dyn_in, det_dyn_out;
    OrtSharedRuntime::query_io_names(api, reinterpret_cast<OrtSession*>(det_session_), det_dyn_in, det_dyn_out);
    if (det_dyn_in.size() >= 2 && det_dyn_out.size() >= 3) {
        const char* det_in_names[2] = {det_dyn_in[0].c_str(), det_dyn_in[1].c_str()};
        const char* det_out_names[3] = {det_dyn_out[0].c_str(), det_dyn_out[1].c_str(), det_dyn_out[2].c_str()};
        OrtValue* det_outs[3] = {nullptr, nullptr, nullptr};
        OrtStatus* st_det = api->Run(reinterpret_cast<OrtSession*>(det_session_), nullptr,
                                     det_in_names, in_vals, 2, det_out_names, 3, det_outs);
        if (st_det == nullptr && det_outs[1] && det_outs[2]) {
            OrtTensorTypeAndShapeInfo* info = nullptr;
            size_t n = 0;
            if (api->GetTensorTypeAndShape(det_outs[2], &info) == nullptr && info) {
                api->GetTensorShapeElementCount(info, &n);
                api->ReleaseTensorTypeAndShapeInfo(info);
                float* d_boxes = nullptr;
                float* d_scores = nullptr;
                api->GetTensorMutableData(det_outs[1], reinterpret_cast<void**>(&d_boxes));
                api->GetTensorMutableData(det_outs[2], reinterpret_cast<void**>(&d_scores));
                if (d_boxes && d_scores) {
                    for (size_t i = 0; i < n; ++i) {
                        if (d_scores[i] <= det_threshold) continue;
                        int x1 = std::clamp(static_cast<int>(d_boxes[i * 4 + 0]), 0, image.width - 1);
                        int y1 = std::clamp(static_cast<int>(d_boxes[i * 4 + 1]), 0, image.height - 1);
                        int x2 = std::clamp(static_cast<int>(d_boxes[i * 4 + 2]), x1 + 1, image.width);
                        int y2 = std::clamp(static_cast<int>(d_boxes[i * 4 + 3]), y1 + 1, image.height);
                        if (x2 - x1 >= 4 && y2 - y1 >= 4) {
                            text_boxes.push_back({x1, y1, x2, y2, d_scores[i]});
                        }
                    }
                }
            }
        } else if (st_det) {
            OrtSharedRuntime::check_status(api, st_det, "MEIKI_OCR");
        }
        for (auto* v : det_outs) if (v) api->ReleaseValue(v);
    }

    if (in_vals[0]) api->ReleaseValue(in_vals[0]);
    if (in_vals[1]) api->ReleaseValue(in_vals[1]);
    api->ReleaseMemoryInfo(mem_info);

    std::sort(text_boxes.begin(), text_boxes.end(), [](const DetBox& a, const DetBox& b) {
        return a.y1 < b.y1;
    });
    return text_boxes;
}

bool NeuralMeikiOcr::recognize_line_crop(
    const img::ImageBGRA& crop, int gx1, int gy1, bool is_vertical, float rec_threshold,
    core::OcrLine& out_line, float& out_avg_conf) {
    out_avg_conf = 0.0f;
    if (!is_available() || crop.width <= 2 || crop.height <= 2) return false;

    const OrtApi* api = OrtSharedRuntime::instance().api();
    OrtMemoryInfo* mem_info = nullptr;
    if (api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_info) != nullptr || !mem_info) return false;

    OrtSession* r_sess = reinterpret_cast<OrtSession*>(is_vertical ? rec_v_session_ : rec_h_session_);
    bool ok = run_rec_box(api, r_sess, mem_info, crop, gx1, gy1, crop.width, crop.height,
                          is_vertical, rec_threshold, out_line, out_avg_conf);
    api->ReleaseMemoryInfo(mem_info);
    return ok;
}

NeuralOcrResult NeuralMeikiOcr::recognize_bgra(
    const img::ImageBGRA& image, float det_threshold, float rec_threshold) {
    NeuralOcrResult res;
    if (!is_available() || image.width <= 4 || image.height <= 4) {
        res.error = "MeikiOCR not ready or invalid image";
        return res;
    }
    auto boxes = detect_boxes(image, det_threshold);
    for (const auto& tb : boxes) {
        int cw = tb.x2 - tb.x1;
        int ch = tb.y2 - tb.y1;
        bool is_vertical = (ch > cw);
        auto crop = img::crop_bgra(image, tb.x1, tb.y1, cw, ch);
        core::OcrLine line;
        float avg_conf = 0.0f;
        if (recognize_line_crop(crop, tb.x1, tb.y1, is_vertical, rec_threshold, line, avg_conf)) {
            if (!res.full_text.empty()) res.full_text.push_back('\n');
            res.full_text.append(line.text);
            res.lines.push_back(std::move(line));
        }
    }
    res.ok = true;
    YOMI_TRACE("MEIKI_OCR", "Detected " + std::to_string(boxes.size()) +
               " boxes, lines=" + std::to_string(res.lines.size()) + " text=\"" + res.full_text + "\"");
    return res;
}

NeuralOcrResult NeuralMeikiOcr::recognize_crop_direct(const img::ImageBGRA& crop, float rec_threshold) {
    auto det_res = recognize_bgra(crop, 0.35f, rec_threshold);
    if (det_res.ok && !det_res.lines.empty() && ja::is_string_partially_japanese(det_res.full_text)) {
        return det_res;
    }

    NeuralOcrResult res;
    if (!is_available() || crop.width <= 4 || crop.height <= 4) return res;

    bool is_vert = (crop.height > crop.width);
    core::OcrLine line;
    float avg_conf = 0.0f;
    if (recognize_line_crop(crop, 0, 0, is_vert, rec_threshold, line, avg_conf) &&
        ja::is_string_partially_japanese(line.text)) {
        res.full_text = line.text;
        res.lines.push_back(std::move(line));
        res.ok = true;
        return res;
    }

    core::OcrLine line2;
    if (recognize_line_crop(crop, 0, 0, !is_vert, rec_threshold, line2, avg_conf) &&
        ja::is_string_partially_japanese(line2.text)) {
        res.full_text = line2.text;
        res.lines.push_back(std::move(line2));
        res.ok = true;
        return res;
    }

    static constexpr float kAngles[] = {-65.0f, -45.0f, -25.0f, 25.0f, 45.0f, 65.0f};
    float cx = crop.width * 0.5f;
    float cy = crop.height * 0.5f;
    for (float ang : kAngles) {
        auto deskewed = img::extract_rotated_rect_upright(
            crop, cx, cy, static_cast<float>(crop.width), static_cast<float>(crop.height), ang, 1.0f);
        if (deskewed.width <= 4 || deskewed.height <= 4) continue;
        auto r2 = recognize_bgra(deskewed, 0.30f, rec_threshold);
        if (r2.ok && !r2.lines.empty() && ja::is_string_partially_japanese(r2.full_text)) {
            return r2;
        }
    }
    return res;
}

} // namespace yomi::ocr

#else

namespace yomi::ocr {
NeuralMeikiOcr::NeuralMeikiOcr(std::filesystem::path data_dir) : models_dir_(std::move(data_dir) / "models") {}
NeuralMeikiOcr::~NeuralMeikiOcr() = default;
NeuralOcrStatus NeuralMeikiOcr::inspect_models(const std::filesystem::path&) { return {}; }
bool NeuralMeikiOcr::download_neural_pack(const std::filesystem::path&, const std::function<void(double, const std::string&)>&, std::string& out_error) {
    out_error = "ONNX Runtime Windows pack is for Windows 11";
    return false;
}
bool NeuralMeikiOcr::is_available() { return false; }
std::vector<DetBox> NeuralMeikiOcr::detect_boxes(const img::ImageBGRA&, float) { return {}; }
bool NeuralMeikiOcr::recognize_line_crop(const img::ImageBGRA&, int, int, bool, float, core::OcrLine&, float&) { return false; }
NeuralOcrResult NeuralMeikiOcr::recognize_bgra(const img::ImageBGRA&, float, float) { return {false, {}, {}, "Win32 only"}; }
NeuralOcrResult NeuralMeikiOcr::recognize_crop_direct(const img::ImageBGRA&, float) { return {false, {}, {}, "Win32 only"}; }
} // namespace yomi::ocr

#endif
