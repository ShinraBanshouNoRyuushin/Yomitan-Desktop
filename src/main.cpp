// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>

#include "webview_host.hpp"
#include "overlay_window.hpp"
#include "screen_capture.hpp"
#include "core/logger.hpp"
#include "core/json.hpp"
#include "core/hybrid_ocr.hpp"
#include "core/ocr_word_matcher.hpp"
#include "core/offline_tts.hpp"
#include "core/japanese.hpp"
#include "core/utf8.hpp"
#include "core/http_client.hpp"
#include "core/glyph_outline.hpp"
#include "core/romaji.hpp"
#include "core/upscaler.hpp"
#include "core/native_text_reader.hpp"
#include "core/media_sub_bridge.hpp"
#include "core/ort_shared.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr UINT WM_APP_TRAY = WM_APP + 1;
constexpr UINT WM_APP_POST_SHELL = WM_APP + 2;
constexpr UINT WM_APP_SHOW_OCR_HIT = WM_APP + 3;
constexpr UINT WM_APP_HIDE_OVERLAY = WM_APP + 4;
constexpr UINT WM_APP_HIDE_POPUP = WM_APP + 5;
constexpr UINT WM_APP_MANUAL_BOX = WM_APP + 6;
constexpr UINT WM_APP_MANUAL_COMMIT = WM_APP + 7;
constexpr UINT WM_APP_POST_POPUP = WM_APP + 8;
constexpr UINT WM_APP_POST_VIEWER = WM_APP + 9;
constexpr UINT WM_APP_MEMORIZE_LINE = WM_APP + 10;

constexpr UINT ID_TRAY_SHOW = 2001;
constexpr UINT ID_TRAY_PAUSE = 2002;
constexpr UINT ID_TRAY_EXIT = 2003;

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

struct DesktopPrefs {
    std::string ocr_engine = "hybrid";    // "hybrid", "ppocr", "meiki", "manga", "winrt"
    std::string scan_hotkey = "Shift";    // "Shift", "Alt", "Ctrl", "Win"
    std::string manual_hotkey = "M";      // "M", "Alt", "Ctrl"
    std::string theme = "light";          // Synced from Yomitan popupTheme
    int scan_length = 10;                 // Synced from Yomitan scanning.length
    int popup_width = 520;                // Synced from Yomitan general.popupWidth
    int popup_height = 380;               // Synced from Yomitan general.popupHeight
    bool close_to_tray = true;
    bool block_english = true;
    bool context_okurigana = true;
    bool remember_popup_pos = false;
    bool has_popup_pos = false;
    int popup_last_x = 0;
    int popup_last_y = 0;
    std::string font_family;
    bool apply_font_all = false;
    std::string multiline_hotkey = "Space"; // "Space", "Tab", "C", "L"
    bool scan_romaji = false;               // Opt-in Smart Romaji / English-script scanning
    bool native_text_first = true;          // Tier 0 UIA/IA2 in-process text extraction (<5ms)
    bool media_sub_bridge = true;           // Tier 1 MPV Named Pipe + VLC UDP subtitle bridge
    bool window_capture_first = true;       // PrintWindow(PW_RENDERFULLCONTENT) before GDI BitBlt
    std::string compute_mode = "auto";      // "auto", "directml", "cpu_zero_vram"
    bool setup_completed = false;           // First-run guided setup wizard state
};

struct OcrHitPayload {
    std::string full_line;
    std::string forward_slice;
    std::string engine_label;
    size_t char_offset = 0;
    int roi_left = 0;
    int roi_top = 0;
    int cursor_x = 0;
    int cursor_y = 0;
    std::vector<yomi::ocr::GlyphSpanBox> char_boxes;
    yomi::ocr::GlyphSpanBox initial_highlight;
    std::shared_ptr<yomi::img::ImageBGRA> roi_image;
    yomi::img::GlyphOutlineBitmap outline;
    uint64_t request_id = 0;
    bool is_romaji_candidate = false;
    std::string romaji_raw;
    std::string romaji_katakana;
};

struct ActiveHoverSelection {
    bool active = false;
    std::string full_line;
    std::string engine_label;
    std::vector<std::string> chars;
    std::vector<yomi::ocr::GlyphSpanBox> screen_boxes; // screen-space pixel-exact boxes
    std::shared_ptr<yomi::img::ImageBGRA> roi_image;
    int roi_left = 0;
    int roi_top = 0;
    double line_min_x = 0, line_min_y = 0, line_max_x = 0, line_max_y = 0;
    size_t sel_start = 0;
    size_t sel_end = 0;
    std::vector<bool> selected_flags;
    size_t last_hovered_idx = static_cast<size_t>(-1);
    // Unlimited cross-line / cross-column accumulation while scan hotkey remains held:
    std::string prior_text;
    std::vector<yomi::ocr::GlyphSpanBox> prior_boxes;
    yomi::img::GlyphOutlineBitmap prior_outline;
};

struct ManualBoxState {
    float cx = 0.0f;
    float cy = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float angle_deg = 0.0f;
};

std::filesystem::path get_exe_dir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::filesystem::path(std::wstring(buf, n)).parent_path();
}

std::filesystem::path get_data_dir() {
    // Matches original YomiTanDesktop C++23 app: <exe_dir>/data/YomiTanDesktop_trace.log
    std::filesystem::path base = get_exe_dir() / L"data";
    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    return base;
}

LONG WINAPI YomiUnhandledExceptionFilter(EXCEPTION_POINTERS* ep) {
    char msg[512]{};
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    HMODULE mod = nullptr;
    wchar_t mod_name[MAX_PATH]{};
    uintptr_t rva = 0;
    if (addr && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(addr), &mod) && mod) {
        GetModuleFileNameW(mod, mod_name, MAX_PATH);
        rva = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(mod);
    }
    std::snprintf(msg, sizeof(msg), "UNHANDLED SEH CRASH code=0x%08lX addr=%p rva=+0x%llX",
                  static_cast<unsigned long>(code), addr, static_cast<unsigned long long>(rva));
    YOMI_ERR("CRASH", msg);
    return EXCEPTION_CONTINUE_SEARCH;
}

std::string read_file_utf8(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof(b), "\\u%04x", c);
                    out += b;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

std::string url_encode_utf8(const std::string& s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

std::string base64_encode(const uint8_t* data, size_t len) {
    static constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    size_t i = 0;
    while (i + 2 < len) {
        uint32_t n = (static_cast<uint32_t>(data[i]) << 16) |
                     (static_cast<uint32_t>(data[i + 1]) << 8) |
                     static_cast<uint32_t>(data[i + 2]);
        out.push_back(kB64[(n >> 18) & 63]);
        out.push_back(kB64[(n >> 12) & 63]);
        out.push_back(kB64[(n >> 6) & 63]);
        out.push_back(kB64[n & 63]);
        i += 3;
    }
    if (i < len) {
        uint32_t n = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) n |= static_cast<uint32_t>(data[i + 1]) << 8;
        out.push_back(kB64[(n >> 18) & 63]);
        out.push_back(kB64[(n >> 12) & 63]);
        out.push_back((i + 1 < len) ? kB64[(n >> 6) & 63] : '=');
        out.push_back('=');
    }
    return out;
}

std::string encode_bgra_to_bmp_base64(const yomi::img::ImageBGRA& img) {
    if (img.width <= 0 || img.height <= 0 || img.pixels.empty()) return {};
    const uint32_t w = static_cast<uint32_t>(img.width);
    const uint32_t h = static_cast<uint32_t>(img.height);
    const uint32_t row_stride = ((w * 3 + 3) / 4) * 4;
    const uint32_t pixel_bytes = row_stride * h;
    const uint32_t file_size = 54 + pixel_bytes;
    std::vector<uint8_t> bmp(file_size, 0);
    bmp[0] = 'B'; bmp[1] = 'M';
    auto put32 = [&](size_t off, uint32_t v) {
        bmp[off] = static_cast<uint8_t>(v & 0xFF);
        bmp[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
        bmp[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
        bmp[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
    };
    auto put16 = [&](size_t off, uint16_t v) {
        bmp[off] = static_cast<uint8_t>(v & 0xFF);
        bmp[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    };
    put32(2, file_size);
    put32(10, 54);
    put32(14, 40);
    put32(18, w);
    put32(22, h); // bottom-up DIB
    put16(26, 1);
    put16(28, 24);
    put32(34, pixel_bytes);
    for (uint32_t y = 0; y < h; ++y) {
        uint8_t* dst = bmp.data() + 54 + static_cast<size_t>(h - 1 - y) * row_stride;
        const uint8_t* src = img.pixels.data() + static_cast<size_t>(y) * w * 4;
        for (uint32_t x = 0; x < w; ++x) {
            dst[x * 3 + 0] = src[x * 4 + 0]; // B
            dst[x * 3 + 1] = src[x * 4 + 1]; // G
            dst[x * 3 + 2] = src[x * 4 + 2]; // R
        }
    }
    return base64_encode(bmp.data(), bmp.size());
}

std::string fnv1a64_hex(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return std::string(buf);
}

yomi::img::GlyphOutlineBitmap merge_glyph_outlines(const yomi::img::GlyphOutlineBitmap& a,
                                                   const yomi::img::GlyphOutlineBitmap& b) {
    if (a.mask.empty() || a.width <= 0 || a.height <= 0) return b;
    if (b.mask.empty() || b.width <= 0 || b.height <= 0) return a;
    int l = std::min(a.screen_left, b.screen_left);
    int t = std::min(a.screen_top, b.screen_top);
    int r = std::max(a.screen_left + a.width, b.screen_left + b.width);
    int bot = std::max(a.screen_top + a.height, b.screen_top + b.height);
    yomi::img::GlyphOutlineBitmap out;
    out.screen_left = l;
    out.screen_top = t;
    out.width = r - l;
    out.height = bot - t;
    out.mask.assign(static_cast<size_t>(out.width) * static_cast<size_t>(out.height), 0);
    auto blit = [&](const yomi::img::GlyphOutlineBitmap& src) {
        int ox = src.screen_left - l;
        int oy = src.screen_top - t;
        for (int y = 0; y < src.height; ++y) {
            for (int x = 0; x < src.width; ++x) {
                if (src.mask[static_cast<size_t>(y) * static_cast<size_t>(src.width) + static_cast<size_t>(x)]) {
                    out.mask[static_cast<size_t>(oy + y) * static_cast<size_t>(out.width) + static_cast<size_t>(ox + x)] = 1;
                }
            }
        }
    };
    blit(a);
    blit(b);
    return out;
}

// Appends `next` onto `base`, deduplicating 1..4 overlapping boundary codepoints when
// adjacent OCR fragments of a long line overlap (e.g. "登場から" + "ら3期で" -> "登場から3期で").
std::string append_dedup_utf8(const std::string& base, const std::string& next) {
    if (base.empty()) return next;
    if (next.empty()) return base;
    auto a = yomi::utf8::decode(base);
    auto b = yomi::utf8::decode(next);
    size_t max_ov = std::min<size_t>({a.size(), b.size(), 4});
    size_t ov = 0;
    for (size_t k = max_ov; k >= 1; --k) {
        bool match = true;
        for (size_t i = 0; i < k; ++i) {
            if (a[a.size() - k + i] != b[i]) { match = false; break; }
        }
        if (match) { ov = k; break; }
    }
    std::string out = base;
    for (size_t i = ov; i < b.size(); ++i) out.append(yomi::utf8::encode_one(b[i]));
    return out;
}

int parse_fkey_vk(const std::string& name) {
    if (name.size() >= 2 && name.size() <= 3 && (name[0] == 'F' || name[0] == 'f')) {
        try {
            int n = std::stoi(name.substr(1));
            if (n >= 1 && n <= 12) return VK_F1 + (n - 1);
        } catch (...) {}
    }
    return 0;
}

bool is_hotkey_vk_down(const std::string& name) {
    if (name == "Shift") return (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    if (name == "Alt") return (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    if (name == "Ctrl") return (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    if (name == "Win") return ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0;
    if (name == "XButton1") return (GetAsyncKeyState(VK_XBUTTON1) & 0x8000) != 0;
    if (name == "XButton2") return (GetAsyncKeyState(VK_XBUTTON2) & 0x8000) != 0;
    if (name == "MButton") return (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
    if (name == "M") return (GetAsyncKeyState('M') & 0x8000) != 0;
    int fvk = parse_fkey_vk(name);
    if (fvk > 0) return (GetAsyncKeyState(fvk) & 0x8000) != 0;
    return false;
}

bool vk_matches_hotkey(DWORD vk, const std::string& name) {
    if (name == "Shift") return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT;
    if (name == "Alt") return vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;
    if (name == "Ctrl") return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL;
    if (name == "Win") return vk == VK_LWIN || vk == VK_RWIN;
    if (name == "M") return vk == 'M';
    if (name == "Space") return vk == VK_SPACE;
    if (name == "Tab") return vk == VK_TAB;
    if (name == "C") return vk == 'C';
    if (name == "L") return vk == 'L';
    int fvk = parse_fkey_vk(name);
    if (fvk > 0) return vk == static_cast<DWORD>(fvk);
    return false;
}

class AppState {
public:
    HINSTANCE hInst = nullptr;
    HWND main_hwnd = nullptr;
    HWND popup_hwnd = nullptr;
    HWND viewer_hwnd = nullptr;
    NOTIFYICONDATAW nid{};
    bool tray_added = false;
    bool exiting = false;

    std::filesystem::path exe_dir;
    std::filesystem::path data_dir;
    std::filesystem::path yomitan_dir;

    yomi::wv2::WebViewEnvironment wv_env;
    yomi::wv2::EmbeddedWebView main_wv;
    yomi::wv2::EmbeddedWebView popup_wv;
    yomi::wv2::EmbeddedWebView viewer_wv;
    std::mutex viewer_mu;
    yomi::img::ImageBGRA manual_viewer_img;
    yomi::img::ImageBGRA manual_viewer_upscaled_img;
    yomi::sr::NeuralUpscaler upscaler;
    yomi::ui::HighlightOverlay overlay;

    std::mutex hybrid_mu;
    std::shared_ptr<yomi::ocr::HybridOcrEngine> hybrid_ocr;

    std::shared_ptr<yomi::ocr::HybridOcrEngine> get_hybrid_ocr() {
        std::lock_guard<std::mutex> lk(hybrid_mu);
        return hybrid_ocr;
    }
    yomi::audio::OfflineTtsEngine tts;
    yomi::media::MediaSubBridge media_bridge;

    std::mutex prefs_mu;
    DesktopPrefs prefs;
    std::atomic<bool> ocr_paused{false};
    std::atomic<bool> ocr_busy{false};
    std::atomic<bool> meiki_installing{false};
    std::atomic<bool> popup_visible{false};

    // Pending word-span refinement state
    std::mutex hit_mu;
    uint64_t last_req_id = 0;
    OcrHitPayload last_hit;
    std::mutex hover_mu;
    ActiveHoverSelection hover_sel;
    // Multi-line memorized buffer (persists across lines until popup is closed by clicking X!)
    std::string memorized_text;
    std::vector<yomi::ocr::GlyphSpanBox> memorized_boxes;
    yomi::img::GlyphOutlineBitmap memorized_outline;
    // Most recently traced active line snapshot (survives scan-hotkey release so Memorize hotkey ALWAYS works!)
    std::string last_traced_text;
    std::vector<yomi::ocr::GlyphSpanBox> last_traced_boxes;
    yomi::img::GlyphOutlineBitmap last_traced_outline;
    std::string last_traced_engine = "Hybrid";
    bool last_traced_memorized = false;

    // Input hooks
    HHOOK kb_hook = nullptr;
    HHOOK mouse_hook = nullptr;
    std::atomic<bool> manual_active{false};
    std::atomic<bool> scan_key_down{false};
    std::mutex manual_mu;
    POINT manual_start{0, 0};
    POINT manual_curr{0, 0};
    POINT manual_last_pt{0, 0};
    float manual_angle_deg = 0.0f;
    POINT last_scan_pt{-9999, -9999};
    std::chrono::steady_clock::time_point last_scan_time{};


    void load_prefs() {
        auto pfile = data_dir / "desktop_prefs.json";
        std::string txt = read_file_utf8(pfile);
        if (txt.empty()) return;
        try {
            auto j = yomi::json::parse(txt);
            std::lock_guard<std::mutex> lk(prefs_mu);
            if (j.contains("ocrEngine")) prefs.ocr_engine = j["ocrEngine"].as_string_or("hybrid");
            if (j.contains("scanHotkey")) prefs.scan_hotkey = j["scanHotkey"].as_string_or("Shift");
            if (j.contains("manualHotkey")) prefs.manual_hotkey = j["manualHotkey"].as_string_or("M");
            if (j.contains("closeToTray")) prefs.close_to_tray = j["closeToTray"].as_bool();
            if (j.contains("blockEnglish")) prefs.block_english = j["blockEnglish"].as_bool();
            if (j.contains("contextOkurigana")) prefs.context_okurigana = j["contextOkurigana"].as_bool();
            if (j.contains("rememberPopupPos")) prefs.remember_popup_pos = j["rememberPopupPos"].as_bool();
            if (j.contains("hasPopupPos")) prefs.has_popup_pos = j["hasPopupPos"].as_bool();
            if (j.contains("popupLastX")) prefs.popup_last_x = static_cast<int>(j["popupLastX"].as_int(0));
            if (j.contains("popupLastY")) prefs.popup_last_y = static_cast<int>(j["popupLastY"].as_int(0));
            if (j.contains("fontFamily")) prefs.font_family = j["fontFamily"].as_string_or("");
            if (j.contains("applyFontAll")) prefs.apply_font_all = j["applyFontAll"].as_bool();
            if (j.contains("multilineHotkey")) prefs.multiline_hotkey = j["multilineHotkey"].as_string_or("Space");
            if (j.contains("scanRomaji")) prefs.scan_romaji = j["scanRomaji"].as_bool();
            if (j.contains("nativeTextFirst")) prefs.native_text_first = j["nativeTextFirst"].as_bool();
            if (j.contains("mediaSubBridge")) prefs.media_sub_bridge = j["mediaSubBridge"].as_bool();
            if (j.contains("windowCaptureFirst")) prefs.window_capture_first = j["windowCaptureFirst"].as_bool();
            if (j.contains("computeMode")) prefs.compute_mode = j["computeMode"].as_string_or("auto");
            if (j.contains("setupCompleted")) prefs.setup_completed = j["setupCompleted"].as_bool();
            yomi::ocr::OrtSharedRuntime::instance().set_compute_mode(yomi::ocr::parse_compute_mode(prefs.compute_mode));
            YOMI_INFO("PREFS", "Loaded persisted desktop_prefs.json (engine=" + prefs.ocr_engine + " compute=" + prefs.compute_mode + ")");
        } catch (const std::exception& e) {
            YOMI_WARN("PREFS", std::string("Failed parsing desktop_prefs.json: ") + e.what());
        }
    }

    void save_prefs_locked() const {
        auto pfile = data_dir / "desktop_prefs.json";
        std::ofstream ofs(pfile, std::ios::binary | std::ios::trunc);
        if (!ofs) return;
        ofs << "{\"ocrEngine\":\"" << json_escape(prefs.ocr_engine) << "\""
            << ",\"scanHotkey\":\"" << json_escape(prefs.scan_hotkey) << "\""
            << ",\"manualHotkey\":\"" << json_escape(prefs.manual_hotkey) << "\""
            << ",\"closeToTray\":" << (prefs.close_to_tray ? "true" : "false")
            << ",\"blockEnglish\":" << (prefs.block_english ? "true" : "false")
            << ",\"contextOkurigana\":" << (prefs.context_okurigana ? "true" : "false")
            << ",\"rememberPopupPos\":" << (prefs.remember_popup_pos ? "true" : "false")
            << ",\"hasPopupPos\":" << (prefs.has_popup_pos ? "true" : "false")
            << ",\"popupLastX\":" << prefs.popup_last_x
            << ",\"popupLastY\":" << prefs.popup_last_y
            << ",\"fontFamily\":\"" << json_escape(prefs.font_family) << "\""
            << ",\"applyFontAll\":" << (prefs.apply_font_all ? "true" : "false")
            << ",\"multilineHotkey\":\"" << json_escape(prefs.multiline_hotkey) << "\""
            << ",\"scanRomaji\":" << (prefs.scan_romaji ? "true" : "false")
            << ",\"nativeTextFirst\":" << (prefs.native_text_first ? "true" : "false")
            << ",\"mediaSubBridge\":" << (prefs.media_sub_bridge ? "true" : "false")
            << ",\"windowCaptureFirst\":" << (prefs.window_capture_first ? "true" : "false")
            << ",\"computeMode\":\"" << json_escape(prefs.compute_mode) << "\""
            << ",\"setupCompleted\":" << (prefs.setup_completed ? "true" : "false")
            << "}";
    }

    void post_to_shell_threadsafe(std::string json_str) {
        if (!main_hwnd) return;
        auto* heap_str = new std::string(std::move(json_str));
        if (!PostMessageW(main_hwnd, WM_APP_POST_SHELL, 0, reinterpret_cast<LPARAM>(heap_str))) {
            delete heap_str;
        }
    }

    void post_to_popup_threadsafe(std::string json_str) {
        if (!main_hwnd) return;
        auto* heap_str = new std::string(std::move(json_str));
        if (!PostMessageW(main_hwnd, WM_APP_POST_POPUP, 0, reinterpret_cast<LPARAM>(heap_str))) {
            delete heap_str;
        }
    }

    void post_to_viewer_threadsafe(std::string json_str) {
        if (!main_hwnd) return;
        auto* heap_str = new std::string(std::move(json_str));
        if (!PostMessageW(main_hwnd, WM_APP_POST_VIEWER, 0, reinterpret_cast<LPARAM>(heap_str))) {
            delete heap_str;
        }
    }

    void scan_fonts_and_push() {
        std::filesystem::path fonts_dir = exe_dir / "fonts";
        std::error_code ec;
        std::filesystem::create_directories(fonts_dir, ec);
        std::vector<std::pair<std::string, std::string>> items;
        if (std::filesystem::exists(fonts_dir, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(fonts_dir, ec)) {
                if (!entry.is_regular_file()) continue;
                std::string ext = entry.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (ext == ".ttf" || ext == ".otf" || ext == ".woff" || ext == ".woff2") {
                    std::string fname = entry.path().filename().string();
                    std::string fam = entry.path().stem().string();
                    std::replace(fam.begin(), fam.end(), '_', ' ');
                    items.emplace_back(fam, fname);
                }
            }
        }
        std::sort(items.begin(), items.end());
        std::string sel_font;
        bool apply_all = false;
        {
            std::lock_guard<std::mutex> lk(prefs_mu);
            sel_font = prefs.font_family;
            apply_all = prefs.apply_font_all;
        }
        std::ostringstream os;
        os << "{\"type\":\"fonts_list\",\"selectedFont\":\"" << json_escape(sel_font)
           << "\",\"applyAll\":" << (apply_all ? "true" : "false") << ",\"fonts\":[";
        for (size_t i = 0; i < items.size(); ++i) {
            if (i > 0) os << ",";
            os << "{\"family\":\"" << json_escape(items[i].first)
               << "\",\"file\":\"" << json_escape(items[i].second) << "\"}";
        }
        os << "]}";
        main_wv.post_json(os.str());
    }

    // Point 5 exact flowchart:
    // Audio played -> Google Translate TTS -> Cache MP3 on disk (<data_dir>/audio_cache/) -> Play cached MP3
    // If offline or fetch fails -> Fallback immediately to local Windows 11 SAPI5 Japanese TTS!
    void play_audio_smart(const std::string& text, const std::string& reading, bool to_popup) {
        std::string spoken = reading.empty() ? text : reading;
        if (spoken.empty()) return;
        std::thread([this, spoken, to_popup]() {
            std::filesystem::path cache_dir = data_dir / L"audio_cache";
            std::error_code ec;
            std::filesystem::create_directories(cache_dir, ec);
            std::filesystem::path cache_file = cache_dir / (fnv1a64_hex(spoken) + ".mp3");

            std::vector<uint8_t> mp3_bytes;
            if (std::filesystem::exists(cache_file, ec) && std::filesystem::file_size(cache_file, ec) >= 256) {
                std::ifstream ifs(cache_file, std::ios::binary);
                mp3_bytes.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
                YOMI_TRACE("AUDIO", "Cache hit (" + std::to_string(mp3_bytes.size()) + " bytes) for "" + spoken + """);
            } else {
                std::string url = "https://translate.google.com/translate_tts?ie=UTF-8&tl=ja&client=tw-ob&q=" + url_encode_utf8(spoken);
                auto res = yomi::net::http_get_bytes(url, 6, nullptr, 4ULL * 1024 * 1024);
                if (res.ok && res.status_code == 200 && res.body.size() >= 256) {
                    mp3_bytes = std::move(res.body);
                    std::ofstream ofs(cache_file, std::ios::binary | std::ios::trunc);
                    if (ofs) ofs.write(reinterpret_cast<const char*>(mp3_bytes.data()), static_cast<std::streamsize>(mp3_bytes.size()));
                    YOMI_INFO("AUDIO", "Fetched & cached Google Translate TTS (" + std::to_string(mp3_bytes.size()) + " bytes) for "" + spoken + """);
                } else {
                    YOMI_WARN("AUDIO", "Google Translate TTS unavailable (" + res.error + "), falling back to local offline SAPI TTS.");
                }
            }

            if (mp3_bytes.size() >= 256) {
                std::string b64 = base64_encode(mp3_bytes.data(), mp3_bytes.size());
                std::string msg = "{\"type\":\"play_audio_data\",\"dataUrl\":\"data:audio/mpeg;base64," + b64 + "\"}";
                if (to_popup) post_to_popup_threadsafe(std::move(msg));
                else post_to_shell_threadsafe(std::move(msg));
            } else {
                tts.speak_async(spoken);
            }
        }).detach();
    }

    // Point 8: Full Japanese sentence translation via Google Translate when Yomitan dictionary lookup isn't enough
    void translate_text_async(const std::string& text) {
        if (text.empty()) return;
        std::thread([this, text]() {
            std::string url = "https://translate.googleapis.com/translate_a/single?client=gtx&sl=ja&tl=en&dt=t&q=" + url_encode_utf8(text);
            auto res = yomi::net::http_get_bytes(url, 8, nullptr, 1ULL * 1024 * 1024);
            if (!res.ok || res.status_code != 200 || res.body.empty()) {
                post_to_popup_threadsafe("{\"type\":\"translation_result\",\"ok\":false,\"error\":\"Offline or Google Translate unreachable\"}");
                return;
            }
            try {
                auto j = yomi::json::parse(res.body_string());
                std::string translated;
                if (j.is_array() && !j.as_array().empty() && j.as_array()[0].is_array()) {
                    for (const auto& seg : j.as_array()[0].as_array()) {
                        if (seg.is_array() && !seg.as_array().empty() && seg.as_array()[0].is_string()) {
                            translated += seg.as_array()[0].as_string();
                        }
                    }
                }
                if (!translated.empty()) {
                    post_to_popup_threadsafe("{\"type\":\"translation_result\",\"ok\":true,\"translated\":\"" + json_escape(translated) + "\"}");
                } else {
                    post_to_popup_threadsafe("{\"type\":\"translation_result\",\"ok\":false,\"error\":\"No translation returned\"}");
                }
            } catch (...) {
                post_to_popup_threadsafe("{\"type\":\"translation_result\",\"ok\":false,\"error\":\"Failed to parse translation\"}");
            }
        }).detach();
    }

    void push_native_status() {
        auto st = yomi::ocr::HybridOcrEngine::inspect_all_models(data_dir);
        double mb = static_cast<double>(st.total_bytes) / (1024.0 * 1024.0);
        DesktopPrefs p;
        {
            std::lock_guard<std::mutex> lk(prefs_mu);
            p = prefs;
        }
        char mb_buf[32];
        std::snprintf(mb_buf, sizeof(mb_buf), "%.1f", mb);
        std::ostringstream os;
        os << "{\"type\":\"native_status\""
           << ",\"meikiReady\":" << (st.meiki_ready ? "true" : "false")
           << ",\"ppocr6Ready\":" << (st.ppocr6_ready ? "true" : "false")
           << ",\"ndlocr2Ready\":" << (st.ndlocr2_ready ? "true" : "false")
           << ",\"ppocrReady\":" << (st.ppocr_ready ? "true" : "false")
           << ",\"mangaReady\":" << (st.manga_ready ? "true" : "false")
           << ",\"winrtReady\":true"
           << ",\"installedNeuralCount\":" << st.installed_neural_count
           << ",\"modelsSizeMb\":\"" << mb_buf << "\""
           << ",\"meikiSizeMb\":\"" << mb_buf << "\""
           << ",\"meikiDetail\":\"" << json_escape(st.installed_neural_count > 0 ? "Offline Hybrid Models Ready" : "Offline models missing in data/models") << "\""
           << ",\"ttsVoice\":\"" << json_escape(tts.active_voice_name()) << "\""
           << ",\"computeProvider\":\"" << json_escape(yomi::ocr::OrtSharedRuntime::instance().active_provider_label()) << "\""
           << ",\"version\":\"2.0.0\""
           << ",\"prefs\":{"
           << "\"ocrEngine\":\"" << json_escape(p.ocr_engine) << "\","
           << "\"scanHotkey\":\"" << json_escape(p.scan_hotkey) << "\","
           << "\"manualHotkey\":\"" << json_escape(p.manual_hotkey) << "\","
           << "\"closeToTray\":" << (p.close_to_tray ? "true" : "false") << ","
           << "\"blockEnglish\":" << (p.block_english ? "true" : "false") << ","
           << "\"contextOkurigana\":" << (p.context_okurigana ? "true" : "false") << ","
           << "\"rememberPopupPos\":" << (p.remember_popup_pos ? "true" : "false") << ","
           << "\"multilineHotkey\":\"" << json_escape(p.multiline_hotkey) << "\","
           << "\"scanRomaji\":" << (p.scan_romaji ? "true" : "false") << ","
           << "\"nativeTextFirst\":" << (p.native_text_first ? "true" : "false") << ","
           << "\"mediaSubBridge\":" << (p.media_sub_bridge ? "true" : "false") << ","
           << "\"windowCaptureFirst\":" << (p.window_capture_first ? "true" : "false") << ","
           << "\"computeMode\":\"" << json_escape(p.compute_mode) << "\","
           << "\"setupCompleted\":" << (p.setup_completed ? "true" : "false")
           << "}}";
        main_wv.post_json(os.str());
    }

    void check_anki_connect_async() {
        std::thread([this]() {
            auto res = yomi::net::http_get_bytes("http://127.0.0.1:8765/", 2, nullptr, 65536);
            bool ok = res.ok && (res.status_code == 200 || res.status_code == 405);
            std::string detail = ok ? "AnkiConnect reachable on 127.0.0.1:8765"
                                    : "AnkiConnect not detected on 127.0.0.1:8765 (start Anki with plugin 2055492159)";
            post_to_shell_threadsafe("{\"type\":\"anki_status\",\"connected\":" + std::string(ok ? "true" : "false") +
                                     ",\"detail\":\"" + json_escape(detail) + "\"}");
        }).detach();
    }

    void show_popup_near(int anchor_x, int anchor_y, const RECT& hl_rect, const std::string& query, const std::string& full_line, size_t offset, const std::string& engine) {
        if (!popup_hwnd || !popup_wv.is_ready()) return;
        int pw = 520, ph = 380;
        std::string cur_theme = "light";
        bool use_saved_pos = false;
        int saved_x = 0, saved_y = 0;
        {
            std::lock_guard<std::mutex> lk(prefs_mu);
            pw = std::clamp(prefs.popup_width, 320, 960);
            ph = std::clamp(prefs.popup_height, 220, 760);
            cur_theme = prefs.theme;
            use_saved_pos = (prefs.remember_popup_pos && prefs.has_popup_pos);
            saved_x = prefs.popup_last_x;
            saved_y = prefs.popup_last_y;
        }

        int px = 0, py = 0;
        if (use_saved_pos) {
            POINT spt{saved_x, saved_y};
            HMONITOR mon = MonitorFromPoint(spt, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            GetMonitorInfoW(mon, &mi);
            px = std::clamp(saved_x, static_cast<int>(mi.rcWork.left) + 8, std::max(static_cast<int>(mi.rcWork.left) + 8, static_cast<int>(mi.rcWork.right) - pw - 8));
            py = std::clamp(saved_y, static_cast<int>(mi.rcWork.top) + 8, std::max(static_cast<int>(mi.rcWork.top) + 8, static_cast<int>(mi.rcWork.bottom) - ph - 8));
        } else {
            POINT pt{anchor_x, anchor_y};
            HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            GetMonitorInfoW(mon, &mi);

            // Guaranteed non-overlapping clearance (>= 28px) from BOTH the Japanese entity AND the red highlight box!
            constexpr int kGap = 28;
            int box_l = (hl_rect.right > hl_rect.left) ? hl_rect.left : anchor_x - 16;
            int box_t = (hl_rect.bottom > hl_rect.top) ? hl_rect.top : anchor_y - 16;
            int box_r = (hl_rect.right > hl_rect.left) ? hl_rect.right : anchor_x + 16;
            int box_b = (hl_rect.bottom > hl_rect.top) ? hl_rect.bottom : anchor_y + 16;

            px = std::clamp(box_l, static_cast<int>(mi.rcWork.left) + 8, std::max(static_cast<int>(mi.rcWork.left) + 8, static_cast<int>(mi.rcWork.right) - pw - 8));
            py = box_b + kGap;
            if (py + ph <= mi.rcWork.bottom - 8) {
                // Fits cleanly BELOW red box with 28px clearance
            } else if (box_t - kGap - ph >= mi.rcWork.top + 8) {
                // Fits cleanly ABOVE red box with 28px clearance
                py = box_t - kGap - ph;
            } else if (box_r + kGap + pw <= mi.rcWork.right - 8) {
                // Fits cleanly to the RIGHT of red box with 28px clearance
                px = box_r + kGap;
                py = std::clamp(box_t, static_cast<int>(mi.rcWork.top) + 8, std::max(static_cast<int>(mi.rcWork.top) + 8, static_cast<int>(mi.rcWork.bottom) - ph - 8));
            } else if (box_l - kGap - pw >= mi.rcWork.left + 8) {
                // Fits cleanly to the LEFT of red box with 28px clearance
                px = box_l - kGap - pw;
                py = std::clamp(box_t, static_cast<int>(mi.rcWork.top) + 8, std::max(static_cast<int>(mi.rcWork.top) + 8, static_cast<int>(mi.rcWork.bottom) - ph - 8));
            } else {
                py = std::clamp(box_b + kGap, static_cast<int>(mi.rcWork.top) + 8, std::max(static_cast<int>(mi.rcWork.top) + 8, static_cast<int>(mi.rcWork.bottom) - ph - 8));
            }
        }

        SetWindowPos(popup_hwnd, HWND_TOPMOST, px, py, pw, ph, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        popup_wv.resize_to_parent();
        popup_wv.set_visible(true);
        popup_visible.store(true);

        std::ostringstream os;
        os << "{\"type\":\"show_lookup\""
           << ",\"query\":\"" << json_escape(query) << "\""
           << ",\"full\":\"" << json_escape(full_line) << "\""
           << ",\"fullOffset\":" << offset
           << ",\"engine\":\"" << json_escape(engine) << "\"}";
        popup_wv.post_json(os.str());
    }

    void close_manual_viewer() {
        if (viewer_hwnd) {
            viewer_wv.set_visible(false);
            ShowWindow(viewer_hwnd, SW_HIDE);
        }
    }

    void hide_popup() {
        popup_visible.store(false);
        if (popup_hwnd) ShowWindow(popup_hwnd, SW_HIDE);
        close_manual_viewer(); // Auto-close Manual Scanning viewer whenever the pop-up closes!
        overlay.hide();
        {
            std::lock_guard<std::mutex> hlk(hover_mu);
            memorized_text.clear();
            memorized_boxes.clear();
            memorized_outline = {};
            last_traced_text.clear();
            last_traced_boxes.clear();
            last_traced_outline = {};
            last_traced_memorized = false;
        }
    }

    // Multi-line memorize hotkey handler: locks the currently (or most recently) traced line into
    // memorized_text/memorized_outline until the user closes the popup via X — works seamlessly
    // for BOTH horizontal & vertical dense lines, even if the scan hotkey was already released!
    void memorize_active_line() {
        std::string combined_text;
        yomi::img::GlyphOutlineBitmap combined_outline;
        std::string eng_label = "Hybrid";
        {
            std::lock_guard<std::mutex> hlk(hover_mu);
            if (last_traced_memorized) return; // Prevent accidental double-memorize on key repeat
            std::string cur_line;
            std::vector<yomi::ocr::GlyphSpanBox> cur_boxes;
            yomi::img::GlyphOutlineBitmap cur_out;

            if (hover_sel.active && !hover_sel.chars.empty()) {
                for (size_t i = 0; i < hover_sel.chars.size(); ++i) {
                    if (i < hover_sel.selected_flags.size() && hover_sel.selected_flags[i]) {
                        cur_line.append(hover_sel.chars[i]);
                        if (i < hover_sel.screen_boxes.size()) cur_boxes.push_back(hover_sel.screen_boxes[i]);
                    }
                }
                if (cur_line.empty()) {
                    cur_line = hover_sel.full_line;
                    cur_boxes = hover_sel.screen_boxes;
                }
                if (hover_sel.roi_image && !cur_boxes.empty()) {
                    cur_out = yomi::img::extract_glyph_outline_mask(*hover_sel.roi_image, hover_sel.roi_left, hover_sel.roi_top, cur_boxes, 1);
                }
                if (!hover_sel.prior_text.empty()) {
                    cur_line = append_dedup_utf8(hover_sel.prior_text, cur_line);
                    std::vector<yomi::ocr::GlyphSpanBox> merged_b = hover_sel.prior_boxes;
                    merged_b.insert(merged_b.end(), cur_boxes.begin(), cur_boxes.end());
                    cur_boxes = std::move(merged_b);
                    cur_out = merge_glyph_outlines(hover_sel.prior_outline, cur_out);
                }
                eng_label = hover_sel.engine_label;
            } else if (!last_traced_text.empty()) {
                // Scan hotkey was released before pressing Memorize hotkey -> use preserved snapshot!
                cur_line = last_traced_text;
                cur_boxes = last_traced_boxes;
                cur_out = last_traced_outline;
                eng_label = last_traced_engine;
            } else {
                return;
            }

            if (cur_line.empty()) return;
            memorized_text.append(cur_line);
            for (const auto& b : cur_boxes) memorized_boxes.push_back(b);
            memorized_outline = merge_glyph_outlines(memorized_outline, cur_out);
            last_traced_memorized = true;

            // Reset active line so user can immediately trace the next horizontal or vertical line!
            hover_sel.active = false;
            hover_sel.prior_text.clear();
            hover_sel.prior_boxes.clear();
            hover_sel.prior_outline = {};
            combined_text = memorized_text;
            combined_outline = memorized_outline;
        }
        if (!combined_outline.mask.empty() && combined_outline.width > 0 && combined_outline.height > 0) {
            overlay.show_glyph_outline(combined_outline.screen_left, combined_outline.screen_top,
                                       combined_outline.width, combined_outline.height, combined_outline.mask);
        }
        if (!combined_text.empty() && popup_visible.load() && popup_wv.is_ready()) {
            std::ostringstream os;
            os << "{\"type\":\"show_lookup\",\"query\":\"" << json_escape(combined_text)
               << "\",\"full\":\"" << json_escape(combined_text)
               << "\",\"fullOffset\":0,\"engine\":\"" << json_escape(eng_label + " (Multi-Line)") << "\"}";
            popup_wv.post_json(os.str());
        }
        YOMI_INFO("MULTILINE", "Memorized line -> buffer=\"" + combined_text + "\"");
    }


    // Instant (<1ms) 1-by-1 accumulative selection check against the active cached line while hotkey is held
    bool try_accumulate_hover_1by1(int cx, int cy) {
        std::lock_guard<std::mutex> hlk(hover_mu);
        if (!hover_sel.active || hover_sel.screen_boxes.empty()) return false;

        // If cursor is outside the active line's padded bounding rect, allow a fresh OCR scan on another line
        if (cx < hover_sel.line_min_x - 32.0 || cx > hover_sel.line_max_x + 32.0 ||
            cy < hover_sel.line_min_y - 32.0 || cy > hover_sel.line_max_y + 32.0) {
            return false;
        }

        // Cursor is INSIDE the active line: NEVER re-trigger OCR across kerning gaps (always return true!)
        size_t hit_idx = static_cast<size_t>(-1);
        double best_d2 = 1e18;
        for (size_t i = 0; i < hover_sel.screen_boxes.size(); ++i) {
            const auto& b = hover_sel.screen_boxes[i];
            if (cx >= b.x - 2.0 && cx <= b.x + b.width + 2.0 &&
                cy >= b.y - 12.0 && cy <= b.y + b.height + 12.0) {
                double dx = cx - (b.x + b.width * 0.5);
                double dy = cy - (b.y + b.height * 0.5);
                double d2 = dx * dx + dy * dy;
                if (d2 < best_d2) { best_d2 = d2; hit_idx = i; }
            }
        }
        // In a kerning gap between two characters -> keep current selection intact without re-running OCR!
        if (hit_idx == static_cast<size_t>(-1)) return true;

        // Staying on the exact same character -> do nothing (zero flicker, zero boldening!)
        if (hit_idx == hover_sel.last_hovered_idx) {
            return true;
        }
        hover_sel.last_hovered_idx = hit_idx;

        if (hover_sel.selected_flags.size() != hover_sel.chars.size()) {
            hover_sel.selected_flags.assign(hover_sel.chars.size(), false);
        }
        // User's exact rule: hovering unselected char selects it; REHOVERING already-selected char DESELECTS it!
        hover_sel.selected_flags[hit_idx] = !hover_sel.selected_flags[hit_idx];

        size_t new_start = hover_sel.chars.size();
        size_t new_end = 0;
        std::string selected = memorized_text + hover_sel.prior_text;
        double min_x = 1e9, min_y = 1e9, max_x = -1e9, max_y = -1e9;
        for (const auto& pb : hover_sel.prior_boxes) {
            min_x = std::min(min_x, pb.x);
            min_y = std::min(min_y, pb.y);
            max_x = std::max(max_x, pb.x + pb.width);
            max_y = std::max(max_y, pb.y + pb.height);
        }
        std::vector<yomi::ocr::GlyphSpanBox> cur_boxes;
        for (size_t i = 0; i < hover_sel.chars.size(); ++i) {
            if (!hover_sel.selected_flags[i]) continue;
            if (new_start == hover_sel.chars.size()) new_start = i;
            new_end = i;
            selected.append(hover_sel.chars[i]);
            const auto& b = hover_sel.screen_boxes[i];
            cur_boxes.push_back(b);
            min_x = std::min(min_x, b.x);
            min_y = std::min(min_y, b.y);
            max_x = std::max(max_x, b.x + b.width);
            max_y = std::max(max_y, b.y + b.height);
        }
        hover_sel.sel_start = (new_start < hover_sel.chars.size()) ? new_start : 0;
        hover_sel.sel_end = new_end;

        if (selected.empty()) {
            PostMessageW(main_hwnd, WM_APP_HIDE_OVERLAY, 0, 0);
            return true;
        }

        auto* payload = new OcrHitPayload();
        std::string base_prefix = memorized_text + hover_sel.prior_text;
        payload->full_line = base_prefix.empty() ? hover_sel.full_line : (base_prefix + hover_sel.full_line);
        payload->forward_slice = selected;
        payload->engine_label = hover_sel.engine_label;
        payload->char_offset = hover_sel.prior_text.empty() ? new_start : 0;
        payload->roi_left = 0;
        payload->roi_top = 0;
        payload->cursor_x = cx;
        payload->cursor_y = cy;
        payload->initial_highlight = {min_x, min_y, std::max(4.0, max_x - min_x), std::max(4.0, max_y - min_y)};
        yomi::img::GlyphOutlineBitmap line_only_outline;
        if (hover_sel.roi_image) {
            auto cur_outline = yomi::img::extract_glyph_outline_mask(*hover_sel.roi_image, hover_sel.roi_left, hover_sel.roi_top, cur_boxes, 1);
            line_only_outline = merge_glyph_outlines(hover_sel.prior_outline, cur_outline);
            payload->outline = merge_glyph_outlines(memorized_outline, line_only_outline);
        }
        // Snapshot current line (without memorized prefix) so Memorize hotkey works even after scan hotkey release!
        std::string cur_only;
        for (size_t i = 0; i < hover_sel.chars.size(); ++i) {
            if (hover_sel.selected_flags[i]) cur_only.append(hover_sel.chars[i]);
        }
        last_traced_text = append_dedup_utf8(hover_sel.prior_text, cur_only);
        last_traced_boxes = hover_sel.prior_boxes;
        last_traced_boxes.insert(last_traced_boxes.end(), cur_boxes.begin(), cur_boxes.end());
        last_traced_outline = line_only_outline;
        last_traced_engine = hover_sel.engine_label;
        last_traced_memorized = false;
        // Leave char_boxes empty to signal this is a cached 1-by-1 accumulation update (keep existing hover_sel!)
        YOMI_TRACE("HOVER_1BY1", "Accumulated [" + std::to_string(new_start) + ".." + std::to_string(new_end) + "] -> \"" + selected + "\"");
        PostMessageW(main_hwnd, WM_APP_SHOW_OCR_HIT, 1, reinterpret_cast<LPARAM>(payload));
        return true;
    }

    void reset_hover_selection() {
        std::lock_guard<std::mutex> hlk(hover_mu);
        hover_sel.active = false;
        hover_sel.prior_text.clear();
        hover_sel.prior_boxes.clear();
        hover_sel.prior_outline = {};
    }

    void trigger_under_cursor_scan(int cx, int cy) {
        if (ocr_paused.load() || ocr_busy.exchange(true)) return;
        DesktopPrefs p;
        {
            std::lock_guard<std::mutex> lk(prefs_mu);
            p = prefs;
        }
        std::thread([this, cx, cy, p]() {
            const bool eff_block_english_pre = (p.block_english && !p.scan_romaji);

            // Tier 1 Fast-Path: Direct Media Subtitle Bridge (MPV Named Pipe IPC / VLC Localhost UDP)
            if (p.media_sub_bridge) {
                std::string proc_stem = yomi::native_text::get_process_name_at_point(cx, cy);
                if (proc_stem == "mpv" || proc_stem == "vlc") {
                    auto sub = media_bridge.query_for_process(proc_stem);
                    if (sub.found && !sub.text.empty() &&
                        (!eff_block_english_pre || yomi::ja::is_string_partially_japanese(sub.text))) {
                        auto* payload = new OcrHitPayload();
                        payload->full_line = sub.text;
                        payload->forward_slice = sub.text;
                        payload->engine_label = sub.source;
                        payload->char_offset = 0;
                        payload->roi_left = 0;
                        payload->roi_top = 0;
                        payload->cursor_x = cx;
                        payload->cursor_y = cy;
                        payload->initial_highlight = {static_cast<double>(cx - 24), static_cast<double>(cy - 14), 48.0, 28.0};
                        YOMI_TRACE("TIER1_MEDIA", sub.source + " hit in " + std::to_string(sub.elapsed_ms) + " ms: "" + sub.text + """);
                        PostMessageW(main_hwnd, WM_APP_SHOW_OCR_HIT, 0, reinterpret_cast<LPARAM>(payload));
                        ocr_busy.store(false);
                        return;
                    }
                }
            }

            // Tier 0 Fast-Path: In-Process Native Text Extraction (IUIAutomation TextPattern + IAccessible2, <5ms)
            if (p.native_text_first) {
                auto nt = yomi::native_text::read_text_at_point(cx, cy, 80, true);
                if (nt.found && !nt.forward_slice.empty()) {
                    bool is_ja = yomi::ja::is_string_partially_japanese(nt.forward_slice) ||
                                 yomi::ja::is_string_partially_japanese(nt.full_line);
                    if (!eff_block_english_pre || is_ja) {
                        auto* payload = new OcrHitPayload();
                        payload->full_line = std::move(nt.full_line);
                        payload->forward_slice = std::move(nt.forward_slice);
                        payload->engine_label = nt.provider;
                        payload->char_offset = nt.char_offset;
                        payload->roi_left = 0;
                        payload->roi_top = 0;
                        payload->cursor_x = cx;
                        payload->cursor_y = cy;
                        payload->initial_highlight = (nt.char_rect.width > 1.0 && nt.char_rect.height > 1.0)
                            ? nt.char_rect
                            : yomi::ocr::GlyphSpanBox{static_cast<double>(cx - 12), static_cast<double>(cy - 12), 24.0, 24.0};
                        YOMI_TRACE("TIER0_NATIVE", nt.provider + " (" + nt.process_name + ") hit in " +
                                   std::to_string(nt.elapsed_ms) + " ms: "" + payload->forward_slice + """);
                        PostMessageW(main_hwnd, WM_APP_SHOW_OCR_HIT, 0, reinterpret_cast<LPARAM>(payload));
                        ocr_busy.store(false);
                        return;
                    } else if (p.scan_romaji) {
                        auto r = yomi::romaji::extract_romaji_word_from_line(nt.full_line, nt.char_offset);
                        if (r.is_romaji) {
                            auto* payload = new OcrHitPayload();
                            payload->full_line = r.hiragana;
                            payload->forward_slice = r.hiragana;
                            payload->engine_label = nt.provider + " (Romaji)";
                            payload->char_offset = 0;
                            payload->roi_left = 0;
                            payload->roi_top = 0;
                            payload->cursor_x = cx;
                            payload->cursor_y = cy;
                            payload->initial_highlight = (nt.char_rect.width > 1.0 && nt.char_rect.height > 1.0)
                                ? nt.char_rect
                                : yomi::ocr::GlyphSpanBox{static_cast<double>(cx - 12), static_cast<double>(cy - 12), 24.0, 24.0};
                            payload->is_romaji_candidate = true;
                            payload->romaji_raw = r.raw_latin;
                            payload->romaji_katakana = r.katakana;
                            PostMessageW(main_hwnd, WM_APP_SHOW_OCR_HIT, 0, reinterpret_cast<LPARAM>(payload));
                            ocr_busy.store(false);
                            return;
                        }
                    }
                }
            }

            if (overlay.hwnd() && IsWindowVisible(overlay.hwnd()) && !overlay.is_manual_interactive()) {
                SendMessageW(main_hwnd, WM_APP_HIDE_OVERLAY, 0, 0);
                Sleep(8); // Let DWM clear our red contour before capture so OCR never reads prior red pixels!
            }
            // Tier 2: Window-First Capture (PrintWindow PW_RENDERFULLCONTENT -> GDI BitBlt fallback)
            auto cap = yomi::cap::capture_cursor_roi_smart(cx, cy, 1080, 760, p.window_capture_first);
            double local_x = static_cast<double>(cx - cap.left);
            double local_y = static_cast<double>(cy - cap.top);
            yomi::ocr::DetBox excl{};
            bool has_excl = false;
            if (popup_visible.load() && popup_hwnd) {
                RECT prc{};
                if (GetWindowRect(popup_hwnd, &prc)) {
                    excl = {prc.left - cap.left, prc.top - cap.top, prc.right - cap.left, prc.bottom - cap.top, 1.0f};
                    has_excl = true;
                }
            }
            std::vector<yomi::core::OcrLine> lines;
            std::string engine_label = "Hybrid";
            auto engine = get_hybrid_ocr();
            // STRICT SINGLE-PASS OCR: never invoke recognize_under_cursor twice on the same capture!
            const bool eff_block_english = (p.block_english && !p.scan_romaji);
            if (engine) {
                auto hr = engine->recognize_under_cursor(cap.image, local_x, local_y, p.ocr_engine, eff_block_english, has_excl ? &excl : nullptr);
                if (hr.ok && !hr.lines.empty()) {
                    lines = std::move(hr.lines);
                    engine_label = std::move(hr.engine_label);
                }
            }
            // Match Japanese first with forgiving 12px tolerance so lines already detected under cursor are never dropped!
            auto hit = yomi::ocr::match_cursor_in_ocr(lines, local_x, local_y, true, 12.0);

            // Smart Romaji Detection Gate (reuses the ALREADY-COMPUTED lines — 0 ms, 0 extra OCR calls!)
            if (!hit.found && p.scan_romaji && !lines.empty()) {
                auto lhit = yomi::ocr::match_cursor_in_ocr(lines, local_x, local_y, false, 12.0);
                if (lhit.found && !lhit.full_line.empty() && !yomi::ja::is_string_partially_japanese(lhit.full_line)) {
                    auto r = yomi::romaji::extract_romaji_word_from_line(lhit.full_line, lhit.char_offset);
                    if (r.is_romaji) {
                        auto* payload = new OcrHitPayload();
                        payload->full_line = r.hiragana;
                        payload->forward_slice = r.hiragana;
                        payload->engine_label = engine_label + " (Romaji)";
                        payload->char_offset = 0;
                        payload->roi_left = cap.left;
                        payload->roi_top = cap.top;
                        payload->cursor_x = cx;
                        payload->cursor_y = cy;
                        payload->initial_highlight = lhit.initial_highlight;
                        payload->is_romaji_candidate = true;
                        payload->romaji_raw = r.raw_latin;
                        payload->romaji_katakana = r.katakana;
                        PostMessageW(main_hwnd, WM_APP_SHOW_OCR_HIT, 0, reinterpret_cast<LPARAM>(payload));
                        ocr_busy.store(false);
                        return;
                    }
                }
            }

            if (hit.found && !hit.forward_slice.empty()) {
                // User's exact principle: ALWAYS start selection at 1 single character (e.g. 告 -> つぐる),
                // then accumulate 1-by-1 (告 -> 告ら -> 告らせ) ONLY as the mouse sweeps over additional characters!
                auto cps = yomi::utf8::decode(hit.forward_slice);
                if (!cps.empty()) hit.forward_slice = yomi::utf8::encode_one(cps[0]);
                if (hit.char_offset < hit.char_boxes.size()) {
                    hit.initial_highlight = hit.char_boxes[hit.char_offset];
                }
                auto* payload = new OcrHitPayload();
                payload->full_line = std::move(hit.full_line);
                payload->forward_slice = std::move(hit.forward_slice);
                payload->engine_label = engine_label;
                payload->char_offset = hit.char_offset;
                payload->roi_left = cap.left;
                payload->roi_top = cap.top;
                payload->cursor_x = cx;
                payload->cursor_y = cy;
                auto roi_ptr = std::make_shared<yomi::img::ImageBGRA>(std::move(cap.image));
                payload->roi_image = roi_ptr;
                payload->char_boxes = std::move(hit.char_boxes);
                payload->initial_highlight = hit.initial_highlight;
                yomi::ocr::GlyphSpanBox init_screen_box{
                    cap.left + hit.initial_highlight.x,
                    cap.top + hit.initial_highlight.y,
                    hit.initial_highlight.width,
                    hit.initial_highlight.height
                };
                payload->outline = yomi::img::extract_glyph_outline_mask(*roi_ptr, cap.left, cap.top, {init_screen_box}, 1);
                PostMessageW(main_hwnd, WM_APP_SHOW_OCR_HIT, 0, reinterpret_cast<LPARAM>(payload));
            }
            ocr_busy.store(false);
        }).detach();
    }

    void open_manual_viewer(const ManualBoxState& box) {
        if (box.width < 12.0f || box.height < 12.0f || !viewer_hwnd || !viewer_wv.is_ready()) return;
        float diag = std::hypot(box.width, box.height);
        int half = static_cast<int>(std::ceil(diag * 0.5f)) + 8;
        int cap_l = static_cast<int>(std::floor(box.cx)) - half;
        int cap_t = static_cast<int>(std::floor(box.cy)) - half;
        auto cap = yomi::cap::capture_screen_rect(cap_l, cap_t, half * 2, half * 2);
        float local_cx = box.cx - static_cast<float>(cap.left);
        float local_cy = box.cy - static_cast<float>(cap.top);
        auto upright = yomi::img::extract_rotated_rect_upright(
            cap.image, local_cx, local_cy, box.width, box.height, box.angle_deg, 1.0f);
        if (upright.width <= 4 || upright.height <= 4) upright = cap.image;

        std::string b64 = encode_bgra_to_bmp_base64(upright);
        if (b64.empty()) return;
        {
            std::lock_guard<std::mutex> lk(viewer_mu);
            manual_viewer_img = upright;
            manual_viewer_upscaled_img = {};
        }

        std::string cur_theme = "dark";
        {
            std::lock_guard<std::mutex> lk(prefs_mu);
            cur_theme = prefs.theme;
        }
        int vw = std::clamp(upright.width + 44, 280, 960);
        int vh = std::clamp(upright.height + 76, 200, 740);
        int vx = std::max(16, static_cast<int>(box.cx) - vw / 2);
        int vy = std::max(16, static_cast<int>(box.cy) - vh / 2);

        SetWindowPos(viewer_hwnd, HWND_TOPMOST, vx, vy, vw, vh, SWP_SHOWWINDOW);
        viewer_wv.resize_to_parent();
        viewer_wv.set_visible(true);
        SetForegroundWindow(viewer_hwnd);

        std::string msg = "{\"type\":\"load_manual_image\",\"theme\":\"" + json_escape(cur_theme) +
                          "\",\"dataUrl\":\"data:image/bmp;base64," + b64 + "\"}";
        viewer_wv.post_json(msg);
        YOMI_INFO("MANUAL_VIEWER", "Opened captured image review window (" + std::to_string(upright.width) + "x" + std::to_string(upright.height) + ")");
    }

    void scan_manual_viewer_image(int extra_angle_deg, bool use_upscaled = false) {
        if (ocr_paused.load() || ocr_busy.exchange(true)) return;
        yomi::img::ImageBGRA base_img;
        {
            std::lock_guard<std::mutex> lk(viewer_mu);
            base_img = (use_upscaled && !manual_viewer_upscaled_img.pixels.empty()) ? manual_viewer_upscaled_img : manual_viewer_img;
        }
        if (base_img.width <= 4 || base_img.height <= 4) {
            ocr_busy.store(false);
            return;
        }
        DesktopPrefs p;
        {
            std::lock_guard<std::mutex> lk(prefs_mu);
            p = prefs;
        }
        RECT vrc{};
        if (viewer_hwnd) GetWindowRect(viewer_hwnd, &vrc);
        std::thread([this, base_img, extra_angle_deg, p, vrc]() {
            yomi::img::ImageBGRA target = base_img;
            int norm = ((extra_angle_deg % 360) + 360) % 360;
            if (norm != 0) {
                float rad = static_cast<float>(norm) * 3.14159265358979323846f / 180.0f;
                float c = std::abs(std::cos(rad));
                float s = std::abs(std::sin(rad));
                float rw = base_img.width * c + base_img.height * s;
                float rh = base_img.width * s + base_img.height * c;
                target = yomi::img::extract_rotated_rect_upright(
                    base_img, base_img.width * 0.5f, base_img.height * 0.5f,
                    rw, rh, static_cast<float>(-norm), 1.5f);
            }
            std::string recognized;
            std::string engine_label = "Hybrid Manual";
            if (auto engine = get_hybrid_ocr()) {
                auto hr = engine->recognize_manual_crop(target, p.ocr_engine, p.block_english);
                if (hr.ok && !hr.full_text.empty()) {
                    recognized = std::move(hr.full_text);
                    engine_label = std::move(hr.engine_label);
                }
            }
            if (!recognized.empty() && (!p.block_english || yomi::ja::is_string_partially_japanese(recognized))) {
                auto* payload = new OcrHitPayload();
                payload->full_line = recognized;
                payload->forward_slice = recognized;
                payload->engine_label = engine_label;
                payload->char_offset = 0;
                payload->roi_left = vrc.left;
                payload->roi_top = vrc.top;
                payload->cursor_x = (vrc.left + vrc.right) / 2;
                payload->cursor_y = vrc.bottom;
                payload->initial_highlight = {0.0, 0.0, static_cast<double>(vrc.right - vrc.left), static_cast<double>(vrc.bottom - vrc.top)};
                PostMessageW(main_hwnd, WM_APP_SHOW_OCR_HIT, 0, reinterpret_cast<LPARAM>(payload));
            }
            ocr_busy.store(false);
        }).detach();
    }

    void handle_viewer_message(const std::string& json_str) {
        try {
            auto j = yomi::json::parse(json_str);
            std::string type = j["type"].as_string_or("");
            if (type == "close_manual_viewer") {
                close_manual_viewer();
            } else if (type == "drag_manual_viewer" && viewer_hwnd) {
                ReleaseCapture();
                SendMessageW(viewer_hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            } else if (type == "scan_manual_viewer") {
                int ang = static_cast<int>(j["angle"].as_int(0));
                bool up = j.contains("upscaled") && j["upscaled"].as_bool();
                scan_manual_viewer_image(ang, up);
            } else if (type == "upscale_manual_viewer") {
                int sc = static_cast<int>(std::clamp<int64_t>(j["scale"].as_int(2), 2, 4));
                yomi::img::ImageBGRA base_img;
                {
                    std::lock_guard<std::mutex> lk(viewer_mu);
                    base_img = manual_viewer_img;
                }
                if (!base_img.pixels.empty()) {
                    std::thread([this, base_img, sc]() {
                        upscaler.load_from_dir(data_dir);
                        auto up_img = upscaler.upscale(base_img, sc);
                        std::string b64 = encode_bgra_to_bmp_base64(up_img);
                        if (!b64.empty()) {
                            {
                                std::lock_guard<std::mutex> lk(viewer_mu);
                                manual_viewer_upscaled_img = up_img;
                            }
                            post_to_viewer_threadsafe("{\"type\":\"upscaled_manual_image\",\"dataUrl\":\"data:image/bmp;base64," + b64 + "\"}");
                        } else {
                            post_to_viewer_threadsafe("{\"type\":\"upscaled_manual_image\",\"dataUrl\":\"\"}");
                        }
                    }).detach();
                }
            }
        } catch (...) {}
    }

    void trigger_manual_box_scan(const ManualBoxState& box) {
        if (box.width < 12.0f || box.height < 12.0f) return;
        if (ocr_paused.load() || ocr_busy.exchange(true)) return;

        DesktopPrefs p;
        {
            std::lock_guard<std::mutex> lk(prefs_mu);
            p = prefs;
        }
        std::thread([this, box, p]() {
            // Compute axis-aligned bounding box covering the rotated selection box
            float diag = std::hypot(box.width, box.height);
            int half = static_cast<int>(std::ceil(diag * 0.5f)) + 8;
            int cap_l = static_cast<int>(std::floor(box.cx)) - half;
            int cap_t = static_cast<int>(std::floor(box.cy)) - half;
            auto cap = yomi::cap::capture_screen_rect(cap_l, cap_t, half * 2, half * 2);

            float local_cx = box.cx - static_cast<float>(cap.left);
            float local_cy = box.cy - static_cast<float>(cap.top);
            auto upright = yomi::img::extract_rotated_rect_upright(
                cap.image, local_cx, local_cy, box.width, box.height, box.angle_deg, 1.5f);
            if (upright.width <= 4 || upright.height <= 4) upright = cap.image;

            std::string recognized;
            std::string engine_label = "Hybrid Manual";
            auto engine = get_hybrid_ocr();
            if (engine) {
                auto hr = engine->recognize_manual_crop(upright, p.ocr_engine, p.block_english);
                if (hr.ok && !hr.full_text.empty()) {
                    recognized = std::move(hr.full_text);
                    engine_label = std::move(hr.engine_label);
                }
            }

            if (!recognized.empty() && (!p.block_english || yomi::ja::is_string_partially_japanese(recognized))) {
                auto* payload = new OcrHitPayload();
                payload->full_line = recognized;
                payload->forward_slice = recognized;
                payload->engine_label = engine_label;
                payload->char_offset = 0;
                payload->roi_left = static_cast<int>(box.cx - box.width * 0.5f);
                payload->roi_top = static_cast<int>(box.cy - box.height * 0.5f);
                payload->cursor_x = static_cast<int>(box.cx);
                payload->cursor_y = static_cast<int>(box.cy + box.height * 0.5f);
                payload->initial_highlight = {0.0, 0.0, static_cast<double>(box.width), static_cast<double>(box.height)};
                PostMessageW(main_hwnd, WM_APP_SHOW_OCR_HIT, 0, reinterpret_cast<LPARAM>(payload));
            }
            ocr_busy.store(false);
        }).detach();
    }

    void handle_shell_message(const std::string& json_str) {
        try {
            auto j = yomi::json::parse(json_str);
            std::string type = j["type"].as_string_or("");
            if (type == "shell_ready") {
                push_native_status();
                scan_fonts_and_push();
            } else if (type == "list_fonts") {
                scan_fonts_and_push();
            } else if (type == "save_font_prefs") {
                {
                    std::lock_guard<std::mutex> lk(prefs_mu);
                    prefs.font_family = j["fontFamily"].as_string_or("");
                    prefs.apply_font_all = j["applyFontAll"].as_bool();
                    save_prefs_locked();
                }
                scan_fonts_and_push();
            } else if (type == "update_prefs") {
                std::lock_guard<std::mutex> lk(prefs_mu);
                if (j.contains("ocrEngine")) prefs.ocr_engine = j["ocrEngine"].as_string_or("");
                if (j.contains("scanHotkey")) prefs.scan_hotkey = j["scanHotkey"].as_string_or("");
                if (j.contains("manualHotkey")) prefs.manual_hotkey = j["manualHotkey"].as_string_or("");
                if (j.contains("closeToTray")) prefs.close_to_tray = j["closeToTray"].as_bool();
                if (j.contains("blockEnglish")) prefs.block_english = j["blockEnglish"].as_bool();
                if (j.contains("contextOkurigana")) prefs.context_okurigana = j["contextOkurigana"].as_bool();
                if (j.contains("rememberPopupPos")) prefs.remember_popup_pos = j["rememberPopupPos"].as_bool();
                if (j.contains("multilineHotkey")) prefs.multiline_hotkey = j["multilineHotkey"].as_string_or("Space");
                if (j.contains("scanRomaji")) prefs.scan_romaji = j["scanRomaji"].as_bool();
                if (j.contains("nativeTextFirst")) prefs.native_text_first = j["nativeTextFirst"].as_bool();
                if (j.contains("mediaSubBridge")) prefs.media_sub_bridge = j["mediaSubBridge"].as_bool();
                if (j.contains("windowCaptureFirst")) prefs.window_capture_first = j["windowCaptureFirst"].as_bool();
                if (j.contains("computeMode")) {
                    prefs.compute_mode = j["computeMode"].as_string_or("auto");
                    yomi::ocr::OrtSharedRuntime::instance().set_compute_mode(yomi::ocr::parse_compute_mode(prefs.compute_mode));
                }
                if (j.contains("setupCompleted")) prefs.setup_completed = j["setupCompleted"].as_bool();
                save_prefs_locked();
                YOMI_INFO("PREFS", "Updated desktop prefs: engine=" + prefs.ocr_engine +
                                   " hotkey=" + prefs.scan_hotkey + " compute=" + prefs.compute_mode +
                                   " nativeText=" + (prefs.native_text_first ? "1" : "0"));
            } else if (type == "check_anki_connect") {
                check_anki_connect_async();
            } else if (type == "complete_setup_wizard") {
                {
                    std::lock_guard<std::mutex> lk(prefs_mu);
                    prefs.setup_completed = true;
                    if (j.contains("scanHotkey") && !j["scanHotkey"].as_string_or("").empty()) {
                        prefs.scan_hotkey = j["scanHotkey"].as_string_or("Shift");
                    }
                    if (j.contains("computeMode") && !j["computeMode"].as_string_or("").empty()) {
                        prefs.compute_mode = j["computeMode"].as_string_or("auto");
                        yomi::ocr::OrtSharedRuntime::instance().set_compute_mode(yomi::ocr::parse_compute_mode(prefs.compute_mode));
                    }
                    save_prefs_locked();
                }
                push_native_status();
            } else if (type == "play_offline_tts") {
                std::string reading = j["reading"].as_string_or("");
                std::string text = j["text"].as_string_or("");
                play_audio_smart(text, reading, false);
            } else if (type == "sync_yomitan_options") {
                std::string th = "light";
                {
                    std::lock_guard<std::mutex> lk(prefs_mu);
                    if (j.contains("scanLength")) prefs.scan_length = static_cast<int>(std::clamp<int64_t>(j["scanLength"].as_int(10), 1, 64));
                    if (j.contains("popupWidth")) prefs.popup_width = static_cast<int>(std::clamp<int64_t>(j["popupWidth"].as_int(520), 320, 960));
                    if (j.contains("popupHeight")) prefs.popup_height = static_cast<int>(std::clamp<int64_t>(j["popupHeight"].as_int(380), 220, 760));
                    if (j.contains("scanHotkey") && !j["scanHotkey"].as_string_or("").empty()) prefs.scan_hotkey = j["scanHotkey"].as_string_or("Shift");
                    if (j.contains("theme")) prefs.theme = j["theme"].as_string_or("light");
                    th = prefs.theme;
                }
                popup_wv.post_json(std::string("{\"type\":\"theme_changed\",\"theme\":\"") + json_escape(th) + "\"}");
                YOMI_INFO("YOMITAN_SYNC", "Synced options from Yomitan Settings (theme=" + th + ")");
            } else if (type == "show_main_window") {
                if (main_hwnd) {
                    ShowWindow(main_hwnd, SW_SHOW);
                    ShowWindow(main_hwnd, SW_RESTORE);
                    SetForegroundWindow(main_hwnd);
                }
            } else if (type == "test_popup") {
                std::string line = j["fullLine"].as_string_or("");
                size_t off = static_cast<size_t>(j["charOffset"].as_int(0));
                auto cps = yomi::utf8::decode(line);
                std::string q;
                for (size_t k = std::min(off, cps.size()); k < std::min(cps.size(), off + 10); ++k) {
                    q.append(yomi::utf8::encode_one(cps[k]));
                }
                if (q.empty()) q = "寒い";
                POINT pt{};
                GetCursorPos(&pt);
                RECT trc{pt.x - 16, pt.y - 16, pt.x + 16, pt.y + 16};
                show_popup_near(pt.x, pt.y, trc, q, line, off, "Yomitan Test");
            } else if (type == "install_meiki_pack") {
                if (meiki_installing.exchange(true)) return;
                std::thread([this]() {
                    std::string err;
                    bool ok = yomi::ocr::NeuralMeikiOcr::download_neural_pack(
                        data_dir,
                        [this](double prog, const std::string& msg) {
                            std::ostringstream os;
                            os << "{\"type\":\"meiki_progress\",\"progress\":" << prog
                               << ",\"message\":\"" << json_escape(msg) << "\",\"done\":false}";
                            post_to_shell_threadsafe(os.str());
                        },
                        err);
                    if (ok) {
                        auto fresh = std::make_shared<yomi::ocr::HybridOcrEngine>(data_dir);
                        std::lock_guard<std::mutex> hlk(hybrid_mu);
                        hybrid_ocr = std::move(fresh);
                    }
                    std::ostringstream os;
                    os << "{\"type\":\"meiki_progress\",\"progress\":" << (ok ? 1.0 : 0.0)
                       << ",\"message\":\"" << json_escape(ok ? "MeikiOCR Pack Installed & Loaded!" : err)
                       << "\",\"done\":true,\"ok\":" << (ok ? "true" : "false")
                       << ",\"error\":\"" << json_escape(err) << "\"}";
                    post_to_shell_threadsafe(os.str());
                    meiki_installing.store(false);
                }).detach();
            } else if (type == "word_span_resolved") {
                uint64_t req_id = static_cast<uint64_t>(j["requestId"].as_int(0));
                bool has_dict = j["hasDictMatch"].as_bool();
                int64_t raw_len = j["matchedLength"].as_int(0);
                std::string matched_text = j["matchedText"].as_string_or("");
                OcrHitPayload roma_hit;
                bool open_romaji_popup = false;
                {
                    std::lock_guard<std::mutex> lk(hit_mu);
                    if (req_id == last_req_id && last_hit.is_romaji_candidate) {
                        if (has_dict && raw_len >= 1 && !matched_text.empty()) {
                            roma_hit = last_hit;
                            open_romaji_popup = true;
                        }
                        last_hit.is_romaji_candidate = false;
                    }
                }
                if (open_romaji_popup) {
                    int bx = roma_hit.roi_left + static_cast<int>(std::floor(roma_hit.initial_highlight.x));
                    int by = roma_hit.roi_top + static_cast<int>(std::floor(roma_hit.initial_highlight.y));
                    int bw = std::max(16, static_cast<int>(std::ceil(roma_hit.initial_highlight.width)));
                    int bh = std::max(16, static_cast<int>(std::ceil(roma_hit.initial_highlight.height)));
                    RECT hl_rect{bx, by, bx + bw, by + bh};
                    std::string display_full = roma_hit.romaji_raw + " → " + matched_text;
                    show_popup_near(roma_hit.cursor_x, roma_hit.cursor_y, hl_rect,
                                    matched_text, display_full, 0, roma_hit.engine_label);
                }
            }
        } catch (const std::exception& e) {
            YOMI_ERR("BRIDGE", std::string("Shell message parse error: ") + e.what());
        }
    }

    void handle_popup_message(const std::string& json_str) {
        try {
            auto j = yomi::json::parse(json_str);
            std::string type = j["type"].as_string_or("");
            if (type == "start_window_drag" && popup_hwnd) {
                ReleaseCapture();
                SendMessageW(popup_hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            } else if (type == "start_window_resize" && popup_hwnd) {
                std::string dir = j["dir"].as_string_or("se");
                WPARAM ht = HTBOTTOMRIGHT;
                if (dir == "nw") ht = HTTOPLEFT;
                else if (dir == "ne") ht = HTTOPRIGHT;
                else if (dir == "sw") ht = HTBOTTOMLEFT;
                else if (dir == "se") ht = HTBOTTOMRIGHT;
                else if (dir == "n") ht = HTTOP;
                else if (dir == "s") ht = HTBOTTOM;
                else if (dir == "w") ht = HTLEFT;
                else if (dir == "e") ht = HTRIGHT;
                ReleaseCapture();
                SendMessageW(popup_hwnd, WM_NCLBUTTONDOWN, ht, 0);
            } else if (type == "hide_popup") {
                hide_popup();
            } else if (type == "play_offline_tts") {
                std::string reading = j["reading"].as_string_or("");
                std::string text = j["text"].as_string_or("");
                play_audio_smart(text, reading, true);
            } else if (type == "translate_text") {
                std::string text = j["text"].as_string_or("");
                translate_text_async(text);
            } else if (type == "show_main_window" && main_hwnd) {
                ShowWindow(main_hwnd, SW_SHOW);
                ShowWindow(main_hwnd, SW_RESTORE);
                SetForegroundWindow(main_hwnd);
            }
        } catch (...) {}
    }
};

AppState* g_app = nullptr;

LRESULT CALLBACK LowLevelMouseProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && g_app) {
        const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
        if (wp == WM_MOUSEWHEEL) {
            // If manual selection box is active, Mouse Wheel rotates the selection box smoothly!
            if (g_app->overlay.is_manual_interactive()) { return CallNextHookEx(nullptr, code, wp, lp); } if (false) {
                short delta = static_cast<short>(HIWORD(ms->mouseData));
                auto* box = new ManualBoxState();
                {
                    std::lock_guard<std::mutex> lk(g_app->manual_mu);
                    g_app->manual_angle_deg += (delta > 0) ? 5.0f : -5.0f;
                    if (g_app->manual_angle_deg > 90.0f) g_app->manual_angle_deg -= 180.0f;
                    if (g_app->manual_angle_deg < -90.0f) g_app->manual_angle_deg += 180.0f;
                    box->cx = 0.5f * static_cast<float>(g_app->manual_start.x + g_app->manual_curr.x);
                    box->cy = 0.5f * static_cast<float>(g_app->manual_start.y + g_app->manual_curr.y);
                    box->width = static_cast<float>(std::abs(g_app->manual_curr.x - g_app->manual_start.x));
                    box->height = static_cast<float>(std::abs(g_app->manual_curr.y - g_app->manual_start.y));
                    box->angle_deg = g_app->manual_angle_deg;
                }
                PostMessageW(g_app->main_hwnd, WM_APP_MANUAL_BOX, 0, reinterpret_cast<LPARAM>(box));
                return 1; // Consume wheel so underlying page does not scroll while rotating selection box
            }
            // Otherwise if scrolling outside the popup, immediately clear the red highlight box so it NEVER drifts!
            if (g_app->popup_visible.load() && g_app->popup_hwnd) {
                RECT rc{};
                GetWindowRect(g_app->popup_hwnd, &rc);
                if (!PtInRect(&rc, ms->pt)) {
                    PostMessageW(g_app->main_hwnd, WM_APP_HIDE_OVERLAY, 0, 0);
                }
            } else {
                PostMessageW(g_app->main_hwnd, WM_APP_HIDE_OVERLAY, 0, 0);
            }
        } else if ((wp == WM_XBUTTONDOWN || wp == WM_XBUTTONUP || wp == WM_MBUTTONDOWN || wp == WM_MBUTTONUP) &&
                   !g_app->overlay.is_manual_interactive()) {
            std::string scan_hk;
            {
                std::lock_guard<std::mutex> lk(g_app->prefs_mu);
                scan_hk = g_app->prefs.scan_hotkey;
            }
            bool match_down = false;
            bool match_up = false;
            if (scan_hk == "XButton1") {
                WORD xb = HIWORD(ms->mouseData);
                if (wp == WM_XBUTTONDOWN && xb == XBUTTON1) match_down = true;
                if (wp == WM_XBUTTONUP && xb == XBUTTON1) match_up = true;
            } else if (scan_hk == "XButton2") {
                WORD xb = HIWORD(ms->mouseData);
                if (wp == WM_XBUTTONDOWN && xb == XBUTTON2) match_down = true;
                if (wp == WM_XBUTTONUP && xb == XBUTTON2) match_up = true;
            } else if (scan_hk == "MButton") {
                if (wp == WM_MBUTTONDOWN) match_down = true;
                if (wp == WM_MBUTTONUP) match_up = true;
            }
            if (match_down) {
                if (!g_app->scan_key_down.exchange(true)) {
                    if (!g_app->try_accumulate_hover_1by1(ms->pt.x, ms->pt.y)) {
                        g_app->last_scan_pt = ms->pt;
                        g_app->last_scan_time = std::chrono::steady_clock::now();
                        g_app->trigger_under_cursor_scan(ms->pt.x, ms->pt.y);
                    }
                }
                return 1; // Swallow browser Back/Forward/Middle click while scanning!
            }
            if (match_up) {
                g_app->scan_key_down.store(false);
                g_app->reset_hover_selection();
                return 1; // Swallow release so underlying app never navigates away!
            }
        } else if ((wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN) && !g_app->overlay.is_manual_interactive()) {
            if (g_app->popup_visible.load() && g_app->popup_hwnd) {
                RECT rc{};
                GetWindowRect(g_app->popup_hwnd, &rc);
                bool in_popup = PtInRect(&rc, ms->pt) != FALSE;
                bool in_viewer = false;
                if (g_app->viewer_hwnd && IsWindowVisible(g_app->viewer_hwnd)) {
                    RECT vrc{};
                    GetWindowRect(g_app->viewer_hwnd, &vrc);
                    in_viewer = PtInRect(&vrc, ms->pt) != FALSE;
                }
                if (!in_popup && !in_viewer) {
                    PostMessageW(g_app->main_hwnd, WM_APP_HIDE_POPUP, 0, 0);
                }
            }
        } else if (wp == WM_MOUSEMOVE) {
            std::string scan_hk, manual_hk;
            {
                std::lock_guard<std::mutex> lk(g_app->prefs_mu);
                scan_hk = g_app->prefs.scan_hotkey;
                manual_hk = g_app->prefs.manual_hotkey;
            }
            bool scan_down = is_hotkey_vk_down(scan_hk);
            bool manual_down = scan_down && is_hotkey_vk_down(manual_hk);

            if (g_app->overlay.is_manual_interactive()) {
                // Interactive manual box handles its own mouse drag/resize/rotate/tick-scan cleanly!
            } else if (manual_down) {
                if (!g_app->manual_active.exchange(true)) {
                    auto* box = new ManualBoxState();
                    box->cx = static_cast<float>(ms->pt.x);
                    box->cy = static_cast<float>(ms->pt.y);
                    box->width = 240.0f;
                    box->height = 140.0f;
                    box->angle_deg = 0.0f;
                    PostMessageW(g_app->main_hwnd, WM_APP_MANUAL_BOX, 0, reinterpret_cast<LPARAM>(box));
                }
            } else {
                if (scan_down) {
                    // Instant (<1ms) 1-by-1 accumulation inside the cached line while hotkey is held!
                    if (!g_app->try_accumulate_hover_1by1(ms->pt.x, ms->pt.y)) {
                        auto now = std::chrono::steady_clock::now();
                        int dx = ms->pt.x - g_app->last_scan_pt.x;
                        int dy = ms->pt.y - g_app->last_scan_pt.y;
                        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_app->last_scan_time).count();
                        if ((dx * dx + dy * dy >= 100) && elapsed >= 160) {
                            g_app->last_scan_pt = ms->pt;
                            g_app->last_scan_time = now;
                            g_app->trigger_under_cursor_scan(ms->pt.x, ms->pt.y);
                        }
                    }
                } else {
                    g_app->reset_hover_selection();
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

LRESULT CALLBACK LowLevelKeyboardProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && g_app && (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) && !g_app->overlay.is_manual_interactive()) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        std::string scan_hk, manual_hk;
        {
            std::lock_guard<std::mutex> lk(g_app->prefs_mu);
            scan_hk = g_app->prefs.scan_hotkey;
            manual_hk = g_app->prefs.manual_hotkey;
        }
        bool combo_pressed = (is_hotkey_vk_down(scan_hk) && vk_matches_hotkey(kb->vkCode, manual_hk))
                          || (is_hotkey_vk_down(manual_hk) && vk_matches_hotkey(kb->vkCode, scan_hk))
                          || (is_hotkey_vk_down(scan_hk) && is_hotkey_vk_down(manual_hk));
        if (combo_pressed && !g_app->manual_active.exchange(true)) {
            POINT pt{};
            GetCursorPos(&pt);
            auto* box = new ManualBoxState();
            box->cx = static_cast<float>(pt.x);
            box->cy = static_cast<float>(pt.y);
            box->width = 240.0f;
            box->height = 140.0f;
            box->angle_deg = 0.0f;
            PostMessageW(g_app->main_hwnd, WM_APP_MANUAL_BOX, 0, reinterpret_cast<LPARAM>(box));
            return 1;
        }
    }
    if (false && code == HC_ACTION && g_app) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        if ((wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) && (kb->vkCode == 'Q' || kb->vkCode == 'E')) {
            auto* box = new ManualBoxState();
            {
                std::lock_guard<std::mutex> lk(g_app->manual_mu);
                g_app->manual_angle_deg += (kb->vkCode == 'E') ? 5.0f : -5.0f;
                if (g_app->manual_angle_deg > 90.0f) g_app->manual_angle_deg -= 180.0f;
                if (g_app->manual_angle_deg < -90.0f) g_app->manual_angle_deg += 180.0f;
                box->cx = 0.5f * static_cast<float>(g_app->manual_start.x + g_app->manual_curr.x);
                box->cy = 0.5f * static_cast<float>(g_app->manual_start.y + g_app->manual_curr.y);
                box->width = static_cast<float>(std::abs(g_app->manual_curr.x - g_app->manual_start.x));
                box->height = static_cast<float>(std::abs(g_app->manual_curr.y - g_app->manual_start.y));
                box->angle_deg = g_app->manual_angle_deg;
            }
            PostMessageW(g_app->main_hwnd, WM_APP_MANUAL_BOX, 0, reinterpret_cast<LPARAM>(box));
            return 1;
        }
        if (wp == WM_KEYUP || wp == WM_SYSKEYUP) {
            std::string scan_hk, manual_hk;
            {
                std::lock_guard<std::mutex> lk(g_app->prefs_mu);
                scan_hk = g_app->prefs.scan_hotkey;
                manual_hk = g_app->prefs.manual_hotkey;
            }
            if (!is_hotkey_vk_down(scan_hk) || !is_hotkey_vk_down(manual_hk)) {
                if (g_app->manual_active.exchange(false)) {
                    auto* box = new ManualBoxState();
                    {
                        std::lock_guard<std::mutex> lk(g_app->manual_mu);
                        box->cx = 0.5f * static_cast<float>(g_app->manual_start.x + g_app->manual_curr.x);
                        box->cy = 0.5f * static_cast<float>(g_app->manual_start.y + g_app->manual_curr.y);
                        box->width = static_cast<float>(std::abs(g_app->manual_curr.x - g_app->manual_start.x));
                        box->height = static_cast<float>(std::abs(g_app->manual_curr.y - g_app->manual_start.y));
                        box->angle_deg = g_app->manual_angle_deg;
                    }
                    PostMessageW(g_app->main_hwnd, WM_APP_MANUAL_COMMIT, 0, reinterpret_cast<LPARAM>(box));
                }
            }
        }
    }
    if (code == HC_ACTION && g_app && (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) && !g_app->overlay.is_manual_interactive()) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        std::string ml_hk;
        {
            std::lock_guard<std::mutex> lk(g_app->prefs_mu);
            ml_hk = g_app->prefs.multiline_hotkey;
        }
        if (vk_matches_hotkey(kb->vkCode, ml_hk) && g_app->popup_visible.load()) {
            PostMessageW(g_app->main_hwnd, WM_APP_MEMORIZE_LINE, 0, 0);
            return 1;
        }
    }
    // Instantaneous scan on scan-hotkey press (0 ms wait, 0 px mouse movement required!)
    if (code == HC_ACTION && g_app && (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) && !g_app->overlay.is_manual_interactive()) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        std::string scan_hk, manual_hk;
        {
            std::lock_guard<std::mutex> lk(g_app->prefs_mu);
            scan_hk = g_app->prefs.scan_hotkey;
            manual_hk = g_app->prefs.manual_hotkey;
        }
        if (vk_matches_hotkey(kb->vkCode, scan_hk) && !is_hotkey_vk_down(manual_hk)) {
            if (!g_app->scan_key_down.exchange(true)) {
                POINT pt{};
                if (GetCursorPos(&pt)) {
                    if (!g_app->try_accumulate_hover_1by1(pt.x, pt.y)) {
                        g_app->last_scan_pt = pt;
                        g_app->last_scan_time = std::chrono::steady_clock::now();
                        g_app->trigger_under_cursor_scan(pt.x, pt.y);
                    }
                }
            }
        }
    }
    if (code == HC_ACTION && g_app && (wp == WM_KEYUP || wp == WM_SYSKEYUP)) {
        std::string scan_hk;
        {
            std::lock_guard<std::mutex> lk(g_app->prefs_mu);
            scan_hk = g_app->prefs.scan_hotkey;
        }
        if (!is_hotkey_vk_down(scan_hk)) {
            g_app->scan_key_down.store(false);
            g_app->reset_hover_selection();
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SIZE:
            if (g_app) g_app->main_wv.resize_to_parent();
            return 0;

        case WM_CLOSE:
            if (g_app && !g_app->exiting) {
                bool close_to_tray = true;
                {
                    std::lock_guard<std::mutex> lk(g_app->prefs_mu);
                    close_to_tray = g_app->prefs.close_to_tray;
                }
                if (close_to_tray) {
                    ShowWindow(hwnd, SW_HIDE);
                    return 0;
                }
            }
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            if (g_app && g_app->tray_added) {
                Shell_NotifyIconW(NIM_DELETE, &g_app->nid);
                g_app->tray_added = false;
            }
            PostQuitMessage(0);
            return 0;

        case WM_APP_TRAY:
            if (lp == WM_LBUTTONDBLCLK || lp == WM_LBUTTONUP) {
                ShowWindow(hwnd, SW_SHOW);
                ShowWindow(hwnd, SW_RESTORE);
                SetForegroundWindow(hwnd);
            } else if (lp == WM_RBUTTONUP && g_app) {
                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING, ID_TRAY_SHOW, L"Show YomiTanDesktop");
                AppendMenuW(menu, MF_STRING | (g_app->ocr_paused.load() ? MF_CHECKED : 0), ID_TRAY_PAUSE, L"Pause Global OCR");
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Exit");
                POINT pt{};
                GetCursorPos(&pt);
                SetForegroundWindow(hwnd);
                UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(menu);
                if (cmd == ID_TRAY_SHOW) {
                    ShowWindow(hwnd, SW_SHOW);
                    ShowWindow(hwnd, SW_RESTORE);
                    SetForegroundWindow(hwnd);
                } else if (cmd == ID_TRAY_PAUSE) {
                    g_app->ocr_paused.store(!g_app->ocr_paused.load());
                } else if (cmd == ID_TRAY_EXIT) {
                    g_app->exiting = true;
                    DestroyWindow(hwnd);
                }
            }
            return 0;

        case WM_APP_POST_SHELL: {
            auto* s = reinterpret_cast<std::string*>(lp);
            if (s) {
                if (g_app) g_app->main_wv.post_json(*s);
                delete s;
            }
            return 0;
        }

        case WM_APP_POST_POPUP: {
            auto* s = reinterpret_cast<std::string*>(lp);
            if (s) {
                if (g_app) g_app->popup_wv.post_json(*s);
                delete s;
            }
            return 0;
        }

        case WM_APP_POST_VIEWER: {
            auto* s = reinterpret_cast<std::string*>(lp);
            if (s) {
                if (g_app) g_app->viewer_wv.post_json(*s);
                delete s;
            }
            return 0;
        }

        case WM_APP_MEMORIZE_LINE:
            if (g_app) g_app->memorize_active_line();
            return 0;

        case WM_APP_SHOW_OCR_HIT: {
            auto* hit = reinterpret_cast<OcrHitPayload*>(lp);
            if (hit && g_app) {
                if (hit->is_romaji_candidate) {
                    uint64_t rid = 0;
                    {
                        std::lock_guard<std::mutex> lk(g_app->hit_mu);
                        rid = ++g_app->last_req_id;
                        hit->request_id = rid;
                        g_app->last_hit = *hit;
                    }
                    std::ostringstream os;
                    os << "{\"type\":\"resolve_word_span\",\"requestId\":" << rid
                       << ",\"fullLine\":\"" << json_escape(hit->full_line) << "\""
                       << ",\"charOffset\":0,\"requireFullMatch\":true"
                       << ",\"katakanaFallback\":\"" << json_escape(hit->romaji_katakana) << "\"}";
                    g_app->main_wv.post_json(os.str());
                    delete hit;
                    return 0;
                }
                std::string effective_query = hit->forward_slice;
                std::string effective_full = hit->full_line;
                size_t effective_offset = hit->char_offset;
                yomi::img::GlyphOutlineBitmap effective_outline = hit->outline;
                int bx = hit->roi_left + static_cast<int>(std::round(hit->initial_highlight.x));
                int by = hit->roi_top + static_cast<int>(std::round(hit->initial_highlight.y));
                int bw = static_cast<int>(std::round(hit->initial_highlight.width));
                int bh = static_cast<int>(std::round(hit->initial_highlight.height));

                if (wp == 0 && !hit->char_boxes.empty()) {
                    // Cache screen-space pixel-exact character boxes for instant (<1ms) 1-by-1 accumulation!
                    // Point 3: If scan hotkey is STILL held and we already had an active selection on a previous line/column,
                    // carry over the prior text & glyph outline so the selection expands continuously without limit!
                    std::string scan_hk;
                    {
                        std::lock_guard<std::mutex> plk(g_app->prefs_mu);
                        scan_hk = g_app->prefs.scan_hotkey;
                    }
                    bool still_held = is_hotkey_vk_down(scan_hk);

                    std::lock_guard<std::mutex> hlk(g_app->hover_mu);
                    if (still_held && g_app->hover_sel.active && !g_app->hover_sel.chars.empty()) {
                        std::vector<yomi::ocr::GlyphSpanBox> prev_sel_boxes;
                        std::string prev_chunk;
                        for (size_t i = 0; i < g_app->hover_sel.chars.size(); ++i) {
                            if (i < g_app->hover_sel.selected_flags.size() && g_app->hover_sel.selected_flags[i]) {
                                prev_chunk.append(g_app->hover_sel.chars[i]);
                                if (i < g_app->hover_sel.screen_boxes.size()) {
                                    g_app->hover_sel.prior_boxes.push_back(g_app->hover_sel.screen_boxes[i]);
                                    prev_sel_boxes.push_back(g_app->hover_sel.screen_boxes[i]);
                                }
                            }
                        }
                        g_app->hover_sel.prior_text = append_dedup_utf8(g_app->hover_sel.prior_text, prev_chunk);
                        if (g_app->hover_sel.roi_image && !prev_sel_boxes.empty()) {
                            auto prev_out = yomi::img::extract_glyph_outline_mask(
                                *g_app->hover_sel.roi_image, g_app->hover_sel.roi_left, g_app->hover_sel.roi_top, prev_sel_boxes, 1);
                            g_app->hover_sel.prior_outline = merge_glyph_outlines(g_app->hover_sel.prior_outline, prev_out);
                        }
                    } else {
                        g_app->hover_sel.prior_text.clear();
                        g_app->hover_sel.prior_boxes.clear();
                        g_app->hover_sel.prior_outline = {};
                    }

                    g_app->hover_sel.active = true;
                    g_app->hover_sel.full_line = hit->full_line;
                    g_app->hover_sel.engine_label = hit->engine_label;
                    g_app->hover_sel.roi_image = hit->roi_image;
                    g_app->hover_sel.roi_left = hit->roi_left;
                    g_app->hover_sel.roi_top = hit->roi_top;
                    g_app->hover_sel.chars.clear();
                    for (char32_t cp : yomi::utf8::decode(hit->full_line)) {
                        g_app->hover_sel.chars.push_back(yomi::utf8::encode_one(cp));
                    }
                    g_app->hover_sel.screen_boxes.clear();
                    for (const auto& cb : hit->char_boxes) {
                        g_app->hover_sel.screen_boxes.push_back({
                            hit->roi_left + cb.x,
                            hit->roi_top + cb.y,
                            cb.width,
                            cb.height
                        });
                    }
                    double lmin_x = 1e9, lmin_y = 1e9, lmax_x = -1e9, lmax_y = -1e9;
                    for (const auto& sb : g_app->hover_sel.screen_boxes) {
                        lmin_x = std::min(lmin_x, sb.x);
                        lmin_y = std::min(lmin_y, sb.y);
                        lmax_x = std::max(lmax_x, sb.x + sb.width);
                        lmax_y = std::max(lmax_y, sb.y + sb.height);
                    }
                    g_app->hover_sel.line_min_x = lmin_x;
                    g_app->hover_sel.line_min_y = lmin_y;
                    g_app->hover_sel.line_max_x = lmax_x;
                    g_app->hover_sel.line_max_y = lmax_y;
                    g_app->hover_sel.sel_start = hit->char_offset;
                    g_app->hover_sel.sel_end = hit->char_offset;
                    g_app->hover_sel.selected_flags.assign(g_app->hover_sel.chars.size(), false);
                    if (hit->char_offset < g_app->hover_sel.selected_flags.size()) {
                        g_app->hover_sel.selected_flags[hit->char_offset] = true;
                    }
                    g_app->hover_sel.last_hovered_idx = hit->char_offset;

                    // Snapshot current active line (independent of memorized_text) so Memorize hotkey works even after scan key release!
                    g_app->last_traced_text = append_dedup_utf8(g_app->hover_sel.prior_text, hit->forward_slice);
                    g_app->last_traced_boxes = g_app->hover_sel.prior_boxes;
                    if (hit->char_offset < g_app->hover_sel.screen_boxes.size()) {
                        g_app->last_traced_boxes.push_back(g_app->hover_sel.screen_boxes[hit->char_offset]);
                    }
                    g_app->last_traced_outline = merge_glyph_outlines(g_app->hover_sel.prior_outline, hit->outline);
                    g_app->last_traced_engine = hit->engine_label;
                    g_app->last_traced_memorized = false;

                    std::string total_prefix = g_app->memorized_text + g_app->hover_sel.prior_text;
                    if (!total_prefix.empty()) {
                        effective_query = g_app->memorized_text + g_app->last_traced_text;
                        effective_full = g_app->memorized_text + append_dedup_utf8(g_app->hover_sel.prior_text, hit->full_line);
                        effective_offset = 0;
                        effective_outline = merge_glyph_outlines(g_app->memorized_outline, g_app->last_traced_outline);
                        if (effective_outline.width > 0 && effective_outline.height > 0) {
                            bx = effective_outline.screen_left;
                            by = effective_outline.screen_top;
                            bw = effective_outline.width;
                            bh = effective_outline.height;
                        }
                    }
                    YOMI_TRACE("HOVER_1BY1", "Locked line \"" + hit->full_line + "\" (" + std::to_string(g_app->hover_sel.screen_boxes.size()) + " chars), active=\"" + effective_query + "\"");
                }

                // Exact stroke-hugging red outline around each recognized character!
                if (!effective_outline.mask.empty() && effective_outline.width > 0 && effective_outline.height > 0) {
                    g_app->overlay.show_glyph_outline(
                        effective_outline.screen_left, effective_outline.screen_top,
                        effective_outline.width, effective_outline.height,
                        effective_outline.mask);
                    bx = effective_outline.screen_left;
                    by = effective_outline.screen_top;
                    bw = effective_outline.width;
                    bh = effective_outline.height;
                } else {
                    g_app->overlay.hide();
                }

                RECT hl_rect{bx, by, bx + bw, by + bh};
                g_app->show_popup_near(
                    hit->cursor_x, hit->cursor_y, hl_rect,
                    effective_query, effective_full, effective_offset, hit->engine_label);
            }
            delete hit;
            return 0;
        }

        case WM_APP_HIDE_OVERLAY:
            if (g_app) g_app->overlay.hide();
            return 0;

        case WM_APP_HIDE_POPUP:
            if (g_app) g_app->hide_popup();
            return 0;

        case WM_APP_MANUAL_BOX: {
            auto* box = reinterpret_cast<ManualBoxState*>(lp);
            if (box && g_app) {
                g_app->overlay.start_interactive_manual_box(
                    box->cx, box->cy, box->width, box->height,
                    [](float cx, float cy, float w, float h, float ang) {
                        if (!g_app) return;
                        g_app->manual_active.store(false);
                        auto* commit = new ManualBoxState{cx, cy, w, h, ang};
                        PostMessageW(g_app->main_hwnd, WM_APP_MANUAL_COMMIT, 0, reinterpret_cast<LPARAM>(commit));
                    },
                    []() {
                        if (g_app) g_app->manual_active.store(false);
                    });
            }
            delete box;
            return 0;
        }

        case WM_APP_MANUAL_COMMIT: {
            auto* box = reinterpret_cast<ManualBoxState*>(lp);
            if (box && g_app) {
                g_app->overlay.hide();
                Sleep(15); // Let DWM clear the manual box before clean capture!
                g_app->open_manual_viewer(*box);
            }
            delete box;
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK ViewerWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCCALCSIZE:
            if (wp == TRUE) return 0;
            break;
        case WM_SIZE:
            if (g_app) g_app->viewer_wv.resize_to_parent();
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE && g_app) {
                g_app->close_manual_viewer();
                return 0;
            }
            break;
        case WM_CLOSE:
            if (g_app) g_app->close_manual_viewer();
            else ShowWindow(hwnd, SW_HIDE);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK PopupWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCCALCSIZE:
            if (wp == TRUE) return 0; // Borderless yet smoothly resizable via WM_NCHITTEST + WS_THICKFRAME
            break;
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = 300;
            mmi->ptMinTrackSize.y = 220;
            return 0;
        }
        case WM_NCHITTEST: {
            RECT rc{};
            GetWindowRect(hwnd, &rc);
            int x = static_cast<int>(static_cast<short>(LOWORD(lp)));
            int y = static_cast<int>(static_cast<short>(HIWORD(lp)));
            constexpr int kEdge = 8;
            constexpr int kCorner = 16;
            bool left = (x >= rc.left && x < rc.left + kEdge);
            bool right = (x <= rc.right && x > rc.right - kEdge);
            bool top = (y >= rc.top && y < rc.top + kEdge);
            bool bottom = (y <= rc.bottom && y > rc.bottom - kEdge);
            bool cleft = (x >= rc.left && x < rc.left + kCorner);
            bool cright = (x <= rc.right && x > rc.right - kCorner);
            bool ctop = (y >= rc.top && y < rc.top + kCorner);
            bool cbottom = (y <= rc.bottom && y > rc.bottom - kCorner);
            if (ctop && cleft) return HTTOPLEFT;
            if (ctop && cright) return HTTOPRIGHT;
            if (cbottom && cleft) return HTBOTTOMLEFT;
            if (cbottom && cright) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
            return HTCLIENT;
        }
        case WM_SIZE:
            if (g_app) {
                g_app->popup_wv.resize_to_parent();
                int nw = static_cast<int>(LOWORD(lp));
                int nh = static_cast<int>(HIWORD(lp));
                if (nw >= 300 && nh >= 220) {
                    std::lock_guard<std::mutex> lk(g_app->prefs_mu);
                    g_app->prefs.popup_width = nw;
                    g_app->prefs.popup_height = nh;
                }
            }
            return 0;
        case WM_EXITSIZEMOVE:
            if (g_app) {
                RECT rc{};
                if (GetWindowRect(hwnd, &rc)) {
                    std::lock_guard<std::mutex> lk(g_app->prefs_mu);
                    g_app->prefs.popup_last_x = rc.left;
                    g_app->prefs.popup_last_y = rc.top;
                    g_app->prefs.has_popup_pos = true;
                    int nw = rc.right - rc.left;
                    int nh = rc.bottom - rc.top;
                    if (nw >= 300 && nh >= 220) {
                        g_app->prefs.popup_width = nw;
                        g_app->prefs.popup_height = nh;
                    }
                    g_app->save_prefs_locked();
                }
            }
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE; // Clicking popup buttons works without stealing focus aggressively
        case WM_CLOSE:
            if (g_app) g_app->hide_popup();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    HANDLE single_mutex = CreateMutexW(nullptr, TRUE, L"Local\\YomiTanDesktop_Main_v1");
    if (single_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(single_mutex);
        CoUninitialize();
        return 0;
    }

    AppState app;
    g_app = &app;
    app.hInst = hInst;
    app.exe_dir = get_exe_dir();
    app.data_dir = get_data_dir();
    app.yomitan_dir = app.exe_dir / L"yomitan";

    yomi::log::TraceLogger::instance().init(app.data_dir);
    SetUnhandledExceptionFilter(YomiUnhandledExceptionFilter);
    YOMI_INFO("APP", "YomiTanDesktop (C++23 + Embedded WebView2 + 100% Yomitan 26.11.10.0) starting...");

    // Initialize Tier 0/1/2 Engine & 6-Model Offline Hybrid Multi-Model Neural OCR Suite
    app.load_prefs();
    app.media_bridge.start_vlc_udp_listener(19634);
    {
        std::error_code ec;
        auto bundled = app.exe_dir / L"offline_models";
        auto target = app.data_dir / L"models";
        if (std::filesystem::exists(bundled / L"onnxruntime.dll", ec) && !std::filesystem::exists(target / L"onnxruntime.dll", ec)) {
            std::filesystem::create_directories(target, ec);
            std::filesystem::copy(bundled, target, std::filesystem::copy_options::recursive | std::filesystem::copy_options::skip_existing, ec);
        }
    }
    app.hybrid_ocr = std::make_shared<yomi::ocr::HybridOcrEngine>(app.data_dir);
    auto hst = yomi::ocr::HybridOcrEngine::inspect_all_models(app.data_dir);
    YOMI_INFO("HYBRID_OCR", "Offline model check: PP-OCRv6=" + std::string(hst.ppocr6_ready ? "READY" : "MISSING") + " NDLOCR-v2=" + std::string(hst.ndlocr2_ready ? "READY" : "MISSING") + " PP-OCRv4=" + std::string(hst.ppocr_ready ? "READY" : "MISSING") +
              " MeikiOCR=" + std::string(hst.meiki_ready ? "READY" : "MISSING") +
              " MangaOCR=" + std::string(hst.manga_ready ? "READY" : "MISSING") +
              " WinRT=READY (" + std::to_string(hst.total_bytes / (1024 * 1024)) + " MB)");

    // Load official Yomitan multi-resolution app icon (resource ID 101)
    HICON hIconBig = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    HICON hIconSmall = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    if (!hIconBig) hIconBig = LoadIconW(nullptr, IDI_APPLICATION);
    if (!hIconSmall) hIconSmall = hIconBig;

    // Register window classes
    WNDCLASSEXW main_wc{};
    main_wc.cbSize = sizeof(main_wc);
    main_wc.lpfnWndProc = MainWndProc;
    main_wc.hInstance = hInst;
    main_wc.hIcon = hIconBig;
    main_wc.hIconSm = hIconSmall;
    main_wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    main_wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    main_wc.lpszClassName = L"YomiTanDesktopMainClass";
    RegisterClassExW(&main_wc);

    WNDCLASSEXW pop_wc{};
    pop_wc.cbSize = sizeof(pop_wc);
    pop_wc.lpfnWndProc = PopupWndProc;
    pop_wc.hInstance = hInst;
    pop_wc.hIcon = hIconBig;
    pop_wc.hIconSm = hIconSmall;
    pop_wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pop_wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    pop_wc.lpszClassName = L"YomiTanDesktopPopupClass";
    RegisterClassExW(&pop_wc);

    app.main_hwnd = CreateWindowExW(
        0, L"YomiTanDesktopMainClass",
        L"YomiTanDesktop v2.0.0 — Tier 0/1/2 Hybrid Engine + 100% Yomitan",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1260, 800,
        nullptr, nullptr, hInst, nullptr);

    WNDCLASSEXW view_wc{};
    view_wc.cbSize = sizeof(view_wc);
    view_wc.lpfnWndProc = ViewerWndProc;
    view_wc.hInstance = hInst;
    view_wc.hIcon = hIconBig;
    view_wc.hIconSm = hIconSmall;
    view_wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    view_wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    view_wc.lpszClassName = L"YomiTanDesktopViewerClass";
    RegisterClassExW(&view_wc);

    app.popup_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"YomiTanDesktopPopupClass", L"Yomitan Popup",
        WS_POPUP | WS_THICKFRAME, 0, 0, 520, 380,
        nullptr, nullptr, hInst, nullptr);

    app.viewer_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"YomiTanDesktopViewerClass", L"Manual Scan Image",
        WS_POPUP | WS_THICKFRAME, 0, 0, 420, 300,
        nullptr, nullptr, hInst, nullptr);
    ShowWindow(app.viewer_hwnd, SW_HIDE);

    // Exclude popup from Windows 11 screen capture so OCR never reads our own popup!
    // Visible to ShareX & Windows Snipping Tool (OCR excludes popup via geometric RECT filter)
    ShowWindow(app.popup_hwnd, SW_HIDE);

    app.overlay.create(hInst);

    // System tray icon
    app.nid.cbSize = sizeof(app.nid);
    app.nid.hWnd = app.main_hwnd;
    app.nid.uID = 1;
    app.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    app.nid.uCallbackMessage = WM_APP_TRAY;
    app.nid.hIcon = hIconSmall;
    wcscpy_s(app.nid.szTip, L"YomiTanDesktop (100% Yomitan + C++23 OCR)");
    app.tray_added = Shell_NotifyIconW(NIM_ADD, &app.nid) != FALSE;

    ShowWindow(app.main_hwnd, nCmdShow);
    UpdateWindow(app.main_hwnd);

    // Pre-warm all 3 offline ONNX neural engines asynchronously in the background (0ms GUI block, 0ms first-hover stall!)
    if (auto eng = app.get_hybrid_ocr()) {
        std::thread([eng]() { eng->warmup_all(); }).detach();
    }

    // Read Chrome Extension API shim JS once
    std::string shim_js = read_file_utf8(app.yomitan_dir / L"desktop" / L"yomitan-desktop-shim.js");

    // Create shared WebView2 environment (zero external MS Edge window!)
    app.wv_env.initialize_async(
        app.exe_dir / L"WebView2Loader.dll",
        app.data_dir / L"WebView2Data",
        [&app, shim_js](bool ok, const std::string& err) {
            if (!ok) {
                std::wstring werr(err.begin(), err.end());
                MessageBoxW(app.main_hwnd,
                            (L"Failed to initialize embedded WebView2 runtime:\n" + werr +
                             L"\n\nMake sure WebView2Loader.dll is next to the executable and Windows 11 WebView2 Runtime is installed.").c_str(),
                            L"YomiTanDesktop", MB_ICONERROR);
                return;
            }
            app.main_wv.create_async(
                app.wv_env.raw(), app.main_hwnd, app.yomitan_dir, shim_js,
                "https://yomitan.local/desktop/desktop-shell.html", false,
                [&app](const std::string& msg) { app.handle_shell_message(msg); },
                [](bool, const std::string&) {});

            app.popup_wv.create_async(
                app.wv_env.raw(), app.popup_hwnd, app.yomitan_dir, shim_js,
                "https://yomitan.local/desktop/desktop-popup.html", true,
                [&app](const std::string& msg) { app.handle_popup_message(msg); },
                [](bool, const std::string&) {});

            app.viewer_wv.create_async(
                app.wv_env.raw(), app.viewer_hwnd, app.yomitan_dir, "",
                "https://yomitan.local/desktop/desktop-manual-viewer.html", true,
                [&app](const std::string& msg) { app.handle_viewer_message(msg); },
                [](bool, const std::string&) {});
        });

    // Install global mouse & keyboard hooks for Shift hover OCR, Shift+M manual box, scroll-clear, click-outside-close
    app.mouse_hook = SetWindowsHookExW(WH_MOUSE_LL, LowLevelMouseProc, hInst, 0);
    app.kb_hook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, hInst, 0);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    app.media_bridge.stop();
    if (app.mouse_hook) UnhookWindowsHookEx(app.mouse_hook);
    if (app.kb_hook) UnhookWindowsHookEx(app.kb_hook);
    g_app = nullptr;
    if (single_mutex) CloseHandle(single_mutex);
    CoUninitialize();
    return 0;
}
#endif
