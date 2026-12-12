// SPDX-License-Identifier: GPL-3.0-or-later
#include "ndlocr_v2.hpp"
#include "logger.hpp"
#include "ort_shared.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace yomi::ocr {

namespace {
constexpr const char* kNdlParseqFile = "ndlocr_v2_parseq.onnx";
constexpr const char* kNdlCharsetFile = "ndlocr_v2_charset.txt";
constexpr int kInputW = 384;
constexpr int kInputH = 24;
} // namespace

NdlOcrV2Parseq::NdlOcrV2Parseq(std::filesystem::path data_dir)
    : models_dir_(std::move(data_dir) / "models") {}

NdlOcrV2Parseq::~NdlOcrV2Parseq() {
    unload();
}

NdlOcrV2Status NdlOcrV2Parseq::inspect_models(const std::filesystem::path& data_dir) {
    NdlOcrV2Status st;
    std::filesystem::path mdir = data_dir / "models";
    std::error_code ec;
    auto check_sz = [&](const char* fn, uint64_t min_bytes, bool& flag) {
        auto p = mdir / fn;
        if (std::filesystem::exists(p, ec)) {
            uint64_t sz = std::filesystem::file_size(p, ec);
            if (!ec && sz >= min_bytes) {
                flag = true;
                st.total_bytes += sz;
            }
        }
    };
    check_sz("onnxruntime.dll", 1024 * 1024, st.dll_present);
    check_sz(kNdlParseqFile, 5 * 1024 * 1024, st.rec_present);
    check_sz(kNdlCharsetFile, 1024, st.charset_present);
#ifndef _WIN32
    st.dll_present = true;
#endif
    st.ready = st.dll_present && st.rec_present && st.charset_present;
    return st;
}

bool NdlOcrV2Parseq::is_available() {
    ensure_loaded();
    return ready_;
}

void NdlOcrV2Parseq::unload() {
#ifdef _WIN32
    if (rec_session_) {
        auto& rt = OrtSharedRuntime::instance();
        if (rt.api()) {
            rt.api()->ReleaseSession(static_cast<OrtSession*>(rec_session_));
        }
        rec_session_ = nullptr;
    }
#endif
    ready_ = false;
}

void NdlOcrV2Parseq::ensure_loaded() {
    if (load_attempted_) return;
    load_attempted_ = true;

#ifdef _WIN32
    auto st = inspect_models(models_dir_.parent_path());
    if (!st.ready) {
        YOMI_INFO("NDLOCR_V2", "NDLOCR-Lite v2.0.0 PARSeq files not present in " + models_dir_.string());
        return;
    }

    // Load UTF-8 character set (7,141 Japanese + English + handwriting characters)
    {
        std::ifstream ifs(models_dir_ / kNdlCharsetFile, std::ios::binary);
        if (!ifs) return;
        std::ostringstream ss;
        ss << ifs.rdbuf();
        auto cps = utf8::decode(ss.str());
        charset_.clear();
        charset_.reserve(cps.size());
        for (char32_t cp : cps) {
            charset_.push_back(utf8::encode_one(cp));
        }
    }
    if (charset_.size() < 1000) {
        YOMI_ERR("NDLOCR_V2", "Charset too small: " + std::to_string(charset_.size()));
        return;
    }

    auto& rt = OrtSharedRuntime::instance();
    if (!rt.ensure_initialized(models_dir_)) {
        YOMI_ERR("NDLOCR_V2", "OrtSharedRuntime load failed");
        return;
    }

    OrtSessionOptions* opts = nullptr;
    if (rt.api()->CreateSessionOptions(&opts) != nullptr) return;
    rt.api()->SetIntraOpNumThreads(opts, 4);
    rt.api()->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_ALL);

    std::wstring wpath = (models_dir_ / kNdlParseqFile).wstring();
    OrtSession* sess = nullptr;
    OrtStatus* status = rt.api()->CreateSession(rt.env(), wpath.c_str(), opts, &sess);
    rt.api()->ReleaseSessionOptions(opts);
    if (status != nullptr || !sess) {
        if (status) {
            YOMI_ERR("NDLOCR_V2", std::string("CreateSession failed: ") + rt.api()->GetErrorMessage(status));
            rt.api()->ReleaseStatus(status);
        }
        return;
    }

    rec_session_ = sess;
    ready_ = true;
    YOMI_INFO("NDLOCR_V2", "NDLOCR-Lite v2.0.0 PARSeq loaded offline (0 MB VRAM, charset=" +
                           std::to_string(charset_.size()) + ")");
#endif
}

bool NdlOcrV2Parseq::recognize_crop(
    const img::ImageBGRA& crop,
    std::string& out_text,
    float& out_avg_conf) {
    out_text.clear();
    out_avg_conf = 0.0f;
    ensure_loaded();
#ifdef _WIN32
    if (!ready_ || !rec_session_ || crop.width <= 1 || crop.height <= 1 || crop.pixels.empty()) {
        return false;
    }

    // Official NDLOCR-Lite v2.0.0 PARSeq preprocessing:
    // 1. If vertical (h > w * 0.8), rotate 90 degrees CCW so top-to-bottom reads left-to-right!
    img::ImageBGRA oriented = (crop.height > static_cast<int>(crop.width * 0.8f))
        ? img::rotate_90_ccw(crop)
        : crop;
    img::ImageBGRA resized = img::resize_bilinear_bgra(oriented, kInputW, kInputH);
    if (resized.width != kInputW || resized.height != kInputH) return false;

    // 2. BGR -> RGB, normalize (val / 127.5f) - 1.0f, NCHW [1, 3, 24, 384]
    const size_t plane = static_cast<size_t>(kInputW) * static_cast<size_t>(kInputH);
    std::vector<float> tensor(3 * plane);
    for (size_t i = 0; i < plane; ++i) {
        float b = static_cast<float>(resized.pixels[i * 4 + 0]) / 127.5f - 1.0f;
        float g = static_cast<float>(resized.pixels[i * 4 + 1]) / 127.5f - 1.0f;
        float r = static_cast<float>(resized.pixels[i * 4 + 2]) / 127.5f - 1.0f;
        tensor[0 * plane + i] = r;
        tensor[1 * plane + i] = g;
        tensor[2 * plane + i] = b;
    }

    auto& rt = OrtSharedRuntime::instance();
    OrtMemoryInfo* mem_info = nullptr;
    if (rt.api()->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_info) != nullptr) return false;

    int64_t dims[4] = {1, 3, kInputH, kInputW};
    OrtValue* input_val = nullptr;
    OrtStatus* st = rt.api()->CreateTensorWithDataAsOrtValue(
        mem_info, tensor.data(), tensor.size() * sizeof(float), dims, 4,
        ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &input_val);
    rt.api()->ReleaseMemoryInfo(mem_info);
    if (st != nullptr || !input_val) {
        if (st) rt.api()->ReleaseStatus(st);
        return false;
    }

    const char* in_names[1] = {"images"};
    const char* out_names[1] = {"21190"};
    OrtValue* out_val = nullptr;
    st = rt.api()->Run(static_cast<OrtSession*>(rec_session_), nullptr, in_names, &input_val, 1, out_names, 1, &out_val);
    rt.api()->ReleaseValue(input_val);
    if (st != nullptr || !out_val) {
        if (st) {
            YOMI_WARN("NDLOCR_V2", std::string("Run failed: ") + rt.api()->GetErrorMessage(st));
            rt.api()->ReleaseStatus(st);
        }
        return false;
    }

    OrtTensorTypeAndShapeInfo* info = nullptr;
    if (rt.api()->GetTensorTypeAndShape(out_val, &info) != nullptr || !info) {
        rt.api()->ReleaseValue(out_val);
        return false;
    }
    size_t ndims = 0;
    rt.api()->GetDimensionsCount(info, &ndims);
    std::vector<int64_t> odims(ndims);
    rt.api()->GetDimensions(info, odims.data(), ndims);
    rt.api()->ReleaseTensorTypeAndShapeInfo(info);

    float* logits = nullptr;
    if (ndims != 3 || odims[1] <= 0 || odims[2] <= 1 ||
        rt.api()->GetTensorMutableData(out_val, reinterpret_cast<void**>(&logits)) != nullptr || !logits) {
        rt.api()->ReleaseValue(out_val);
        return false;
    }

    const int64_t seq_len = odims[1];
    const int64_t vocab_sz = odims[2];
    double conf_sum = 0.0;
    int conf_cnt = 0;

    for (int64_t t = 0; t < seq_len; ++t) {
        const float* row = logits + t * vocab_sz;
        int64_t best_id = 0;
        float best_val = row[0];
        for (int64_t c = 1; c < vocab_sz; ++c) {
            if (row[c] > best_val) {
                best_val = row[c];
                best_id = c;
            }
        }
        if (best_id == 0) break; // EOS
        if (best_id >= 1 && static_cast<size_t>(best_id - 1) < charset_.size()) {
            // Softmax confidence estimate for winning logit
            double sum_exp = 0.0;
            for (int64_t c = 0; c < vocab_sz; ++c) {
                sum_exp += std::exp(static_cast<double>(row[c] - best_val));
            }
            double prob = (sum_exp > 0.0) ? (1.0 / sum_exp) : 0.85;
            out_text.append(charset_[static_cast<size_t>(best_id - 1)]);
            conf_sum += prob;
            ++conf_cnt;
        }
    }

    rt.api()->ReleaseValue(out_val);
    if (conf_cnt > 0) {
        out_avg_conf = static_cast<float>(conf_sum / conf_cnt);
        return !out_text.empty();
    }
    return false;
#else
    (void)crop;
    return false;
#endif
}

} // namespace yomi::ocr
