// SPDX-License-Identifier: GPL-3.0-or-later
#include "native_text_reader.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <oleauto.h>
#include <oleacc.h>
#include <servprov.h>
#include <uiautomation.h>

namespace yomi::native_text {

namespace {

template <typename T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& o) noexcept : p(o.p) { o.p = nullptr; }
    ComPtr& operator=(ComPtr&& o) noexcept {
        if (this != &o) { reset(); p = o.p; o.p = nullptr; }
        return *this;
    }
    void reset() { if (p) { p->Release(); p = nullptr; } }
    T** out() { reset(); return &p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

// Standard Linux Foundation IAccessible2 IAccessibleText COM interface (ABI-exact)
static const GUID kIID_IAccessibleText = {
    0x24FD2FFB, 0x3AAD, 0x4A08, {0x83, 0x35, 0xA3, 0xAD, 0x89, 0xC0, 0xFB, 0x4B}
};
static const GUID kIID_IAccessible2 = {
    0xE89F726E, 0xC4F4, 0x4C19, {0xBB, 0x19, 0xB6, 0x47, 0xD7, 0xFA, 0x84, 0x78}
};
static const GUID kSID_IAccessible = {
    0x618736E0, 0x3C3D, 0x11CF, {0x81, 0x0C, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}
};

struct IYomiAccessibleText : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE addSelection(long startOffset, long endOffset) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_attributes(long offset, long* startOffset, long* endOffset, BSTR* textAttributes) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_caretOffset(long* offset) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_characterExtents(long offset, long coordType, long* x, long* y, long* width, long* height) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_nSelections(long* nSelections) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_offsetAtPoint(long x, long y, long coordType, long* offset) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_selection(long selectionIndex, long* startOffset, long* endOffset) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_text(long startOffset, long endOffset, BSTR* text) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_textBeforeOffset(long offset, long boundaryType, long* startOffset, long* endOffset, BSTR* text) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_textAfterOffset(long offset, long boundaryType, long* startOffset, long* endOffset, BSTR* text) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_textAtOffset(long offset, long boundaryType, long* startOffset, long* endOffset, BSTR* text) = 0;
    virtual HRESULT STDMETHODCALLTYPE removeSelection(long selectionIndex) = 0;
    virtual HRESULT STDMETHODCALLTYPE setCaretOffset(long offset) = 0;
    virtual HRESULT STDMETHODCALLTYPE setSelection(long selectionIndex, long startOffset, long endOffset) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_nCharacters(long* nCharacters) = 0;
};

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::string query_process_stem(DWORD pid) {
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) return {};
    wchar_t buf[MAX_PATH]{};
    DWORD len = MAX_PATH;
    std::wstring path;
    if (QueryFullProcessImageNameW(hp, 0, buf, &len) && len > 0) {
        path.assign(buf, len);
    }
    CloseHandle(hp);
    if (path.empty()) return {};
    size_t slash = path.find_last_of(L"\\/");
    std::wstring fname = (slash == std::wstring::npos) ? path : path.substr(slash + 1);
    size_t dot = fname.find_last_of(L'.');
    if (dot != std::wstring::npos) fname.resize(dot);
    std::string out = wide_to_utf8(fname);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool is_placeholder_or_space(wchar_t c) {
    return iswspace(c) || c == L'\uFFFC' || c == L'\uFFFD' || c == L'\0';
}

// Trim a multi-line context string to the single line containing utf16_offset,
// returning UTF-8 full_line, forward_slice, and UTF-32 codepoint offset.
bool build_line_slice(
    const std::wstring& left_w,
    const std::wstring& right_w,
    std::string& out_full_line,
    std::string& out_forward,
    size_t& out_cp_offset) {
    if (right_w.empty() || is_placeholder_or_space(right_w[0])) return false;

    size_t line_start = 0;
    for (size_t i = left_w.size(); i > 0; --i) {
        wchar_t c = left_w[i - 1];
        if (c == L'\r' || c == L'\n') {
            line_start = i;
            break;
        }
    }
    size_t line_end = right_w.size();
    for (size_t i = 0; i < right_w.size(); ++i) {
        wchar_t c = right_w[i];
        if (c == L'\r' || c == L'\n') {
            line_end = i;
            break;
        }
    }
    std::wstring clean_left = left_w.substr(line_start);
    std::wstring clean_right = right_w.substr(0, line_end);
    if (clean_right.empty()) return false;

    std::string left_u8 = wide_to_utf8(clean_left);
    std::string right_u8 = wide_to_utf8(clean_right);
    out_cp_offset = utf8::char_count(left_u8);
    out_full_line = left_u8 + right_u8;
    out_forward = std::move(right_u8);
    return !out_forward.empty();
}

struct HitBox {
    double x = 0, y = 0, w = 0, h = 0;
    bool valid = false;
};

HitBox hit_test_range(IUIAutomationTextRange* range, POINT pt) {
    HitBox res;
    SAFEARRAY* arr = nullptr;
    if (FAILED(range->GetBoundingRectangles(&arr)) || !arr) return res;
    LONG lo = 0, hi = -1;
    SafeArrayGetLBound(arr, 1, &lo);
    SafeArrayGetUBound(arr, 1, &hi);
    double* data = nullptr;
    if (SUCCEEDED(SafeArrayAccessData(arr, reinterpret_cast<void**>(&data))) && data) {
        for (LONG i = 0; i + 3 <= (hi - lo); i += 4) {
            double bx = data[i], by = data[i + 1], bw = data[i + 2], bh = data[i + 3];
            if (bw > 0.0 && bh > 0.0 &&
                pt.x >= bx - 2.0 && pt.x <= bx + bw + 2.0 &&
                pt.y >= by - 2.0 && pt.y <= by + bh + 2.0) {
                res = {bx, by, bw, bh, true};
                break;
            }
        }
        SafeArrayUnaccessData(arr);
    }
    SafeArrayDestroy(arr);
    return res;
}

std::wstring get_range_text(IUIAutomationTextRange* range, int max_len) {
    BSTR b = nullptr;
    if (FAILED(range->GetText(max_len, &b)) || !b) return {};
    std::wstring res(b, SysStringLen(b));
    SysFreeString(b);
    return res;
}

bool try_read_uia_pattern(
    IUIAutomationTextPattern* tp,
    POINT pt,
    int extent,
    const char* provider_tag,
    NativeTextHit& out) {
    ComPtr<IUIAutomationTextRange> origin;
    if (FAILED(tp->RangeFromPoint(pt, origin.out())) || !origin) return false;

    ComPtr<IUIAutomationTextRange> ch_range;
    if (FAILED(origin->Clone(ch_range.out())) || !ch_range) return false;
    int moved = 0;
    ch_range->MoveEndpointByUnit(TextPatternRangeEndpoint_End, TextUnit_Character, 1, &moved);
    HitBox box = hit_test_range(ch_range.p, pt);
    if (!box.valid) {
        ch_range.reset();
        if (FAILED(origin->Clone(ch_range.out())) || !ch_range) return false;
        ch_range->MoveEndpointByUnit(TextPatternRangeEndpoint_Start, TextUnit_Character, -1, &moved);
        box = hit_test_range(ch_range.p, pt);
    }
    if (!box.valid) return false;

    std::wstring ch = get_range_text(ch_range.p, 4);
    if (ch.empty() || is_placeholder_or_space(ch[0])) return false;

    ComPtr<IUIAutomationTextRange> before, after;
    if (FAILED(ch_range->Clone(before.out())) || !before) return false;
    if (FAILED(ch_range->Clone(after.out())) || !after) return false;
    before->MoveEndpointByRange(TextPatternRangeEndpoint_End, ch_range.p, TextPatternRangeEndpoint_Start);
    before->MoveEndpointByUnit(TextPatternRangeEndpoint_Start, TextUnit_Character, -extent, &moved);
    after->MoveEndpointByUnit(TextPatternRangeEndpoint_End, TextUnit_Character, extent, &moved);

    std::wstring left_w = get_range_text(before.p, extent * 2 + 16);
    std::wstring right_w = get_range_text(after.p, extent * 2 + 16);
    if (!build_line_slice(left_w, right_w, out.full_line, out.forward_slice, out.char_offset)) {
        return false;
    }

    out.found = true;
    out.char_rect = {box.x, box.y, box.w, box.h};
    out.provider = provider_tag;
    return true;
}

bool try_read_uia_element(IUIAutomationElement* el, POINT pt, int extent, NativeTextHit& out) {
    BOOL is_pw = FALSE;
    el->get_CurrentIsPassword(&is_pw);
    if (is_pw) return false;

    ComPtr<IUIAutomationTextPattern> tp;
    if (SUCCEEDED(el->GetCurrentPatternAs(UIA_TextPatternId, IID_IUIAutomationTextPattern, reinterpret_cast<void**>(tp.out()))) && tp) {
        if (try_read_uia_pattern(tp.p, pt, extent, "UIA.TextPattern", out)) return true;
    }

    ComPtr<IUIAutomationTextChildPattern> child_pat;
    if (SUCCEEDED(el->GetCurrentPatternAs(UIA_TextChildPatternId, IID_IUIAutomationTextChildPattern, reinterpret_cast<void**>(child_pat.out()))) && child_pat) {
        ComPtr<IUIAutomationElement> container;
        if (SUCCEEDED(child_pat->get_TextContainer(container.out())) && container) {
            ComPtr<IUIAutomationTextPattern> ctp;
            if (SUCCEEDED(container->GetCurrentPatternAs(UIA_TextPatternId, IID_IUIAutomationTextPattern, reinterpret_cast<void**>(ctp.out()))) && ctp) {
                if (try_read_uia_pattern(ctp.p, pt, extent, "UIA.TextChild", out)) return true;
            }
        }
    }
    return false;
}

bool try_uia_at_point(POINT pt, int extent, NativeTextHit& out) {
    ComPtr<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_IUIAutomation, reinterpret_cast<void**>(uia.out()))) || !uia) {
        return false;
    }
    ComPtr<IUIAutomationElement> el;
    if (FAILED(uia->ElementFromPoint(pt, el.out())) || !el) return false;

    ComPtr<IUIAutomationTreeWalker> walker;
    if (FAILED(uia->get_RawViewWalker(walker.out())) || !walker) return false;

    // 1. Walk up to 32 ancestors, aborting immediately if any ancestor is a password control
    std::vector<IUIAutomationElement*> path;
    el.p->AddRef();
    path.push_back(el.p);
    bool is_secret = false;
    for (int i = 0; i < 31; ++i) {
        BOOL pw = FALSE;
        path.back()->get_CurrentIsPassword(&pw);
        if (pw) { is_secret = true; break; }
        IUIAutomationElement* parent = nullptr;
        if (FAILED(walker->GetParentElement(path.back(), &parent)) || !parent) break;
        path.push_back(parent);
    }

    bool ok = false;
    if (!is_secret) {
        for (auto* node : path) {
            if (try_read_uia_element(node, pt, extent, out)) {
                ok = true;
                break;
            }
        }
    }
    for (auto* node : path) node->Release();
    if (ok || is_secret) return ok;

    // 2. Bounded child-pane walk (some apps return a container pane from ElementFromPoint)
    std::vector<IUIAutomationElement*> stack;
    el.p->AddRef();
    stack.push_back(el.p);
    int inspected = 0;
    while (!stack.empty() && inspected++ < 64) {
        IUIAutomationElement* cur = stack.back();
        stack.pop_back();
        BOOL pw = FALSE;
        cur->get_CurrentIsPassword(&pw);
        if (!pw) {
            if (try_read_uia_element(cur, pt, extent, out)) {
                cur->Release();
                ok = true;
                break;
            }
            IUIAutomationElement* child = nullptr;
            walker->GetFirstChildElement(cur, &child);
            int sibs = 0;
            while (child && sibs++ < 96) {
                IUIAutomationElement* next = nullptr;
                walker->GetNextSiblingElement(child, &next);
                RECT r{};
                if (SUCCEEDED(child->get_CurrentBoundingRectangle(&r)) &&
                    pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom) {
                    stack.push_back(child);
                } else {
                    child->Release();
                }
                child = next;
            }
            if (child) child->Release();
        }
        cur->Release();
    }
    for (auto* rem : stack) rem->Release();
    return ok;
}

bool try_ia2_at_point(POINT pt, int extent, NativeTextHit& out) {
    ComPtr<IAccessible> acc;
    VARIANT child{};
    VariantInit(&child);
    if (FAILED(AccessibleObjectFromPoint(pt, acc.out(), &child)) || !acc) {
        VariantClear(&child);
        return false;
    }

    // Check STATE_SYSTEM_PROTECTED (0x20000000)
    VARIANT state{};
    VariantInit(&state);
    if (SUCCEEDED(acc->get_accState(child, &state)) && state.vt == VT_I4 && (state.lVal & 0x20000000) != 0) {
        VariantClear(&state);
        VariantClear(&child);
        return false;
    }
    VariantClear(&state);

    // Resolve child IDispatch if present
    if (child.vt == VT_I4 && child.lVal != CHILDID_SELF) {
        IDispatch* disp = nullptr;
        if (SUCCEEDED(acc->get_accChild(child, &disp)) && disp) {
            IAccessible* sub = nullptr;
            if (SUCCEEDED(disp->QueryInterface(IID_IAccessible, reinterpret_cast<void**>(&sub))) && sub) {
                acc.reset();
                acc.p = sub;
            }
            disp->Release();
        }
    }
    VariantClear(&child);

    ComPtr<IYomiAccessibleText> ia_text;
    if (FAILED(acc->QueryInterface(kIID_IAccessibleText, reinterpret_cast<void**>(ia_text.out()))) || !ia_text) {
        ComPtr<IServiceProvider> sp;
        if (SUCCEEDED(acc->QueryInterface(IID_IServiceProvider, reinterpret_cast<void**>(sp.out()))) && sp) {
            if (FAILED(sp->QueryService(kSID_IAccessible, kIID_IAccessibleText, reinterpret_cast<void**>(ia_text.out()))) || !ia_text) {
                ComPtr<IUnknown> ia2;
                if (SUCCEEDED(sp->QueryService(kSID_IAccessible, kIID_IAccessible2, reinterpret_cast<void**>(ia2.out()))) && ia2) {
                    ia2->QueryInterface(kIID_IAccessibleText, reinterpret_cast<void**>(ia_text.out()));
                }
            }
        }
    }
    if (!ia_text) return false;

    long offset = -1, total = 0;
    if (FAILED(ia_text->get_offsetAtPoint(pt.x, pt.y, 0, &offset)) || offset < 0) return false;
    if (FAILED(ia_text->get_nCharacters(&total)) || offset >= total) return false;

    long bx = 0, by = 0, bw = 0, bh = 0;
    if (FAILED(ia_text->get_characterExtents(offset, 0, &bx, &by, &bw, &bh)) || bw <= 0 || bh <= 0) return false;
    if (pt.x < bx - 2 || pt.x > bx + bw + 2 || pt.y < by - 2 || pt.y > by + bh + 2) return false;

    long start = std::max<long>(0, offset - extent);
    long end = std::min<long>(total, offset + extent + 2);
    BSTR btext = nullptr;
    if (FAILED(ia_text->get_text(start, end, &btext)) || !btext) return false;
    std::wstring content(btext, SysStringLen(btext));
    SysFreeString(btext);

    long rel = offset - start;
    if (rel < 0 || static_cast<size_t>(rel) >= content.size()) return false;
    std::wstring left_w = content.substr(0, static_cast<size_t>(rel));
    std::wstring right_w = content.substr(static_cast<size_t>(rel));
    if (!build_line_slice(left_w, right_w, out.full_line, out.forward_slice, out.char_offset)) {
        return false;
    }

    out.found = true;
    out.char_rect = {static_cast<double>(bx), static_cast<double>(by), static_cast<double>(bw), static_cast<double>(bh)};
    out.provider = "IA2.Text";
    return true;
}

} // namespace

std::string get_process_name_at_point(int screen_x, int screen_y) {
    POINT pt{screen_x, screen_y};
    HWND hwnd = WindowFromPoint(pt);
    if (!hwnd) return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid ? query_process_stem(pid) : std::string{};
}

NativeTextHit read_text_at_point(int screen_x, int screen_y, int context_chars, bool skip_own_process) {
    NativeTextHit out;
    auto t0 = std::chrono::steady_clock::now();

    POINT pt{screen_x, screen_y};
    HWND hwnd = WindowFromPoint(pt);
    if (!hwnd) return out;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (skip_own_process && pid == GetCurrentProcessId()) return out;

    out.process_name = query_process_stem(pid);

    // Ensure COM is initialized on this worker thread (balanced CoUninitialize if we initialized it)
    HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool should_uninit = (com_hr == S_OK || com_hr == S_FALSE);

    if (!try_uia_at_point(pt, context_chars, out)) {
        try_ia2_at_point(pt, context_chars, out);
    }

    if (should_uninit) CoUninitialize();

    auto t1 = std::chrono::steady_clock::now();
    out.elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return out;
}

} // namespace yomi::native_text

#else
namespace yomi::native_text {
std::string get_process_name_at_point(int, int) { return {}; }
NativeTextHit read_text_at_point(int, int, int, bool) { return {}; }
} // namespace yomi::native_text
#endif
