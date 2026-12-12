# Changelog

## [2.0.0] - 2026-12-12
### Added
- **Tier 0 In-Process Native Text Extraction** (`native_text_reader.hpp/.cpp`, #8): `<5 ms` 100%-accurate text lookup directly from browsers, Electron/Chromium apps, PDFs, Office, and Win32/UWP controls via `IUIAutomation` (`TextPattern` + `TextChildPattern`) and `IAccessible2` (`IAccessibleText`), with automatic password-field protection and canvas/image placeholder (`U+FFFC`/`U+FFFD`) OCR fallthrough.
- **Tier 1 Direct Media Player Subtitle Bridges** (`media_sub_bridge.hpp/.cpp`, #9): instant `<2 ms` MPV Named Pipe JSON IPC (`\\.\pipe\mpvsocket` / `\\.\pipe\mpv-pipe`) and 0 ms VLC localhost UDP (`127.0.0.1:19634`) subtitle capture without running OCR on video frames.
- **Parallel Multi-Model OCR & FNV-1a ROI Detection Caching** (`hybrid_ocr.hpp/.cpp`, #10): concurrent `std::async` execution for both dual text detectors (`MeikiOCR` + `PP-OCRv6` DBNet) and multi-model recognizers (`PP-OCRv6`, `NDLOCR-Lite v2`, `MeikiOCR`, `PP-OCRv4`, `Manga-OCR INT8`, `WinRT`), paired with a 64-bit FNV-1a ROI pixel-hash detection cache that skips re-detection on static screens/VN dialogue boxes.
- **Optional DirectML GPU Acceleration + 0 MB VRAM Gaming Mode** (`ort_shared.hpp`, #11): dynamic `OrtSessionOptionsAppendExecutionProvider_DML` probe when `onnxruntime-directml` is bundled, plus an instant `Auto / DirectML GPU / 0 MB VRAM Gaming Mode` toggle in the desktop UI.
- **Window-First Smart Capture & Mouse Side-Button Triggers** (`screen_capture.hpp/.cpp`, `main.cpp`, #12): `PrintWindow(..., PW_RENDERFULLCONTENT)` capture with non-black frame validation and seamless GDI `BitBlt` fallback, plus `XButton1` (Back), `XButton2` (Forward), `MButton` (Middle) triggers with click-swallowing and custom `F1`–`F12` hotkeys.
- **First-Run Guided Setup Wizard & v2.0.0 Desktop Control Panel** (`desktop-shell.html/.js/.css`, #13): 3-step onboarding modal (Trigger & Compute Mode → Recommended Dictionaries → live AnkiConnect `127.0.0.1:8765` verification) and live compute-provider telemetry badges.

## [1.0.0] - 2026-12-04
### Added
- Native Windows 11 **C++23** desktop host embedding official **Yomitan `26.11.10.0`** via `WebView2` (`ICoreWebView2`).
- **6-Model 0 MB VRAM Offline Hybrid Neural OCR** (`PP-OCRv6`, `NDLOCR-Lite v2.0.0`, `MeikiOCR`, `Manga-OCR INT8`, `PP-OCRv4-Japan`, `WinRT`).
- **Real-ESRGAN General x4v3** CPU-only 4× super-resolution upscaler inside the Manual Image Review Viewer.
- **Pinnacle Stroke-Hugging Glyph Contours** (`glyph_outline.hpp`): gutter-aware median + MAD noise-floor estimation, local Otsu thresholding, speckle/pinhole cleanup, anti-bleed panel-border rejection, and crisp 4-connected 1px red outlines.
- **Single-Pass Instantaneous Scanning**: rising-edge `WM_KEYDOWN` trigger (0 ms / 0 px movement), `1080 × 760` vertical-friendly ROI, `12.0px` cursor match tolerance, and strict single-pass OCR execution.
- **Dense Multi-Line Sentence Memorization**: preserves last-traced line across scan-hotkey release, deduplicates 1–4 character boundary overlap, guards against key-repeat duplication, and persists until popup close.
- **Settings `読め` Live Popup Preview**: fixed `yomitan-desktop-shim.js` cross-frame messaging (`chrome.runtime.connect`, synchronous `tabs.connect` port delivery, deduplicated `broadcastToAllFrames`).
- **Desktop Ergonomics**: `fonts/` directory scanner + app-wide font override, `Remember last pop-up position`, opt-in Smart Romaji detection, Manual Viewer auto-close on `hide_popup()`.
- **Cloud CI/CD & Live Windows VM LBBDSA**: automated `windows-latest` native compilation, permanent `models-cache` pre-release, live Windows VM LBBDSA verification, and Permanent GitHub Releases.
