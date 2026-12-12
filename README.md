<div align="center">
  <img src="docs/assets/hero-banner.webp" alt="YomiTanDesktop" width="100%" />
  <br /><br />
  <a href="https://github.com/ShinraBanshouNoRyuushin/Yomitan-Desktop/releases/latest"><img src="https://img.shields.io/github/v/release/ShinraBanshouNoRyuushin/Yomitan-Desktop?style=flat-square&color=A855F7" alt="Release" /></a>
  <img src="https://img.shields.io/badge/C%2B%2B-23-00599C?style=flat-square" alt="C++23" />
  <img src="https://img.shields.io/badge/Tier_0-UIA%2FIA2_%3C5ms-2563EB?style=flat-square" alt="Tier 0 UIA/IA2" />
  <img src="https://img.shields.io/badge/Compute-DirectML_or_0MB_VRAM-10B981?style=flat-square" alt="DirectML or 0 MB VRAM" />
  <a href="LICENSE"><img src="https://img.shields.io/github/license/ShinraBanshouNoRyuushin/Yomitan-Desktop?style=flat-square" alt="License" /></a>
  <br /><br />
  <p><b>Instant universal Japanese dictionary popups across browsers, PDFs, MPV/VLC subtitles, manga, and games on Windows 11 — powered by a Tier 0/1/2 Hybrid Engine and 100% official Yomitan.</b></p>
  <p><a href="https://github.com/ShinraBanshouNoRyuushin/Yomitan-Desktop/releases/latest">Download Latest</a> · <a href="https://shinrabanshounoryuushin.github.io/projects/Yomitan-Desktop/">Project Page</a> · <a href="https://github.com/ShinraBanshouNoRyuushin/Yomitan-Desktop/tree/old-versions">Archive</a></p>
</div>

<div align="center">
  <img src="docs/assets/demo.gif" alt="YomiTanDesktop Live Showcase" width="84%" />
</div>

## Why this exists

Browser Yomitan only works inside web pages. **YomiTanDesktop v2.0.0** embeds 100% official Yomitan `26.11.10.0` inside a native C++23 Windows 11 host with a **3-tier extraction pipeline**:
- **Tier 0 (`<5 ms`, 100% exact):** In-process `IUIAutomation` (`TextPattern`/`TextChildPattern`) + `IAccessible2` native text extraction for browsers, Electron apps, PDFs, and desktop controls.
- **Tier 1 (`<2 ms`, 100% exact):** Direct MPV Named Pipe IPC and VLC localhost UDP (`127.0.0.1:19634`) subtitle bridges.
- **Tier 2 (Parallel 6-Model OCR + FNV-1a Frame Cache):** Concurrent `PP-OCRv6`, `NDLOCR-Lite v2.0.0`, `MeikiOCR`, `Manga-OCR INT8`, `PP-OCRv4-Japan`, and `WinRT` with Window-First `PrintWindow` capture, `Real-ESRGAN x4v3` upscaling, and toggleable **DirectML GPU** or **0 MB VRAM Gaming Mode**.

## Quick Install

```powershell
$r = Invoke-RestMethod "https://api.github.com/repos/ShinraBanshouNoRyuushin/Yomitan-Desktop/releases/latest"
$a = $r.assets | Where-Object { $_.name -like "*Win64.zip" } | Select-Object -First 1
Invoke-WebRequest $a.browser_download_url -OutFile "$env:TEMP\yomitan.zip"
Expand-Archive "$env:TEMP\yomitan.zip" "$env:LOCALAPPDATA\YomiTanDesktop" -Force
```

## Architecture & Pipeline

| Component | Details |
| --- | --- |
| Dictionary engine | Embedded official Yomitan `26.11.10.0` (WebView2) + 3-step First-Run Guided Setup Wizard |
| Tier 0 Native Text | `IUIAutomation` (`TextPattern`/`TextChildPattern`) + `IAccessible2` (`<5 ms`, password-protected) |
| Tier 1 Media Bridges | MPV Named Pipe JSON IPC (`mpvsocket`/`mpv-pipe`) + VLC UDP (`127.0.0.1:19634`) |
| Tier 2 Parallel OCR | `PP-OCRv6`, `NDLOCR-Lite v2.0.0`, `MeikiOCR`, `Manga-OCR INT8`, `PP-OCRv4-Japan`, `WinRT` + FNV-1a ROI cache |
| Capture & Triggers | `PrintWindow(PW_RENDERFULLCONTENT)` + `BitBlt` fallback · `Shift`/`Alt`/`Ctrl`/`Win`/`F1`–`F12`/Mouse Side Buttons (`XButton1`/`XButton2`/`MButton` swallowed) |
| Compute & Upscaler | Optional **DirectML GPU** or **0 MB VRAM Gaming Mode** · `Real-ESRGAN General x4v3` · Adaptive Otsu 1 px glyph contours |

## Screenshots

| Settings & Live Preview | Recommended Dictionaries |
| :---: | :---: |
| ![Settings](tests/lbbdsa_p1/p1_01_settings_top.png) | ![Recommended](tests/lbbdsa_p1/p1_02_recommended_modal.png) |
| **Backup & Sync** | **JSON Import Verified** |
| ![Backup](tests/lbbdsa_p1/p1_03_settings_backup.png) | ![Import](tests/lbbdsa_p1/p1_04_after_json_import.png) |

<details>
<summary><b>Build from Source & Offline Model Bundle</b></summary>

- Offline ONNX weights are cached in [`models-cache`](https://github.com/ShinraBanshouNoRyuushin/Yomitan-Desktop/releases/tag/models-cache).
- [CHANGELOG.md](CHANGELOG.md) · [Old Versions](https://github.com/ShinraBanshouNoRyuushin/Yomitan-Desktop/tree/old-versions) · Licensed under [GPL-3.0](LICENSE).
</details>
