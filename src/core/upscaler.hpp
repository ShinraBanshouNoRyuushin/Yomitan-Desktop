#pragma once
#include "image_utils.hpp"
#include <filesystem>
#include <memory>
#include <string>

namespace yomi::sr {

// Local 0-VRAM CPU Neural Image Upscaler powered by Real-ESRGAN General x4v3 (SRVGGNetCompact, 4.7 MB ONNX).
class NeuralUpscaler {
public:
    NeuralUpscaler();
    ~NeuralUpscaler();

    bool load_from_dir(const std::filesystem::path& data_dir);
    bool is_ready() const;
    std::string model_name() const { return "Real-ESRGAN General x4v3 (0 MB VRAM CPU)"; }

    // Upscales BGRA image using 4x neural super-resolution with tiled CPU inference.
    // target_scale: 2 (4x SR then crisp Lanczos/box downsample to 2x) or 4 (full 4x SR).
    yomi::img::ImageBGRA upscale(const yomi::img::ImageBGRA& src, int target_scale = 2);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yomi::sr
