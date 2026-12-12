<div align="center">
  <img src="docs/assets/hero-banner.webp" alt="YomiTanDesktop" width="100%" />
  <br /><br />
  <a href="https://github.com/ShinraBanshouNoRyuushin/Yomitan-Desktop/releases/latest"><img src="https://img.shields.io/github/v/release/ShinraBanshouNoRyuushin/Yomitan-Desktop?style=flat-square&color=A855F7" alt="Release" /></a>
  <img src="https://img.shields.io/badge/C%2B%2B-23-00599C?style=flat-square" alt="C++23" />
  <img src="https://img.shields.io/badge/VRAM-0_MB_(CPU_ONNX)-10B981?style=flat-square" alt="0 MB VRAM" />
  <a href="LICENSE"><img src="https://img.shields.io/github/license/ShinraBanshouNoRyuushin/Yomitan-Desktop?style=flat-square" alt="License" /></a>
  <br /><br />
  <p><b>Hover over Japanese text in any game, manga reader, PDF, or video on Windows 11—offline, with zero GPU VRAM.</b></p>
  <p><a href="https://github.com/ShinraBanshouNoRyuushin/Yomitan-Desktop/releases/latest">Download Latest</a> · <a href="https://shinrabanshounoryuushin.github.io/projects/Yomitan-Desktop/">Project Page</a> · <a href="https://github.com/ShinraBanshouNoRyuushin/Yomitan-Desktop/tree/old-versions">Archive</a></p>
</div>

<div align="center">
  <img src="docs/assets/demo.gif" alt="YomiTanDesktop Live Showcase" width="84%" />
</div>

## Why this exists

Browser Yomitan only works inside web pages. YomiTanDesktop embeds official Yomitan `26.11.10.0` inside a native C++23 Windows 11 host paired with a 6-model offline CPU OCR pipeline and `Real-ESRGAN x4v3` upscaling, so you get instant pitch-accent and dictionary popups over native apps and games without touching GPU VRAM.

## Quick Install

```powershell
$r = Invoke-RestMethod "https://api.github.com/repos/ShinraBanshouNoRyuushin/Yomitan-Desktop/releases/latest"
$a = $r.assets | Where-Object { $_.name -like "*Win64.zip" } | Select-Object -First 1
Invoke-WebRequest $a.browser_download_url -OutFile "$env:TEMP\yomitan.zip"
Expand-Archive "$env:TEMP\yomitan.zip" "$env:LOCALAPPDATA\YomiTanDesktop" -Force
```

## Specs & OCR Pipeline

| Component | Details |
| --- | --- |
| Dictionary engine | Embedded official Yomitan `26.11.10.0` (WebView2) |
| OCR ensemble | `PP-OCRv6`, `NDLOCR-Lite v2.0.0`, `MeikiOCR`, `Manga-OCR INT8`, `PP-OCRv4-Japan`, `WinRT` |
| Upscaler | `Real-ESRGAN General x4v3` on CPU (`0 MB` VRAM) |
| Stroke contours | Adaptive Otsu + MAD 1 px glyph outlines (`glyph_outline.hpp`) |
| Layout support | Dense horizontal & vertical Japanese text blocks |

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
