#include "upscaler.hpp"
#include "ort_shared.hpp"
#include "logger.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <vector>

namespace yomi::sr {

struct NeuralUpscaler::Impl {
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    OrtSessionOptions* opts = nullptr;
    OrtSession* sess = nullptr;
    OrtMemoryInfo* mem = nullptr;
    std::string input_name = "input";
    std::string output_name = "output";
    bool ready = false;
    std::mutex mu;

    ~Impl() {
        if (api) {
            if (sess) api->ReleaseSession(sess);
            if (opts) api->ReleaseSessionOptions(opts);
            if (mem) api->ReleaseMemoryInfo(mem);
        }
    }

    yomi::img::ImageBGRA run_tile_4x(const yomi::img::ImageBGRA& tile) {
        yomi::img::ImageBGRA out;
        if (!ready || !sess || !api || tile.pixels.empty()) return out;
        const int w = tile.width;
        const int h = tile.height;
        const int hw = w * h;
        std::vector<float> inp(static_cast<size_t>(3) * hw);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const size_t pi = (static_cast<size_t>(y) * w + x) * 4;
                const size_t oi = static_cast<size_t>(y) * w + x;
                // BGRA -> RGB float32 [0, 1] NCHW
                inp[0 * hw + oi] = static_cast<float>(tile.pixels[pi + 2]) / 255.0f;
                inp[1 * hw + oi] = static_cast<float>(tile.pixels[pi + 1]) / 255.0f;
                inp[2 * hw + oi] = static_cast<float>(tile.pixels[pi + 0]) / 255.0f;
            }
        }

        int64_t shape[4] = {1, 3, h, w};
        OrtValue* in_tensor = nullptr;
        OrtStatus* st = api->CreateTensorWithDataAsOrtValue(
            mem, inp.data(), inp.size() * sizeof(float), shape, 4,
            ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_tensor);
        if (st || !in_tensor) {
            if (st) api->ReleaseStatus(st);
            return out;
        }

        const char* in_names[] = {input_name.c_str()};
        const char* out_names[] = {output_name.c_str()};
        OrtValue* out_tensor = nullptr;
        st = api->Run(sess, nullptr, in_names, &in_tensor, 1, out_names, 1, &out_tensor);
        api->ReleaseValue(in_tensor);
        if (st || !out_tensor) {
            if (st) api->ReleaseStatus(st);
            return out;
        }

        OrtTensorTypeAndShapeInfo* info = nullptr;
        if (api->GetTensorTypeAndShape(out_tensor, &info) == nullptr && info) {
            size_t ndims = 0;
            api->GetDimensionsCount(info, &ndims);
            if (ndims == 4) {
                int64_t dims[4]{};
                api->GetDimensions(info, dims, 4);
                int oh = static_cast<int>(dims[2]);
                int ow = static_cast<int>(dims[3]);
                float* fdata = nullptr;
                if (oh > 0 && ow > 0 && api->GetTensorMutableData(out_tensor, reinterpret_cast<void**>(&fdata)) == nullptr && fdata) {
                    out.width = ow;
                    out.height = oh;
                    out.pixels.resize(static_cast<size_t>(ow) * oh * 4);
                    const size_t ohw = static_cast<size_t>(ow) * oh;
                    auto clamp_u8 = [](float v) -> uint8_t {
                        v = std::clamp(v, 0.0f, 1.0f);
                        return static_cast<uint8_t>(std::lround(v * 255.0f));
                    };
                    for (int y = 0; y < oh; ++y) {
                        for (int x = 0; x < ow; ++x) {
                            const size_t oi = static_cast<size_t>(y) * ow + x;
                            const size_t pi = oi * 4;
                            out.pixels[pi + 2] = clamp_u8(fdata[0 * ohw + oi]);
                            out.pixels[pi + 1] = clamp_u8(fdata[1 * ohw + oi]);
                            out.pixels[pi + 0] = clamp_u8(fdata[2 * ohw + oi]);
                            out.pixels[pi + 3] = 255;
                        }
                    }
                }
            }
            api->ReleaseTensorTypeAndShapeInfo(info);
        }
        api->ReleaseValue(out_tensor);
        return out;
    }
};

NeuralUpscaler::NeuralUpscaler() : impl_(std::make_unique<Impl>()) {}
NeuralUpscaler::~NeuralUpscaler() = default;

bool NeuralUpscaler::load_from_dir(const std::filesystem::path& data_dir) {
    std::lock_guard<std::mutex> lk(impl_->mu);
    if (impl_->ready) return true;

    auto model_path = data_dir / "models" / "realesr_general_x4v3.onnx";
    if (!std::filesystem::exists(model_path)) {
        YOMI_WARN("UPSCALER", "Model not found: " + model_path.string());
        return false;
    }

    auto& rt = yomi::ocr::OrtSharedRuntime::instance();
    if (!rt.ensure_initialized(data_dir / "models")) {
        YOMI_WARN("UPSCALER", "ONNX Runtime failed to initialize for upscaler.");
        return false;
    }
    impl_->api = rt.api();
    impl_->env = rt.env();
    if (!impl_->api || !impl_->env) return false;

    if (impl_->api->CreateSessionOptions(&impl_->opts) != nullptr) return false;
    impl_->api->SetIntraOpNumThreads(impl_->opts, 4);
    impl_->api->SetSessionGraphOptimizationLevel(impl_->opts, ORT_ENABLE_ALL);
    if (impl_->api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &impl_->mem) != nullptr) return false;

#ifdef _WIN32
    std::wstring wpath = model_path.wstring();
    OrtStatus* st = impl_->api->CreateSession(impl_->env, wpath.c_str(), impl_->opts, &impl_->sess);
#else
    std::string spath = model_path.string();
    OrtStatus* st = impl_->api->CreateSession(impl_->env, spath.c_str(), impl_->opts, &impl_->sess);
#endif
    if (st || !impl_->sess) {
        if (st) {
            YOMI_ERR("UPSCALER", std::string("CreateSession failed: ") + impl_->api->GetErrorMessage(st));
            impl_->api->ReleaseStatus(st);
        }
        return false;
    }

    // Query actual input/output tensor names dynamically
    OrtAllocator* alloc = nullptr;
    if (impl_->api->GetAllocatorWithDefaultOptions(&alloc) == nullptr && alloc) {
        char* in_name = nullptr;
        char* out_name = nullptr;
        if (impl_->api->SessionGetInputName(impl_->sess, 0, alloc, &in_name) == nullptr && in_name) {
            impl_->input_name = in_name;
            alloc->Free(alloc, in_name);
        }
        if (impl_->api->SessionGetOutputName(impl_->sess, 0, alloc, &out_name) == nullptr && out_name) {
            impl_->output_name = out_name;
            alloc->Free(alloc, out_name);
        }
    }

    impl_->ready = true;
    YOMI_INFO("UPSCALER", "Loaded Real-ESRGAN General x4v3 ONNX (0 MB VRAM CPU) in=" + impl_->input_name + " out=" + impl_->output_name);
    return true;
}

bool NeuralUpscaler::is_ready() const {
    return impl_ && impl_->ready;
}

yomi::img::ImageBGRA NeuralUpscaler::upscale(const yomi::img::ImageBGRA& src, int target_scale) {
    if (src.pixels.empty()) return {};
    std::lock_guard<std::mutex> lk(impl_->mu);
    if (!impl_->ready) {
        // Fallback crisp bicubic-style resize if model unavailable
        int sc = std::clamp(target_scale, 2, 4);
        return yomi::img::resize_bilinear_bgra(src, src.width * sc, src.height * sc);
    }

    // Limit max input dimension to 512px for responsive CPU inference (<1s)
    yomi::img::ImageBGRA work = src;
    if (work.width > 512 || work.height > 512) {
        float s = 512.0f / static_cast<float>(std::max(work.width, work.height));
        work = yomi::img::resize_bilinear_bgra(work, std::max(1, static_cast<int>(std::lround(work.width * s))),
                                          std::max(1, static_cast<int>(std::lround(work.height * s))));
    }

    // Tiled 4x super-resolution (tile=192, pad=12) for smooth memory & seam-free stitching
    constexpr int kTile = 192;
    constexpr int kPad = 12;
    const int out_w = work.width * 4;
    const int out_h = work.height * 4;
    yomi::img::ImageBGRA sr4;
    sr4.width = out_w;
    sr4.height = out_h;
    sr4.pixels.assign(static_cast<size_t>(out_w) * out_h * 4, 255);

    for (int ty = 0; ty < work.height; ty += kTile) {
        for (int tx = 0; tx < work.width; tx += kTile) {
            int x0 = std::max(0, tx - kPad);
            int y0 = std::max(0, ty - kPad);
            int x1 = std::min(work.width, tx + kTile + kPad);
            int y1 = std::min(work.height, ty + kTile + kPad);

            yomi::img::ImageBGRA tile = yomi::img::crop_bgra(work, x0, y0, x1 - x0, y1 - y0);
            yomi::img::ImageBGRA up = impl_->run_tile_4x(tile);
            if (up.pixels.empty()) continue;

            int valid_x0 = (tx - x0) * 4;
            int valid_y0 = (ty - y0) * 4;
            int copy_w = std::min(kTile, work.width - tx) * 4;
            int copy_h = std::min(kTile, work.height - ty) * 4;

            for (int row = 0; row < copy_h; ++row) {
                int sy = valid_y0 + row;
                int dy = ty * 4 + row;
                if (sy < 0 || sy >= up.height || dy < 0 || dy >= sr4.height) continue;
                int max_w = std::min({copy_w, up.width - valid_x0, sr4.width - tx * 4});
                if (max_w <= 0) continue;
                const uint8_t* sp = &up.pixels[(static_cast<size_t>(sy) * up.width + valid_x0) * 4];
                uint8_t* dp = &sr4.pixels[(static_cast<size_t>(dy) * sr4.width + tx * 4) * 4];
                std::copy(sp, sp + static_cast<size_t>(max_w) * 4, dp);
            }
        }
    }

    if (target_scale <= 2) {
        return yomi::img::resize_bilinear_bgra(sr4, work.width * 2, work.height * 2);
    }
    return sr4;
}

} // namespace yomi::sr
