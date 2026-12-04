// SPDX-License-Identifier: GPL-3.0-or-later
#include "manga_ocr.hpp"
#include "logger.hpp"
#include "ort_shared.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>

#ifdef _WIN32

namespace yomi::ocr {

namespace {

inline float sample_gray_bilinear(const img::ImageBGRA& src, float fx, float fy) {
    fx = std::clamp(fx, 0.0f, static_cast<float>(src.width - 1));
    fy = std::clamp(fy, 0.0f, static_cast<float>(src.height - 1));
    int x0 = static_cast<int>(fx);
    int y0 = static_cast<int>(fy);
    int x1 = std::min(x0 + 1, src.width - 1);
    int y1 = std::min(y0 + 1, src.height - 1);
    float dx = fx - x0;
    float dy = fy - y0;
    auto luma = [&](int x, int y) -> float {
        const uint8_t* p = &src.pixels[(static_cast<size_t>(y) * src.width + x) * 4];
        return 0.114f * p[0] + 0.587f * p[1] + 0.299f * p[2];
    };
    float w00 = (1.0f - dx) * (1.0f - dy);
    float w10 = dx * (1.0f - dy);
    float w01 = (1.0f - dx) * dy;
    float w11 = dx * dy;
    return luma(x0, y0) * w00 + luma(x1, y0) * w10 + luma(x0, y1) * w01 + luma(x1, y1) * w11;
}

} // namespace

MangaOcrInt8::MangaOcrInt8(std::filesystem::path data_dir)
    : models_dir_(std::move(data_dir) / "models") {}

MangaOcrInt8::~MangaOcrInt8() {
    unload();
}

MangaOcrStatus MangaOcrInt8::inspect_models(const std::filesystem::path& data_dir) {
    MangaOcrStatus st;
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
    check_file("manga_ocr_encoder_int8.onnx", st.encoder_present, 10000000);
    check_file("manga_ocr_decoder_int8.onnx", st.decoder_present, 5000000);
    check_file("manga_ocr_vocab.txt", st.vocab_present, 5000);
    st.ready = st.dll_present && st.encoder_present && st.decoder_present && st.vocab_present;
    return st;
}

void MangaOcrInt8::ensure_loaded() {
    if (ready_ || load_attempted_) return;
    load_attempted_ = true;

    auto st = inspect_models(models_dir_.parent_path());
    if (!st.ready) return;

    vocab_.clear();
    {
        std::ifstream ifs(models_dir_ / "manga_ocr_vocab.txt", std::ios::binary);
        if (!ifs) return;
        std::string line;
        while (std::getline(ifs, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            vocab_.push_back(line);
        }
    }
    if (vocab_.size() < 1000) {
        YOMI_ERR("MANGA_OCR", "manga_ocr_vocab.txt too small: " + std::to_string(vocab_.size()));
        return;
    }

    auto& rt = OrtSharedRuntime::instance();
    if (!rt.ensure_initialized(models_dir_)) return;

    const OrtApi* api = rt.api();
    OrtEnv* env = rt.env();
    OrtSessionOptions* opts = rt.opts();

    OrtSession *s_enc = nullptr, *s_dec = nullptr;
    OrtStatus* st1 = api->CreateSession(env, (models_dir_ / "manga_ocr_encoder_int8.onnx").wstring().c_str(), opts, &s_enc);
    OrtStatus* st2 = api->CreateSession(env, (models_dir_ / "manga_ocr_decoder_int8.onnx").wstring().c_str(), opts, &s_dec);
    if (st1 || st2 || !s_enc || !s_dec) {
        OrtSharedRuntime::check_status(api, st1, "MANGA_OCR");
        OrtSharedRuntime::check_status(api, st2, "MANGA_OCR");
        if (s_enc) api->ReleaseSession(s_enc);
        if (s_dec) api->ReleaseSession(s_dec);
        return;
    }

    enc_session_ = s_enc;
    dec_session_ = s_dec;
    ready_ = true;
    YOMI_INFO("MANGA_OCR", "Manga-OCR INT8 (ViT Encoder + Japanese BERT Decoder, vocab=" + std::to_string(vocab_.size()) + ") loaded offline!");
}

void MangaOcrInt8::unload() {
    const OrtApi* api = OrtSharedRuntime::instance().api();
    if (api) {
        if (enc_session_) api->ReleaseSession(reinterpret_cast<OrtSession*>(enc_session_));
        if (dec_session_) api->ReleaseSession(reinterpret_cast<OrtSession*>(dec_session_));
    }
    enc_session_ = dec_session_ = nullptr;
    ready_ = false;
}

bool MangaOcrInt8::is_available() {
    if (!ready_ && !load_attempted_) ensure_loaded();
    return ready_;
}

bool MangaOcrInt8::recognize_crop(
    const img::ImageBGRA& crop, std::string& out_text, float& out_avg_conf, int max_tokens) {
    out_text.clear();
    out_avg_conf = 0.0f;
    if (!is_available() || crop.width <= 2 || crop.height <= 2) return false;

    constexpr int kImgSize = 224;
    constexpr size_t kPlane = kImgSize * kImgSize;
    std::vector<float> px_buf(3 * kPlane, 0.0f);

    float sx = static_cast<float>(crop.width) / static_cast<float>(kImgSize);
    float sy = static_cast<float>(crop.height) / static_cast<float>(kImgSize);
    for (int y = 0; y < kImgSize; ++y) {
        float fy = (y + 0.5f) * sy - 0.5f;
        for (int x = 0; x < kImgSize; ++x) {
            float fx = (x + 0.5f) * sx - 0.5f;
            float g = sample_gray_bilinear(crop, fx, fy);
            float norm = (g / 255.0f - 0.5f) / 0.5f;
            size_t idx = static_cast<size_t>(y) * kImgSize + x;
            px_buf[0 * kPlane + idx] = norm;
            px_buf[1 * kPlane + idx] = norm;
            px_buf[2 * kPlane + idx] = norm;
        }
    }

    const OrtApi* api = OrtSharedRuntime::instance().api();
    OrtMemoryInfo* mem_info = nullptr;
    if (api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_info) != nullptr || !mem_info) return false;

    // 1. Run ViT Encoder
    int64_t enc_in_shape[4] = {1, 3, kImgSize, kImgSize};
    OrtValue* enc_in = nullptr;
    api->CreateTensorWithDataAsOrtValue(mem_info, px_buf.data(), px_buf.size() * sizeof(float),
                                       enc_in_shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &enc_in);

    std::vector<std::string> enc_in_names, enc_out_names;
    OrtSharedRuntime::query_io_names(api, reinterpret_cast<OrtSession*>(enc_session_), enc_in_names, enc_out_names);
    if (!enc_in || enc_in_names.empty() || enc_out_names.empty()) {
        if (enc_in) api->ReleaseValue(enc_in);
        api->ReleaseMemoryInfo(mem_info);
        return false;
    }

    const char* e_in = enc_in_names[0].c_str();
    const char* e_out = enc_out_names[0].c_str();
    OrtValue* enc_out = nullptr;
    OrtStatus* st_enc = api->Run(reinterpret_cast<OrtSession*>(enc_session_), nullptr,
                                 &e_in, &enc_in, 1, &e_out, 1, &enc_out);
    api->ReleaseValue(enc_in);
    if (st_enc || !enc_out) {
        OrtSharedRuntime::check_status(api, st_enc, "MANGA_OCR");
        if (enc_out) api->ReleaseValue(enc_out);
        api->ReleaseMemoryInfo(mem_info);
        return false;
    }

    // 2. Autoregressive Japanese BERT Decoding ([CLS]=2, [SEP]=3)
    std::vector<std::string> dec_in_names, dec_out_names;
    OrtSharedRuntime::query_io_names(api, reinterpret_cast<OrtSession*>(dec_session_), dec_in_names, dec_out_names);
    if (dec_in_names.size() < 2 || dec_out_names.empty()) {
        api->ReleaseValue(enc_out);
        api->ReleaseMemoryInfo(mem_info);
        return false;
    }

    // Match input_ids vs encoder_hidden_states robustly by name
    int ids_idx = (dec_in_names[0].find("input_ids") != std::string::npos) ? 0 : 1;
    int hs_idx = 1 - ids_idx;
    const char* d_in_names[2] = {dec_in_names[0].c_str(), dec_in_names[1].c_str()};
    const char* d_out_name = dec_out_names[0].c_str();

    std::vector<int64_t> token_ids;
    token_ids.reserve(static_cast<size_t>(max_tokens) + 2);
    token_ids.push_back(2); // [CLS]

    double prob_sum = 0.0;
    int prob_cnt = 0;

    for (int step = 0; step < max_tokens; ++step) {
        int64_t ids_shape[2] = {1, static_cast<int64_t>(token_ids.size())};
        OrtValue* ids_val = nullptr;
        api->CreateTensorWithDataAsOrtValue(mem_info, token_ids.data(), token_ids.size() * sizeof(int64_t),
                                           ids_shape, 2, ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &ids_val);
        if (!ids_val) break;

        OrtValue* d_in_vals[2] = {nullptr, nullptr};
        d_in_vals[ids_idx] = ids_val;
        d_in_vals[hs_idx] = enc_out;

        OrtValue* dec_out = nullptr;
        OrtStatus* st_dec = api->Run(reinterpret_cast<OrtSession*>(dec_session_), nullptr,
                                     d_in_names, d_in_vals, 2, &d_out_name, 1, &dec_out);
        api->ReleaseValue(ids_val);
        if (st_dec || !dec_out) {
            OrtSharedRuntime::check_status(api, st_dec, "MANGA_OCR");
            if (dec_out) api->ReleaseValue(dec_out);
            break;
        }

        OrtTensorTypeAndShapeInfo* info = nullptr;
        int64_t next_id = 3;
        float next_prob = 0.0f;
        if (api->GetTensorTypeAndShape(dec_out, &info) == nullptr && info) {
            size_t ndims = 0;
            api->GetDimensionsCount(info, &ndims);
            std::vector<int64_t> dims(ndims, 0);
            api->GetDimensions(info, dims.data(), ndims);
            api->ReleaseTensorTypeAndShapeInfo(info);

            if (ndims == 3 && dims[1] > 0 && dims[2] > 0) {
                int64_t S = dims[1];
                int64_t V = dims[2];
                float* logits = nullptr;
                api->GetTensorMutableData(dec_out, reinterpret_cast<void**>(&logits));
                if (logits) {
                    const float* last_row = logits + (S - 1) * V;
                    int64_t best_v = 0;
                    float max_l = last_row[0];
                    for (int64_t v = 1; v < V; ++v) {
                        if (last_row[v] > max_l) {
                            max_l = last_row[v];
                            best_v = v;
                        }
                    }
                    // Compute softmax probability of argmax token
                    double denom = 0.0;
                    for (int64_t v = 0; v < V; ++v) {
                        denom += std::exp(static_cast<double>(last_row[v] - max_l));
                    }
                    next_id = best_v;
                    next_prob = (denom > 0.0) ? static_cast<float>(1.0 / denom) : 0.0f;
                }
            }
        }
        api->ReleaseValue(dec_out);

        if (next_id == 3) break; // [SEP]
        token_ids.push_back(next_id);
        prob_sum += next_prob;
        ++prob_cnt;
    }

    api->ReleaseValue(enc_out);
    api->ReleaseMemoryInfo(mem_info);

    for (size_t i = 1; i < token_ids.size(); ++i) {
        int64_t tid = token_ids[i];
        if (tid < 0 || static_cast<size_t>(tid) >= vocab_.size()) continue;
        const std::string& tok = vocab_[static_cast<size_t>(tid)];
        if (tok.size() >= 2 && tok.front() == '[' && tok.back() == ']') continue;
        if (tok.size() >= 2 && tok[0] == '#' && tok[1] == '#') {
            out_text.append(tok.substr(2));
        } else {
            out_text.append(tok);
        }
    }
    out_avg_conf = (prob_cnt > 0) ? static_cast<float>(prob_sum / prob_cnt) : 0.0f;
    return !out_text.empty();
}

} // namespace yomi::ocr

#else

namespace yomi::ocr {
MangaOcrInt8::MangaOcrInt8(std::filesystem::path data_dir) : models_dir_(std::move(data_dir) / "models") {}
MangaOcrInt8::~MangaOcrInt8() = default;
MangaOcrStatus MangaOcrInt8::inspect_models(const std::filesystem::path&) { return {}; }
bool MangaOcrInt8::is_available() { return false; }
bool MangaOcrInt8::recognize_crop(const img::ImageBGRA&, std::string&, float&, int) { return false; }
} // namespace yomi::ocr

#endif
