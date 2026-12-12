// SPDX-License-Identifier: GPL-3.0-or-later
#include "winrt_ocr.hpp"

#include "logger.hpp"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

namespace yomi::ocr {

namespace {

std::string hr_hex(HRESULT hr) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%08lX", static_cast<unsigned long>(hr));
    return buf;
}

// Dynamically resolved combase.dll WinRT entry points (zero link-time WinRT dependency)
struct ComBaseApi {
    using FnRoInit = HRESULT(WINAPI*)(RO_INIT_TYPE);
    using FnRoGetFactory = HRESULT(WINAPI*)(HSTRING, REFIID, void**);
    using FnWinCreateStr = HRESULT(WINAPI*)(LPCWSTR, UINT32, HSTRING*);
    using FnWinDeleteStr = HRESULT(WINAPI*)(HSTRING);
    using FnWinGetRaw = PCWSTR(WINAPI*)(HSTRING, UINT32*);

    HMODULE mod = nullptr;
    FnRoInit ro_init = nullptr;
    FnRoGetFactory ro_get_factory = nullptr;
    FnWinCreateStr create_str = nullptr;
    FnWinDeleteStr delete_str = nullptr;
    FnWinGetRaw get_raw = nullptr;

    bool load() {
        if (mod) return ro_init && ro_get_factory && create_str && delete_str && get_raw;
        mod = LoadLibraryW(L"combase.dll");
        if (!mod) return false;
        ro_init = reinterpret_cast<FnRoInit>(reinterpret_cast<void*>(GetProcAddress(mod, "RoInitialize")));
        ro_get_factory = reinterpret_cast<FnRoGetFactory>(reinterpret_cast<void*>(GetProcAddress(mod, "RoGetActivationFactory")));
        create_str = reinterpret_cast<FnWinCreateStr>(reinterpret_cast<void*>(GetProcAddress(mod, "WindowsCreateString")));
        delete_str = reinterpret_cast<FnWinDeleteStr>(reinterpret_cast<void*>(GetProcAddress(mod, "WindowsDeleteString")));
        get_raw = reinterpret_cast<FnWinGetRaw>(reinterpret_cast<void*>(GetProcAddress(mod, "WindowsGetStringRawBuffer")));
        return ro_init && ro_get_factory && create_str && delete_str && get_raw;
    }
};

ComBaseApi& combase() {
    static ComBaseApi api;
    return api;
}

struct ScopedHString {
    HSTRING h = nullptr;
    ScopedHString(const wchar_t* s) {
        if (s && combase().create_str) {
            combase().create_str(s, static_cast<UINT32>(wcslen(s)), &h);
        }
    }
    ~ScopedHString() {
        if (h && combase().delete_str) combase().delete_str(h);
    }
};

std::string hstring_to_utf8(HSTRING h) {
    if (!h || !combase().get_raw) return {};
    UINT32 len = 0;
    PCWSTR w = combase().get_raw(h, &len);
    if (!w || len == 0) return {};
    int sz = WideCharToMultiByte(CP_UTF8, 0, w, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    if (sz <= 0) return {};
    std::string out(static_cast<size_t>(sz), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, static_cast<int>(len), out.data(), sz, nullptr, nullptr);
    return out;
}

} // namespace

namespace winrt_abi {
// Official Windows 10/11 WinRT COM Interface GUIDs (verified against Windows SDK IDLs)
struct RectF { float X, Y, Width, Height; };

static const IID IID_ILanguageFactory = {0x9B0252AC, 0x0C27, 0x44F8, {0xB7,0x92,0x97,0x93,0xFB,0x66,0xC6,0x3E}};
static const IID IID_IOcrEngineStatics = {0x5BFFA85A, 0x3384, 0x3540, {0x99,0x40,0x69,0x91,0x20,0xD4,0x28,0xA8}};
static const IID IID_IOcrLine = {0x0043A16F, 0xE31F, 0x3A24, {0x89,0x9C,0xD4,0x44,0xBD,0x08,0x81,0x24}};
static const IID IID_IOcrWord = {0x3C2A477A, 0x5CD9, 0x3525, {0xBA,0x2A,0x23,0xD1,0xE0,0xA6,0x8A,0x1D}};
static const IID IID_IBufferFactory = {0x71AF914D, 0xC10F, 0x484B, {0xBC,0x50,0x14,0xBC,0x62,0x3B,0x3A,0x27}};
static const IID IID_IBufferByteAccess = {0x905A0FEF, 0xBC53, 0x11DF, {0x8C,0x49,0x00,0x1E,0x4F,0xC6,0x86,0xDA}};
static const IID IID_ISoftwareBitmapStatics = {0xDF0385DB, 0x672F, 0x4A9D, {0x80,0x6E,0xC2,0x44,0x2F,0x34,0x3E,0x86}};
static const IID IID_IAsyncInfo = {0x00000036, 0x0000, 0x0000, {0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x46}};

struct ILanguageFactory : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE CreateLanguage(HSTRING languageTag, IInspectable** result) = 0;
};

struct IBuffer : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Capacity(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Length(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Length(UINT32 value) = 0;
};

struct IBufferFactory : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Create(UINT32 capacity, IBuffer** value) = 0;
};

struct IBufferByteAccess : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Buffer(BYTE** value) = 0;
};

struct ISoftwareBitmapStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Copy(IInspectable* source, IInspectable** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE Convert(IInspectable* source, INT32 format, IInspectable** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConvertWithAlpha(IInspectable* source, INT32 format, INT32 alpha, IInspectable** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCopyFromBuffer(IBuffer* source, INT32 format, INT32 width, INT32 height, IInspectable** value) = 0;
};

struct IAsyncInfoRaw : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Id(UINT32* id) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Status(INT32* status) = 0; // 0=Started, 1=Completed, 2=Canceled, 3=Error
    virtual HRESULT STDMETHODCALLTYPE get_ErrorCode(HRESULT* errorCode) = 0;
    virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

struct IOcrWord : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_BoundingRect(RectF* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING* value) = 0;
};

struct IVectorViewRaw : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 index, IInspectable** item) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32* size) = 0;
};

struct IOcrLine : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Words(IVectorViewRaw** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING* value) = 0;
};

struct IReferenceDouble : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Value(double* value) = 0;
};

struct IOcrResult : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Lines(IVectorViewRaw** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_TextAngle(IReferenceDouble** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING* value) = 0;
};

struct IAsyncOperationOcrResult : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(IOcrResult** results) = 0;
};

struct IOcrEngine : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RecognizeAsync(IInspectable* bitmap, IAsyncOperationOcrResult** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RecognizerLanguage(IInspectable** value) = 0;
};

struct IOcrEngineStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_MaxImageDimension(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AvailableRecognizerLanguages(IVectorViewRaw** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsLanguageSupported(IInspectable* language, boolean* result) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromLanguage(IInspectable* language, IOcrEngine** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromUserProfileLanguages(IOcrEngine** result) = 0;
};

} // namespace winrt_abi

using namespace winrt_abi;

WinRtJapaneseOcr::WinRtJapaneseOcr() {
    if (!combase().load()) {
        YOMI_WARN("WINRT_OCR", "combase.dll not available; WinRT OCR disabled");
        return;
    }
    HRESULT hr_ro = combase().ro_init(RO_INIT_MULTITHREADED);
    YOMI_TRACE("WINRT_OCR", "RoInitialize(MTA) hr=" + hr_hex(hr_ro));

    // 1. Create Windows.Globalization.Language("ja")
    ILanguageFactory* lang_factory = nullptr;
    ScopedHString lang_cls(L"Windows.Globalization.Language");
    IInspectable* ja_lang = nullptr;
    HRESULT hr_lang = combase().ro_get_factory(lang_cls.h, IID_ILanguageFactory, reinterpret_cast<void**>(&lang_factory));
    if (SUCCEEDED(hr_lang) && lang_factory) {
        ScopedHString ja_tag(L"ja");
        HRESULT hr_create = lang_factory->CreateLanguage(ja_tag.h, &ja_lang);
        YOMI_TRACE("WINRT_OCR", "CreateLanguage(ja) hr=" + hr_hex(hr_create));
        lang_factory->Release();
    } else {
        YOMI_WARN("WINRT_OCR", "ILanguageFactory unavailable hr=" + hr_hex(hr_lang));
    }

    // 2. Create Windows.Media.Ocr.OcrEngine for "ja" (fallback to user profile languages)
    IOcrEngineStatics* ocr_statics = nullptr;
    ScopedHString ocr_cls(L"Windows.Media.Ocr.OcrEngine");
    IOcrEngine* engine = nullptr;
    HRESULT hr_ocr = combase().ro_get_factory(ocr_cls.h, IID_IOcrEngineStatics, reinterpret_cast<void**>(&ocr_statics));
    if (SUCCEEDED(hr_ocr) && ocr_statics) {
        if (ja_lang) {
            HRESULT hr_try = ocr_statics->TryCreateFromLanguage(ja_lang, &engine);
            YOMI_TRACE("WINRT_OCR", "TryCreateFromLanguage(ja) hr=" + hr_hex(hr_try) + (engine ? " OK" : " null"));
        }
        if (!engine) {
            HRESULT hr_prof = ocr_statics->TryCreateFromUserProfileLanguages(&engine);
            YOMI_TRACE("WINRT_OCR", "TryCreateFromUserProfileLanguages hr=" + hr_hex(hr_prof) + (engine ? " OK" : " null"));
        }
        ocr_statics->Release();
    } else {
        YOMI_WARN("WINRT_OCR", "IOcrEngineStatics unavailable hr=" + hr_hex(hr_ocr));
    }
    if (ja_lang) ja_lang->Release();

    // 3. Cache ISoftwareBitmapStatics and IBufferFactory
    ISoftwareBitmapStatics* bmp_statics = nullptr;
    ScopedHString bmp_cls(L"Windows.Graphics.Imaging.SoftwareBitmap");
    HRESULT hr_bmp = combase().ro_get_factory(bmp_cls.h, IID_ISoftwareBitmapStatics, reinterpret_cast<void**>(&bmp_statics));

    IBufferFactory* buf_factory = nullptr;
    ScopedHString buf_cls(L"Windows.Storage.Streams.Buffer");
    HRESULT hr_buf = combase().ro_get_factory(buf_cls.h, IID_IBufferFactory, reinterpret_cast<void**>(&buf_factory));

    if (engine && SUCCEEDED(hr_bmp) && bmp_statics && SUCCEEDED(hr_buf) && buf_factory) {
        ocr_engine_ = engine;
        bitmap_factory_ = bmp_statics;
        buffer_factory_ = buf_factory;
        initialized_ = true;
        YOMI_INFO("WINRT_OCR", "Windows 11 Native Japanese WinRT OcrEngine initialized successfully!");
    } else {
        if (engine) engine->Release();
        if (bmp_statics) bmp_statics->Release();
        if (buf_factory) buf_factory->Release();
        YOMI_WARN("WINRT_OCR", "WinRT OCR unavailable (bmp=" + hr_hex(hr_bmp) + " buf=" + hr_hex(hr_buf) +
                  " — install Japanese Language Pack in Windows Settings for native OCR)");
    }
}

WinRtJapaneseOcr::~WinRtJapaneseOcr() {
    if (ocr_engine_) reinterpret_cast<IUnknown*>(ocr_engine_)->Release();
    if (bitmap_factory_) reinterpret_cast<IUnknown*>(bitmap_factory_)->Release();
    if (buffer_factory_) reinterpret_cast<IUnknown*>(buffer_factory_)->Release();
}

WinRtOcrOutput WinRtJapaneseOcr::recognize_bgra(const img::ImageBGRA& img) {
    WinRtOcrOutput out;
    if (!initialized_ || img.width <= 0 || img.height <= 0 || img.pixels.empty()) {
        out.error = "WinRT OCR unavailable or empty image";
        return out;
    }

    auto* engine = reinterpret_cast<IOcrEngine*>(ocr_engine_);
    auto* bmp_statics = reinterpret_cast<ISoftwareBitmapStatics*>(bitmap_factory_);
    auto* buf_factory = reinterpret_cast<IBufferFactory*>(buffer_factory_);

    UINT32 byte_count = static_cast<UINT32>(img.pixels.size());
    IBuffer* buffer = nullptr;
    if (FAILED(buf_factory->Create(byte_count, &buffer)) || !buffer) {
        out.error = "IBufferFactory::Create failed";
        return out;
    }

    IBufferByteAccess* byte_acc = nullptr;
    if (SUCCEEDED(buffer->QueryInterface(IID_IBufferByteAccess, reinterpret_cast<void**>(&byte_acc))) && byte_acc) {
        BYTE* dst = nullptr;
        if (SUCCEEDED(byte_acc->Buffer(&dst)) && dst) {
            std::memcpy(dst, img.pixels.data(), byte_count);
            buffer->put_Length(byte_count);
        }
        byte_acc->Release();
    }

    // BitmapPixelFormat::Bgra8 = 87
    IInspectable* sw_bmp = nullptr;
    HRESULT hr = bmp_statics->CreateCopyFromBuffer(buffer, 87 /* Bgra8 */, img.width, img.height, &sw_bmp);
    buffer->Release();
    if (FAILED(hr) || !sw_bmp) {
        out.error = "SoftwareBitmap::CreateCopyFromBuffer failed";
        return out;
    }

    IAsyncOperationOcrResult* async_op = nullptr;
    hr = engine->RecognizeAsync(sw_bmp, &async_op);
    sw_bmp->Release();
    if (FAILED(hr) || !async_op) {
        out.error = "OcrEngine::RecognizeAsync failed";
        return out;
    }

    // Poll IAsyncInfo cleanly (WinRT OCR on a small crop completes in ~12-25ms)
    IAsyncInfoRaw* async_info = nullptr;
    if (SUCCEEDED(async_op->QueryInterface(IID_IAsyncInfo, reinterpret_cast<void**>(&async_info))) && async_info) {
        for (int spin = 0; spin < 250; ++spin) {
            INT32 status = 0;
            if (FAILED(async_info->get_Status(&status)) || status != 0) break;
            Sleep(2);
        }
        INT32 final_status = 0;
        async_info->get_Status(&final_status);
        async_info->Release();

        if (final_status == 1 /* Completed */) {
            IOcrResult* result = nullptr;
            if (SUCCEEDED(async_op->GetResults(&result)) && result) {
                HSTRING full_h = nullptr;
                if (SUCCEEDED(result->get_Text(&full_h)) && full_h) {
                    out.full_text = hstring_to_utf8(full_h);
                    combase().delete_str(full_h);
                }

                IReferenceDouble* angle_ref = nullptr;
                if (SUCCEEDED(result->get_TextAngle(&angle_ref)) && angle_ref) {
                    angle_ref->get_Value(&out.text_angle);
                    angle_ref->Release();
                }

                IVectorViewRaw* lines_vec = nullptr;
                if (SUCCEEDED(result->get_Lines(&lines_vec)) && lines_vec) {
                    UINT32 line_cnt = 0;
                    lines_vec->get_Size(&line_cnt);
                    for (UINT32 li = 0; li < line_cnt; ++li) {
                        IInspectable* line_raw = nullptr;
                        if (FAILED(lines_vec->GetAt(li, &line_raw)) || !line_raw) continue;
                        IOcrLine* line = nullptr;
                        if (SUCCEEDED(line_raw->QueryInterface(IID_IOcrLine, reinterpret_cast<void**>(&line))) && line) {
                            core::OcrLine oline;

                            HSTRING ltxt = nullptr;
                            if (SUCCEEDED(line->get_Text(&ltxt)) && ltxt) {
                                oline.text = hstring_to_utf8(ltxt);
                                combase().delete_str(ltxt);
                            }

                            IVectorViewRaw* words_vec = nullptr;
                            if (SUCCEEDED(line->get_Words(&words_vec)) && words_vec) {
                                UINT32 word_cnt = 0;
                                words_vec->get_Size(&word_cnt);
                                for (UINT32 wi = 0; wi < word_cnt; ++wi) {
                                    IInspectable* word_raw = nullptr;
                                    if (FAILED(words_vec->GetAt(wi, &word_raw)) || !word_raw) continue;
                                    IOcrWord* word = nullptr;
                                    if (SUCCEEDED(word_raw->QueryInterface(IID_IOcrWord, reinterpret_cast<void**>(&word))) && word) {
                                        core::OcrToken tok;
                                        HSTRING wtxt = nullptr;
                                        if (SUCCEEDED(word->get_Text(&wtxt)) && wtxt) {
                                            tok.text = hstring_to_utf8(wtxt);
                                            combase().delete_str(wtxt);
                                        }
                                        RectF br{};
                                        if (SUCCEEDED(word->get_BoundingRect(&br))) {
                                            tok.x = br.X;
                                            tok.y = br.Y;
                                            tok.width = br.Width;
                                            tok.height = br.Height;
                                        }
                                        oline.words.push_back(std::move(tok));
                                        word->Release();
                                    }
                                    word_raw->Release();
                                }
                                words_vec->Release();
                            }
                            out.lines.push_back(std::move(oline));
                            line->Release();
                        }
                        line_raw->Release();
                    }
                    lines_vec->Release();
                }
                result->Release();
                out.ok = true;
            }
        }
    }
    async_op->Release();

    if (out.ok) {
        YOMI_TRACE("WINRT_OCR", "Recognized " + std::to_string(out.lines.size()) +
                   " lines, text=\"" + out.full_text + "\"");
    }
    return out;
}

} // namespace yomi::ocr

#else

namespace yomi::ocr {
WinRtJapaneseOcr::WinRtJapaneseOcr() = default;
WinRtJapaneseOcr::~WinRtJapaneseOcr() = default;
WinRtOcrOutput WinRtJapaneseOcr::recognize_bgra(const img::ImageBGRA&) {
    return {false, 0.0, {}, {}, "WinRT OCR is Windows 10/11 only"};
}
} // namespace yomi::ocr

#endif
