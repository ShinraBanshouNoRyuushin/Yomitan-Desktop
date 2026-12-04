// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <EventToken.h>
#include <WebView2.h>

#include <filesystem>
#include <functional>
#include <string>

namespace yomi::wv2 {

using MessageCallback = std::function<void(const std::string& json_utf8)>;
using ReadyCallback = std::function<void(bool ok, const std::string& error)>;

class WebViewEnvironment {
public:
    WebViewEnvironment() = default;
    ~WebViewEnvironment();

    WebViewEnvironment(const WebViewEnvironment&) = delete;
    WebViewEnvironment& operator=(const WebViewEnvironment&) = delete;

    // Dynamically loads WebView2Loader.dll next to executable and creates shared WebView2 environment
    bool initialize_async(
        const std::filesystem::path& loader_dll_path,
        const std::filesystem::path& user_data_dir,
        ReadyCallback on_ready);

    [[nodiscard]] ICoreWebView2Environment* raw() const { return env_; }
    void set_raw(ICoreWebView2Environment* env);

private:
    HMODULE loader_mod_ = nullptr;
    ICoreWebView2Environment* env_ = nullptr;
};

class EmbeddedWebView {
public:
    EmbeddedWebView() = default;
    ~EmbeddedWebView();

    EmbeddedWebView(const EmbeddedWebView&) = delete;
    EmbeddedWebView& operator=(const EmbeddedWebView&) = delete;

    bool create_async(
        ICoreWebView2Environment* env,
        HWND parent_hwnd,
        const std::filesystem::path& yomitan_root_dir,
        const std::string& init_shim_js_utf8,
        const std::string& initial_url_utf8,
        bool is_popup,
        MessageCallback on_message,
        ReadyCallback on_ready);

    void resize_to_parent();
    void set_visible(bool visible);
    void post_json(const std::string& json_utf8);
    void navigate(const std::string& url_utf8);
    [[nodiscard]] bool is_ready() const { return webview_ != nullptr; }

    // Internal callback hooks (external linkage for MinGW-w64 COM safety)
    void attach_controller(
        ICoreWebView2Controller* controller,
        const std::filesystem::path& yomitan_root_dir,
        const std::string& init_shim_js_utf8,
        const std::string& initial_url_utf8,
        bool is_popup,
        MessageCallback on_message,
        ReadyCallback on_ready);

private:
    HWND parent_hwnd_ = nullptr;
    ICoreWebView2Controller* controller_ = nullptr;
    ICoreWebView2* webview_ = nullptr;
    EventRegistrationToken msg_token_{};
    EventRegistrationToken new_win_token_{};
};

} // namespace yomi::wv2
#endif
