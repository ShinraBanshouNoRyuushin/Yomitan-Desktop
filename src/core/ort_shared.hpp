// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "logger.hpp"

#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#define ORT_NO_EXCEPTIONS
#ifdef _Check_return_
#undef _Check_return_
#endif
#ifdef _In_
#undef _In_
#endif
#ifdef _Out_
#undef _Out_
#endif
#ifdef _Inout_
#undef _Inout_
#endif
#include "../../third_party/onnxruntime/onnxruntime_c_api.h"

namespace yomi::ocr {

enum class ComputeMode {
    Auto,        // Use DirectML GPU if onnxruntime-directml is present, else CPU (0 MB VRAM)
    DirectML,    // Prefer DirectML GPU adapter 0, fallback to CPU if unavailable
    CpuZeroVram  // Strict 0 MB VRAM CPU-only Gaming Mode
};

inline ComputeMode parse_compute_mode(const std::string& s) {
    if (s == "directml" || s == "gpu") return ComputeMode::DirectML;
    if (s == "cpu" || s == "cpu_zero_vram" || s == "zero_vram") return ComputeMode::CpuZeroVram;
    return ComputeMode::Auto;
}

inline std::string compute_mode_to_string(ComputeMode m) {
    switch (m) {
        case ComputeMode::DirectML: return "directml";
        case ComputeMode::CpuZeroVram: return "cpu_zero_vram";
        case ComputeMode::Auto:
        default: return "auto";
    }
}

// Shared singleton ONNX Runtime loader supporting both DirectML GPU acceleration
// (when onnxruntime-directml is bundled) and strict 0 MB VRAM CPU-only Gaming Mode.
class OrtSharedRuntime {
public:
    static OrtSharedRuntime& instance() {
        static OrtSharedRuntime inst;
        return inst;
    }

    void set_compute_mode(ComputeMode mode) {
        std::lock_guard<std::mutex> lk(mu_);
        requested_mode_ = mode;
    }

    ComputeMode compute_mode() const {
        std::lock_guard<std::mutex> lk(mu_);
        return requested_mode_;
    }

    bool using_directml() const {
        std::lock_guard<std::mutex> lk(mu_);
        return dml_active_;
    }

    std::string active_provider_label() const {
        std::lock_guard<std::mutex> lk(mu_);
        if (dml_active_) return "DirectML GPU";
        return "CPU (0 MB VRAM)";
    }

    bool ensure_initialized(const std::filesystem::path& models_dir) {
        std::lock_guard<std::mutex> lk(mu_);
        if (ready_) return true;
        if (attempted_) return false;
        attempted_ = true;

        std::error_code ec;
        auto dll_path = models_dir / "onnxruntime.dll";
        if (!std::filesystem::exists(dll_path, ec)) {
            YOMI_WARN("ORT", "onnxruntime.dll not found in " + models_dir.string());
            return false;
        }

        std::wstring wpath = dll_path.wstring();
        HMODULE dll = LoadLibraryExW(wpath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!dll) {
            YOMI_ERR("ORT", "LoadLibraryExW failed for onnxruntime.dll (err=" + std::to_string(GetLastError()) + ")");
            return false;
        }
        dll_ = dll;

        using FnOrtGetApiBase = const OrtApiBase*(ORT_API_CALL*)();
        auto get_base = reinterpret_cast<FnOrtGetApiBase>(reinterpret_cast<void*>(GetProcAddress(dll, "OrtGetApiBase")));
        if (!get_base) {
            YOMI_ERR("ORT", "OrtGetApiBase export missing in onnxruntime.dll");
            return false;
        }

        const OrtApiBase* base = get_base();
        const OrtApi* api = base ? base->GetApi(ORT_API_VERSION) : nullptr;
        if (!api && base) api = base->GetApi(20);
        if (!api) {
            YOMI_ERR("ORT", "ORT API version negotiation failed");
            return false;
        }
        api_ = api;

        OrtEnv* env = nullptr;
        if (api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "YomiTanHybridOCR", &env) != nullptr || !env) {
            YOMI_ERR("ORT", "CreateEnv failed");
            return false;
        }
        env_ = env;

        OrtSessionOptions* opts = nullptr;
        if (api->CreateSessionOptions(&opts) != nullptr || !opts) {
            YOMI_ERR("ORT", "CreateSessionOptions failed");
            return false;
        }
        api->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_ALL);
        api->SetIntraOpNumThreads(opts, 4);
        api->AddSessionConfigEntry(opts, "session.intra_op.allow_spinning", "0");
        api->AddSessionConfigEntry(opts, "session.inter_op.allow_spinning", "0");

        // Optional DirectML GPU Execution Provider (skipped strictly when CpuZeroVram Gaming Mode is active)
        dml_active_ = false;
        if (requested_mode_ != ComputeMode::CpuZeroVram) {
            using FnAppendDml = OrtStatus*(ORT_API_CALL*)(OrtSessionOptions*, int);
            auto append_dml = reinterpret_cast<FnAppendDml>(
                reinterpret_cast<void*>(GetProcAddress(dll, "OrtSessionOptionsAppendExecutionProvider_DML")));
            if (append_dml) {
                api->DisableMemPattern(opts);
                api->SetSessionExecutionMode(opts, ORT_SEQUENTIAL);
                OrtStatus* dml_st = append_dml(opts, 0);
                if (!dml_st) {
                    dml_active_ = true;
                    YOMI_INFO("ORT", "DirectML GPU Execution Provider attached (adapter 0)");
                } else {
                    const char* msg = api->GetErrorMessage(dml_st);
                    YOMI_WARN("ORT", std::string("DirectML init fallback to CPU: ") + (msg ? msg : "unknown"));
                    api->ReleaseStatus(dml_st);
                }
            } else {
                YOMI_INFO("ORT", "DirectML export not present in bundled onnxruntime.dll; using CPU (0 MB VRAM)");
            }
        }

        opts_ = opts;
        ready_ = true;
        YOMI_INFO("ORT", std::string("Shared ONNX Runtime initialized -> ") + (dml_active_ ? "DirectML GPU" : "CPU (0 MB VRAM, 4 threads)"));
        return true;
    }

    const OrtApi* api() const { return api_; }
    OrtEnv* env() const { return env_; }
    OrtSessionOptions* opts() const { return opts_; }
    bool is_ready() const { return ready_; }

    static void check_status(const OrtApi* api, OrtStatus* st, const char* tag) {
        if (st && api) {
            const char* msg = api->GetErrorMessage(st);
            YOMI_WARN(tag, std::string("ORT status: ") + (msg ? msg : "unknown"));
            api->ReleaseStatus(st);
        }
    }

    static void query_io_names(
        const OrtApi* api,
        OrtSession* session,
        std::vector<std::string>& in_names,
        std::vector<std::string>& out_names) {
        in_names.clear();
        out_names.clear();
        if (!api || !session) return;
        OrtAllocator* alloc = nullptr;
        if (api->GetAllocatorWithDefaultOptions(&alloc) != nullptr || !alloc) return;
        size_t n_in = 0, n_out = 0;
        if (api->SessionGetInputCount(session, &n_in) == nullptr) {
            for (size_t i = 0; i < n_in; ++i) {
                char* name = nullptr;
                if (api->SessionGetInputName(session, i, alloc, &name) == nullptr && name) {
                    in_names.emplace_back(name);
                    (void)api->AllocatorFree(alloc, name);
                }
            }
        }
        if (api->SessionGetOutputCount(session, &n_out) == nullptr) {
            for (size_t i = 0; i < n_out; ++i) {
                char* name = nullptr;
                if (api->SessionGetOutputName(session, i, alloc, &name) == nullptr && name) {
                    out_names.emplace_back(name);
                    (void)api->AllocatorFree(alloc, name);
                }
            }
        }
    }

private:
    OrtSharedRuntime() = default;
    ~OrtSharedRuntime() {
        if (api_) {
            if (opts_) api_->ReleaseSessionOptions(opts_);
            if (env_) api_->ReleaseEnv(env_);
        }
        if (dll_) FreeLibrary(dll_);
    }

    mutable std::mutex mu_;
    ComputeMode requested_mode_ = ComputeMode::Auto;
    bool dml_active_ = false;
    bool attempted_ = false;
    bool ready_ = false;
    HMODULE dll_ = nullptr;
    const OrtApi* api_ = nullptr;
    OrtEnv* env_ = nullptr;
    OrtSessionOptions* opts_ = nullptr;
};

} // namespace yomi::ocr

#endif
