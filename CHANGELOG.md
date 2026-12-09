# Changelog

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
