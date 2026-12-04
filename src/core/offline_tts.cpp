// SPDX-License-Identifier: GPL-3.0-or-later
#include "offline_tts.hpp"
#include "logger.hpp"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>

#include <vector>

// External-linkage COM vtable definitions (prevents GCC -O2 -fdevirtualize __cxa_pure_virtual!)
namespace yomi::audio::sapi_abi {

struct ISpObjectTokenVtbl;
struct ISpObjectToken {
    const ISpObjectTokenVtbl* lpVtbl;
};

struct ISpObjectTokenVtbl {
    HRESULT(STDMETHODCALLTYPE* QueryInterface)(ISpObjectToken*, REFIID, void**);
    ULONG(STDMETHODCALLTYPE* AddRef)(ISpObjectToken*);
    ULONG(STDMETHODCALLTYPE* Release)(ISpObjectToken*);
    // ISpDataKey
    HRESULT(STDMETHODCALLTYPE* SetData)(ISpObjectToken*, LPCWSTR, ULONG, const BYTE*);
    HRESULT(STDMETHODCALLTYPE* GetData)(ISpObjectToken*, LPCWSTR, ULONG*, BYTE*);
    HRESULT(STDMETHODCALLTYPE* SetStringValue)(ISpObjectToken*, LPCWSTR, LPCWSTR);
    HRESULT(STDMETHODCALLTYPE* GetStringValue)(ISpObjectToken*, LPCWSTR, LPWSTR*);
    HRESULT(STDMETHODCALLTYPE* SetDWORD)(ISpObjectToken*, LPCWSTR, DWORD);
    HRESULT(STDMETHODCALLTYPE* GetDWORD)(ISpObjectToken*, LPCWSTR, DWORD*);
    HRESULT(STDMETHODCALLTYPE* OpenKey)(ISpObjectToken*, LPCWSTR, void**);
    HRESULT(STDMETHODCALLTYPE* CreateKey)(ISpObjectToken*, LPCWSTR, void**);
    HRESULT(STDMETHODCALLTYPE* DeleteKey)(ISpObjectToken*, LPCWSTR);
    HRESULT(STDMETHODCALLTYPE* DeleteValue)(ISpObjectToken*, LPCWSTR);
    HRESULT(STDMETHODCALLTYPE* EnumKeys)(ISpObjectToken*, ULONG, LPWSTR*);
    HRESULT(STDMETHODCALLTYPE* EnumValues)(ISpObjectToken*, ULONG, LPWSTR*);
    // ISpObjectToken
    HRESULT(STDMETHODCALLTYPE* SetId)(ISpObjectToken*, LPCWSTR pszCategoryId, LPCWSTR pszTokenId, BOOL fCreateIfNotExist);
    HRESULT(STDMETHODCALLTYPE* GetId)(ISpObjectToken*, LPWSTR* ppszCoMemTokenId);
    HRESULT(STDMETHODCALLTYPE* GetCategory)(ISpObjectToken*, void** ppTokenCategory);
    HRESULT(STDMETHODCALLTYPE* CreateInstance)(ISpObjectToken*, IUnknown*, DWORD, REFIID, void**);
    HRESULT(STDMETHODCALLTYPE* GetStorageFileName)(ISpObjectToken*, REFCLSID, LPCWSTR, LPCWSTR, ULONG, LPWSTR*);
    HRESULT(STDMETHODCALLTYPE* RemoveStorageFileName)(ISpObjectToken*, REFCLSID, LPCWSTR, BOOL);
    HRESULT(STDMETHODCALLTYPE* Remove)(ISpObjectToken*, const CLSID*);
    HRESULT(STDMETHODCALLTYPE* IsUISupported)(ISpObjectToken*, LPCWSTR, void*, ULONG, IUnknown*, BOOL*);
    HRESULT(STDMETHODCALLTYPE* DisplayUI)(ISpObjectToken*, HWND, LPCWSTR, LPCWSTR, void*, ULONG, IUnknown*);
    HRESULT(STDMETHODCALLTYPE* MatchesAttributes)(ISpObjectToken*, LPCWSTR, BOOL*);
};

struct ISpVoiceVtbl;
struct ISpVoice {
    const ISpVoiceVtbl* lpVtbl;
};

struct ISpVoiceVtbl {
    HRESULT(STDMETHODCALLTYPE* QueryInterface)(ISpVoice*, REFIID, void**);
    ULONG(STDMETHODCALLTYPE* AddRef)(ISpVoice*);
    ULONG(STDMETHODCALLTYPE* Release)(ISpVoice*);
    // ISpNotifySource
    HRESULT(STDMETHODCALLTYPE* SetNotifySink)(ISpVoice*, void*);
    HRESULT(STDMETHODCALLTYPE* SetNotifyWindowMessage)(ISpVoice*, HWND, UINT, WPARAM, LPARAM);
    HRESULT(STDMETHODCALLTYPE* SetNotifyCallbackFunction)(ISpVoice*, void*, WPARAM, LPARAM);
    HRESULT(STDMETHODCALLTYPE* SetNotifyCallbackInterface)(ISpVoice*, void*, WPARAM, LPARAM);
    HRESULT(STDMETHODCALLTYPE* SetNotifyWin32Event)(ISpVoice*);
    HRESULT(STDMETHODCALLTYPE* WaitForNotifyEvent)(ISpVoice*, DWORD);
    HANDLE(STDMETHODCALLTYPE* GetNotifyEventHandle)(ISpVoice*);
    // ISpEventSource
    HRESULT(STDMETHODCALLTYPE* SetInterest)(ISpVoice*, ULONGLONG, ULONGLONG);
    HRESULT(STDMETHODCALLTYPE* GetEvents)(ISpVoice*, ULONG, void*, ULONG*);
    HRESULT(STDMETHODCALLTYPE* GetInfo)(ISpVoice*, void*);
    // ISpVoice
    HRESULT(STDMETHODCALLTYPE* SetOutput)(ISpVoice*, IUnknown*, BOOL);
    HRESULT(STDMETHODCALLTYPE* GetOutputObjectToken)(ISpVoice*, ISpObjectToken**);
    HRESULT(STDMETHODCALLTYPE* GetOutputStream)(ISpVoice*, void**);
    HRESULT(STDMETHODCALLTYPE* Pause)(ISpVoice*);
    HRESULT(STDMETHODCALLTYPE* Resume)(ISpVoice*);
    HRESULT(STDMETHODCALLTYPE* SetVoice)(ISpVoice*, ISpObjectToken*);
    HRESULT(STDMETHODCALLTYPE* GetVoice)(ISpVoice*, ISpObjectToken**);
    HRESULT(STDMETHODCALLTYPE* Speak)(ISpVoice*, LPCWSTR pwcs, DWORD dwFlags, ULONG* pulStreamNumber);
    HRESULT(STDMETHODCALLTYPE* SpeakStream)(ISpVoice*, IUnknown*, DWORD, ULONG*);
    HRESULT(STDMETHODCALLTYPE* GetStatus)(ISpVoice*, void*, LPWSTR*);
    HRESULT(STDMETHODCALLTYPE* Skip)(ISpVoice*, LPCWSTR, long, ULONG*);
    HRESULT(STDMETHODCALLTYPE* SetPriority)(ISpVoice*, int);
    HRESULT(STDMETHODCALLTYPE* GetPriority)(ISpVoice*, int*);
    HRESULT(STDMETHODCALLTYPE* SetAlertBoundary)(ISpVoice*, int);
    HRESULT(STDMETHODCALLTYPE* GetAlertBoundary)(ISpVoice*, int*);
    HRESULT(STDMETHODCALLTYPE* SetRate)(ISpVoice*, long);
    HRESULT(STDMETHODCALLTYPE* GetRate)(ISpVoice*, long*);
    HRESULT(STDMETHODCALLTYPE* SetVolume)(ISpVoice*, USHORT);
    HRESULT(STDMETHODCALLTYPE* GetVolume)(ISpVoice*, USHORT*);
    HRESULT(STDMETHODCALLTYPE* WaitUntilDone)(ISpVoice*, ULONG);
    HRESULT(STDMETHODCALLTYPE* SetSyncSpeakTimeout)(ISpVoice*, ULONG);
    HRESULT(STDMETHODCALLTYPE* GetSyncSpeakTimeout)(ISpVoice*, ULONG*);
    HRESULT(STDMETHODCALLTYPE* SpeakCompleteEvent)(ISpVoice*);
    HRESULT(STDMETHODCALLTYPE* IsUISupported)(ISpVoice*, LPCWSTR, void*, ULONG, BOOL*);
    HRESULT(STDMETHODCALLTYPE* DisplayUI)(ISpVoice*, HWND, LPCWSTR, LPCWSTR, void*, ULONG);
};

constexpr DWORD kSpfAsync = 1 << 0;
constexpr DWORD kSpfPurgeBeforeSpeak = 1 << 1;

const CLSID kClsidSpVoice = {0x96749377, 0x3391, 0x11D2, {0x9E, 0xE3, 0x00, 0xC0, 0x4F, 0x79, 0x73, 0x96}};
const IID kIidISpVoice = {0x6C44DF74, 0x72B9, 0x4992, {0xA1, 0xEC, 0xEF, 0x99, 0x6E, 0x04, 0x22, 0xD4}};
const CLSID kClsidSpObjectToken = {0xEF411752, 0x3736, 0x4CB4, {0x9C, 0x8C, 0x8E, 0xF4, 0xCC, 0xB5, 0x8E, 0xFE}};
const IID kIidISpObjectToken = {0x14056589, 0xE16C, 0x11D2, {0xBB, 0x90, 0x00, 0xC0, 0x4F, 0x8E, 0xE6, 0xC0}};

} // namespace yomi::audio::sapi_abi

namespace {

std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring w(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), needed);
    return w;
}

std::string wide_to_utf8(const wchar_t* w) {
    if (!w || !*w) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

struct VoiceCandidate {
    std::wstring reg_path;
    std::string display_name;
};

std::vector<VoiceCandidate> find_japanese_sapi_tokens() {
    std::vector<VoiceCandidate> out;
    const wchar_t* roots[] = {
        L"SOFTWARE\\Microsoft\\Speech_OneCore\\Voices\\Tokens",
        L"SOFTWARE\\Microsoft\\Speech\\Voices\\Tokens"
    };
    const wchar_t* root_prefixes[] = {
        L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech_OneCore\\Voices\\Tokens\\",
        L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices\\Tokens\\"
    };

    for (int r = 0; r < 2; ++r) {
        HKEY hk = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, roots[r], 0, KEY_READ, &hk) != ERROR_SUCCESS) continue;
        wchar_t sub[256];
        DWORD idx = 0;
        while (true) {
            DWORD sub_len = 256;
            if (RegEnumKeyExW(hk, idx++, sub, &sub_len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;

            bool is_ja = false;
            std::wstring sub_w(sub, sub_len);
            if (sub_w.find(L"jaJP") != std::wstring::npos || sub_w.find(L"ja-JP") != std::wstring::npos) {
                is_ja = true;
            }

            std::wstring attr_sub = sub_w + L"\\Attributes";
            HKEY hak = nullptr;
            if (!is_ja && RegOpenKeyExW(hk, attr_sub.c_str(), 0, KEY_READ, &hak) == ERROR_SUCCESS) {
                wchar_t lang[128]{};
                DWORD lsz = sizeof(lang);
                if (RegQueryValueExW(hak, L"Language", nullptr, nullptr, reinterpret_cast<LPBYTE>(lang), &lsz) == ERROR_SUCCESS) {
                    std::wstring lw(lang);
                    if (lw.find(L"411") != std::wstring::npos || lw.find(L"ja") != std::wstring::npos) {
                        is_ja = true;
                    }
                }
                RegCloseKey(hak);
            }

            if (is_ja) {
                std::string disp = wide_to_utf8(sub_w.c_str());
                HKEY htk = nullptr;
                if (RegOpenKeyExW(hk, sub_w.c_str(), 0, KEY_READ, &htk) == ERROR_SUCCESS) {
                    wchar_t nm[256]{};
                    DWORD nsz = sizeof(nm);
                    if (RegQueryValueExW(htk, nullptr, nullptr, nullptr, reinterpret_cast<LPBYTE>(nm), &nsz) == ERROR_SUCCESS && nm[0]) {
                        disp = wide_to_utf8(nm);
                    }
                    RegCloseKey(htk);
                }
                out.push_back({std::wstring(root_prefixes[r]) + sub_w, disp});
            }
        }
        RegCloseKey(hk);
    }
    return out;
}

} // namespace

namespace yomi::audio {

OfflineTtsEngine::OfflineTtsEngine() {
    worker_ = std::thread(&OfflineTtsEngine::worker_loop, this);
}

OfflineTtsEngine::~OfflineTtsEngine() {
    running_.store(false);
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void OfflineTtsEngine::speak_async(std::string_view text) {
    if (text.empty()) return;
    {
        std::lock_guard lk(mu_);
        pending_text_ = std::string(text);
        has_pending_ = true;
        stop_requested_ = false;
    }
    cv_.notify_one();
}

void OfflineTtsEngine::stop() {
    {
        std::lock_guard lk(mu_);
        pending_text_.clear();
        has_pending_ = false;
        stop_requested_ = true;
    }
    cv_.notify_one();
}

std::string OfflineTtsEngine::active_voice_name() const {
    std::lock_guard lk(mu_);
    return voice_name_;
}

void OfflineTtsEngine::worker_loop() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    sapi_abi::ISpVoice* voice = nullptr;
    HRESULT hr = CoCreateInstance(
        sapi_abi::kClsidSpVoice, nullptr, CLSCTX_ALL,
        sapi_abi::kIidISpVoice, reinterpret_cast<void**>(&voice));

    if (SUCCEEDED(hr) && voice) {
        auto tokens = find_japanese_sapi_tokens();
        std::string bound_name = "System Default SAPI";
        for (const auto& cand : tokens) {
            sapi_abi::ISpObjectToken* tok = nullptr;
            if (SUCCEEDED(CoCreateInstance(
                    sapi_abi::kClsidSpObjectToken, nullptr, CLSCTX_ALL,
                    sapi_abi::kIidISpObjectToken, reinterpret_cast<void**>(&tok))) && tok) {
                if (SUCCEEDED(tok->lpVtbl->SetId(tok, nullptr, cand.reg_path.c_str(), FALSE))) {
                    if (SUCCEEDED(voice->lpVtbl->SetVoice(voice, tok))) {
                        bound_name = cand.display_name;
                        tok->lpVtbl->Release(tok);
                        break;
                    }
                }
                tok->lpVtbl->Release(tok);
            }
        }
        {
            std::lock_guard lk(mu_);
            voice_name_ = bound_name;
        }
        ready_.store(true);
        YOMI_INFO("AUDIO", "Offline Japanese SAPI TTS initialized: voice=\"" + bound_name + "\"");
    } else {
        YOMI_WARN("AUDIO", "Offline SAPI ISpVoice unavailable");
    }

    while (running_.load()) {
        std::string text;
        bool do_stop = false;
        {
            std::unique_lock lk(mu_);
            cv_.wait(lk, [this] { return !running_.load() || has_pending_ || stop_requested_; });
            if (!running_.load()) break;
            if (stop_requested_) {
                stop_requested_ = false;
                do_stop = true;
            }
            if (has_pending_) {
                text = std::move(pending_text_);
                has_pending_ = false;
            }
        }

        if (voice) {
            if (do_stop) {
                voice->lpVtbl->Speak(voice, nullptr, sapi_abi::kSpfAsync | sapi_abi::kSpfPurgeBeforeSpeak, nullptr);
            }
            if (!text.empty()) {
                std::wstring wt = utf8_to_wide(text);
                voice->lpVtbl->Speak(voice, wt.c_str(), sapi_abi::kSpfAsync | sapi_abi::kSpfPurgeBeforeSpeak, nullptr);
            }
        }
    }

    if (voice) {
        voice->lpVtbl->Speak(voice, nullptr, sapi_abi::kSpfAsync | sapi_abi::kSpfPurgeBeforeSpeak, nullptr);
        voice->lpVtbl->Release(voice);
    }
    CoUninitialize();
}

} // namespace yomi::audio

#else

namespace yomi::audio {

OfflineTtsEngine::OfflineTtsEngine() : voice_name_("Offline Windows Japanese TTS") {
    ready_.store(true);
}

OfflineTtsEngine::~OfflineTtsEngine() = default;

void OfflineTtsEngine::speak_async(std::string_view text) {
    if (!text.empty()) {
        YOMI_INFO("AUDIO", std::string("Offline TTS speak: ") + std::string(text));
    }
}

void OfflineTtsEngine::stop() {}

std::string OfflineTtsEngine::active_voice_name() const {
    return voice_name_;
}

} // namespace yomi::audio

#endif
