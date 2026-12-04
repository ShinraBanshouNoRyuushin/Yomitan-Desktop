// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef _WIN32
#include "webview_host.hpp"
#include "core/logger.hpp"

#include <atomic>
#include <cstring>
#include <utility>

namespace yomi::wv2 {

namespace detail {

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string wide_to_utf8(const wchar_t* ws) {
    if (!ws || !*ws) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), n, nullptr, nullptr);
    return out;
}

// External-linkage COM handler classes (never anonymous namespace — prevents MinGW -O2 devirtualization bugs)
class EnvCompletedHandler final : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
public:
    EnvCompletedHandler(WebViewEnvironment* owner, ReadyCallback cb)
        : owner_(owner), cb_(std::move(cb)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Environment* env) override {
        if (SUCCEEDED(result) && env) {
            owner_->set_raw(env);
            if (cb_) cb_(true, "");
        } else {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "CreateCoreWebView2Environment failed (hr=0x%08lX)", static_cast<unsigned long>(result));
            YOMI_ERR("WEBVIEW2", buf);
            if (cb_) cb_(false, buf);
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
    WebViewEnvironment* owner_;
    ReadyCallback cb_;
};

class ControllerCompletedHandler final : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
public:
    ControllerCompletedHandler(
        EmbeddedWebView* owner,
        std::filesystem::path yomitan_root,
        std::string init_js,
        std::string initial_url,
        bool is_popup,
        MessageCallback on_msg,
        ReadyCallback on_ready)
        : owner_(owner),
          yomitan_root_(std::move(yomitan_root)),
          init_js_(std::move(init_js)),
          initial_url_(std::move(initial_url)),
          is_popup_(is_popup),
          on_msg_(std::move(on_msg)),
          on_ready_(std::move(on_ready)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Controller* controller) override {
        if (SUCCEEDED(result) && controller) {
            owner_->attach_controller(controller, yomitan_root_, init_js_, initial_url_, is_popup_, std::move(on_msg_), std::move(on_ready_));
        } else {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "CreateCoreWebView2Controller failed (hr=0x%08lX)", static_cast<unsigned long>(result));
            YOMI_ERR("WEBVIEW2", buf);
            if (on_ready_) on_ready_(false, buf);
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
    EmbeddedWebView* owner_;
    std::filesystem::path yomitan_root_;
    std::string init_js_;
    std::string initial_url_;
    bool is_popup_;
    MessageCallback on_msg_;
    ReadyCallback on_ready_;
};

class WebMessageHandler final : public ICoreWebView2WebMessageReceivedEventHandler {
public:
    explicit WebMessageHandler(MessageCallback cb) : cb_(std::move(cb)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2WebMessageReceivedEventHandler)) {
            *ppv = static_cast<ICoreWebView2WebMessageReceivedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) override {
        if (!args || !cb_) return S_OK;
        LPWSTR raw = nullptr;
        if (SUCCEEDED(args->TryGetWebMessageAsString(&raw)) && raw) {
            std::string utf8 = wide_to_utf8(raw);
            CoTaskMemFree(raw);
            cb_(utf8);
        } else if (SUCCEEDED(args->get_WebMessageAsJson(&raw)) && raw) {
            std::string utf8 = wide_to_utf8(raw);
            CoTaskMemFree(raw);
            cb_(utf8);
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
    MessageCallback cb_;
};

class NewWindowHandler final : public ICoreWebView2NewWindowRequestedEventHandler {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2NewWindowRequestedEventHandler)) {
            *ppv = static_cast<ICoreWebView2NewWindowRequestedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) override {
        if (args) {
            args->put_Handled(TRUE); // Never spawn an external MS Edge window!
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
};

using FnCreateEnvWithOptions = HRESULT(STDAPICALLTYPE*)(
    PCWSTR browserExecutableFolder,
    PCWSTR userDataFolder,
    ICoreWebView2EnvironmentOptions* environmentOptions,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* environmentCreatedHandler);

} // namespace detail

WebViewEnvironment::~WebViewEnvironment() {
    if (env_) {
        env_->Release();
        env_ = nullptr;
    }
    if (loader_mod_) {
        FreeLibrary(loader_mod_);
        loader_mod_ = nullptr;
    }
}

void WebViewEnvironment::set_raw(ICoreWebView2Environment* env) {
    if (env_) env_->Release();
    env_ = env;
    if (env_) env_->AddRef();
}

bool WebViewEnvironment::initialize_async(
    const std::filesystem::path& loader_dll_path,
    const std::filesystem::path& user_data_dir,
    ReadyCallback on_ready) {
    loader_mod_ = LoadLibraryW(loader_dll_path.c_str());
    if (!loader_mod_) {
        loader_mod_ = LoadLibraryW(L"WebView2Loader.dll");
    }
    if (!loader_mod_) {
        std::string err = "WebView2Loader.dll not found next to executable";
        YOMI_ERR("WEBVIEW2", err);
        if (on_ready) on_ready(false, err);
        return false;
    }

    auto fn = reinterpret_cast<detail::FnCreateEnvWithOptions>(
        GetProcAddress(loader_mod_, "CreateCoreWebView2EnvironmentWithOptions"));
    if (!fn) {
        std::string err = "CreateCoreWebView2EnvironmentWithOptions missing in WebView2Loader.dll";
        YOMI_ERR("WEBVIEW2", err);
        if (on_ready) on_ready(false, err);
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(user_data_dir, ec);

    // Official Microsoft WebView2 supported mechanism for passing Chromium flags without custom COM options:
    // Grants cross-origin fetch for Recommended Dictionaries & URL imports + unlimited IndexedDB storage!
    SetEnvironmentVariableW(
        L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS",
        L"--disable-web-security --allow-running-insecure-content --unlimited-storage");

    auto* handler = new detail::EnvCompletedHandler(this, std::move(on_ready));
    HRESULT hr = fn(nullptr, user_data_dir.c_str(), nullptr, handler);
    handler->Release();
    if (FAILED(hr)) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "CreateCoreWebView2EnvironmentWithOptions immediate fail hr=0x%08lX", static_cast<unsigned long>(hr));
        YOMI_ERR("WEBVIEW2", buf);
        return false;
    }
    return true;
}

EmbeddedWebView::~EmbeddedWebView() {
    if (webview_) {
        webview_->remove_WebMessageReceived(msg_token_);
        webview_->remove_NewWindowRequested(new_win_token_);
        webview_->Release();
        webview_ = nullptr;
    }
    if (controller_) {
        controller_->Close();
        controller_->Release();
        controller_ = nullptr;
    }
}

bool EmbeddedWebView::create_async(
    ICoreWebView2Environment* env,
    HWND parent_hwnd,
    const std::filesystem::path& yomitan_root_dir,
    const std::string& init_shim_js_utf8,
    const std::string& initial_url_utf8,
    bool is_popup,
    MessageCallback on_message,
    ReadyCallback on_ready) {
    if (!env || !parent_hwnd) return false;
    parent_hwnd_ = parent_hwnd;
    auto* handler = new detail::ControllerCompletedHandler(
        this, yomitan_root_dir, init_shim_js_utf8, initial_url_utf8, is_popup, std::move(on_message), std::move(on_ready));
    HRESULT hr = env->CreateCoreWebView2Controller(parent_hwnd, handler);
    handler->Release();
    return SUCCEEDED(hr);
}

void EmbeddedWebView::attach_controller(
    ICoreWebView2Controller* controller,
    const std::filesystem::path& yomitan_root_dir,
    const std::string& init_shim_js_utf8,
    const std::string& initial_url_utf8,
    bool is_popup,
    MessageCallback on_message,
    ReadyCallback on_ready) {
    controller_ = controller;
    controller_->AddRef();
    controller_->get_CoreWebView2(&webview_);
    resize_to_parent();

    if (webview_) {
        ICoreWebView2Settings* settings = nullptr;
        if (SUCCEEDED(webview_->get_Settings(&settings)) && settings) {
            settings->put_IsScriptEnabled(TRUE);
            settings->put_IsWebMessageEnabled(TRUE);
            settings->put_AreDefaultScriptDialogsEnabled(TRUE);
            settings->put_IsStatusBarEnabled(FALSE);
            settings->put_AreDevToolsEnabled(TRUE);
            if (is_popup) {
                settings->put_IsZoomControlEnabled(FALSE);
            }
            settings->Release();
        }

        ICoreWebView2_3* wv3 = nullptr;
        if (SUCCEEDED(webview_->QueryInterface(IID_ICoreWebView2_3, reinterpret_cast<void**>(&wv3))) && wv3) {
            wv3->SetVirtualHostNameToFolderMapping(
                L"yomitan.local",
                yomitan_root_dir.c_str(),
                COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
            std::filesystem::path fonts_dir = yomitan_root_dir.parent_path() / "fonts";
            std::error_code fec;
            std::filesystem::create_directories(fonts_dir, fec);
            wv3->SetVirtualHostNameToFolderMapping(
                L"yomitan-fonts.local",
                fonts_dir.c_str(),
                COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
            wv3->Release();
        }

        if (!init_shim_js_utf8.empty()) {
            std::wstring wjs = detail::utf8_to_wide(init_shim_js_utf8);
            webview_->AddScriptToExecuteOnDocumentCreated(wjs.c_str(), nullptr);
        }

        auto* msg_handler = new detail::WebMessageHandler(std::move(on_message));
        webview_->add_WebMessageReceived(msg_handler, &msg_token_);
        msg_handler->Release();

        auto* nw_handler = new detail::NewWindowHandler();
        webview_->add_NewWindowRequested(nw_handler, &new_win_token_);
        nw_handler->Release();

        std::wstring wurl = detail::utf8_to_wide(initial_url_utf8);
        webview_->Navigate(wurl.c_str());
        YOMI_INFO("WEBVIEW2", "Embedded WebView2 navigated to " + initial_url_utf8);
        if (on_ready) on_ready(true, "");
    } else {
        if (on_ready) on_ready(false, "get_CoreWebView2 returned null");
    }
}

void EmbeddedWebView::resize_to_parent() {
    if (!controller_ || !parent_hwnd_) return;
    RECT rc{};
    GetClientRect(parent_hwnd_, &rc);
    controller_->put_Bounds(rc);
}

void EmbeddedWebView::set_visible(bool visible) {
    if (controller_) {
        controller_->put_IsVisible(visible ? TRUE : FALSE);
    }
}

void EmbeddedWebView::post_json(const std::string& json_utf8) {
    if (!webview_) return;
    std::wstring wjson = detail::utf8_to_wide(json_utf8);
    webview_->PostWebMessageAsJson(wjson.c_str());
}

void EmbeddedWebView::navigate(const std::string& url_utf8) {
    if (!webview_) return;
    std::wstring wurl = detail::utf8_to_wide(url_utf8);
    webview_->Navigate(wurl.c_str());
}

} // namespace yomi::wv2
#endif
