<p align="center">
  <img src="docs/assets/hero-banner.svg" alt="YomiTanDesktop C++23 Hybrid OCR Edition" width="100%"/>
</p>

<p align="center">
  <a href="https://github.com/ShinraBanshouNoRyuushin/Yomitan-Desktop/actions/workflows/ci_build_and_release.yml"><img src="https://github.com/ShinraBanshouNoRyuushin/Yomitan-Desktop/actions/workflows/ci_build_and_release.yml/badge.svg" alt="Windows CI & LBBDSA"/></a>
  <a href="https://github.com/ShinraBanshouNoRyuushin/Yomitan-Desktop/releases/latest"><img src="https://img.shields.io/github/v/release/ShinraBanshouNoRyuushin/Yomitan-Desktop?color=38bdf8&label=Latest%20Release" alt="Latest Release"/></a>
  <img src="https://img.shields.io/badge/Platform-Windows%2011%20x64-0078d4" alt="Windows 11 x64"/>
  <img src="https://img.shields.io/badge/Standard-C%2B%2B23-6366f1" alt="C++23"/>
  <img src="https://img.shields.io/badge/VRAM-0%20MB%20(CPU%20ONNX)-10b981" alt="0 MB VRAM"/>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0-f43f5e" alt="GPL-3.0"/></a>
</p>

**YomiTanDesktop** is a native Windows 11 **C++23** desktop application that brings the **100% official Yomitan `26.11.10.0`** dictionary engine system-wide — over games, manga viewers, PDFs, videos, and native apps — powered by a **6-model, 0 MB VRAM offline hybrid neural OCR ensemble**, **Real-ESRGAN General x4v3 CPU super-resolution**, and **pinnacle 1px stroke-hugging glyph contours**.

---

## Perpetual One-Liner Windows Download

Paste this into **Windows PowerShell** — it dynamically resolves the latest verified Permanent Release from GitHub and extracts a complete, ready-to-run `YomiTanDesktop_Latest` folder (no version numbers to edit):

```powershell
$r = Invoke-RestMethod 'https://api.github.com/repos/ShinraBanshouNoRyuushin/Yomitan-Desktop/releases/latest'; $a = $r.assets | Where-Object { $_.name -like 'YomiTanDesktop_*_HybridOCR_Offline_Win64.zip' } | Select-Object -First 1; $z = Join-Path $env:TEMP $a.name; Invoke-WebRequest -Uri $a.browser_download_url -OutFile $z; Expand-Archive -Path $z -DestinationPath "$PWD\YomiTanDesktop_Latest" -Force; Remove-Item $z -Force; Write-Host "Ready ($($r.tag_name)): $PWD\YomiTanDesktop_Latest\YomiTanDesktop.exe" -ForegroundColor Green
```

---

## Key Features

| Category | Capability |
| :--- | :--- |
| **Dictionary Engine** | 100% official **Yomitan `26.11.10.0`** embedded via native `WebView2` (`ICoreWebView2`), full IndexedDB dictionary imports (Jitendex, JMdict, KANJIDIC, pitch/frequency), AnkiConnect, and live **Settings `読め` popup preview** |
| **6-Model 0-VRAM Hybrid OCR** | **PP-OCRv6**, **NDLOCR-Lite v2.0.0**, **MeikiOCR**, **Manga-OCR INT8**, **PP-OCRv4-Japan**, and **Windows WinRT OCR** fused on CPU (`onnxruntime.dll`, `0 MB VRAM`) |
| **Instant Single-Pass Scanning** | Rising-edge `WM_KEYDOWN` trigger fires OCR at **0 ms / 0 px movement**, `1080 × 760` vertical-friendly ROI captures full vertical manga columns & wide horizontal lines in one pass, strict single-pass execution |
| **Pinnacle Stroke Contours** | Gutter-aware median + MAD noise-floor estimation, per-character local Otsu thresholding, morphological despeckling, panel-border anti-bleed guard, and 4-connected **1px stroke-hugging red outlines** |
| **Multi-Line Memorization** | Press the Memorize hotkey (default `Space`) to lock dense horizontal or vertical lines across scans with automatic boundary-overlap deduplication (`登場から` + `ら3期で` → `登場から3期で`), surviving scan-hotkey release until popup close |
| **Manual Scan & AI Upscaling** | `Shift + M` spawns an interactive rotatable/resizable red selection box (Left Blue `↻` Rotate opposite Right Green `✓` Tick) opening the **Manual Image Review Viewer** with custom-angle rotation, zoom, **Real-ESRGAN General x4v3** 4× CPU upscaling, and auto-close on popup dismiss |
| **Desktop Ergonomics** | Borderless resizable popup (`WS_THICKFRAME`), `Remember last pop-up position`, local `fonts/` directory scanner with optional app-wide font override, opt-in **Smart Romaji** scanning (strict phonotactics + stopword gate), offline TTS audio, and system tray |

---

## Controls & Hotkeys

| Action | Default Shortcut | Behavior |
| :--- | :--- | :--- |
| **Instant Under-Cursor Scan** | Hold `Shift` (configurable) | Fires OCR immediately on key press; sweep cursor to accumulate characters 1-by-1; re-hover an already-selected character to deselect it |
| **Manual Selection Box** | `Shift + M` (configurable) | Spawns interactive red selection box with 8 resize handles, Left Blue Rotate (`↻`), and Right Green Tick (`✓`) |
| **Memorize Line (Multi-Line)** | `Space` (configurable) | Locks the currently/recently traced line into the multi-line buffer until the popup is closed (`×` or click outside) |
| **Manual Viewer Controls** | Toolbar / `Esc` / Mouse Wheel | Preset 90°/180°/270°/360° or custom integer angle rotation, ±25% zoom, Real-ESRGAN 4× CPU upscale toggle, Send for Scanning, Close (`×` / `Esc`) |

---

## Architecture

```mermaid
flowchart LR
    A["Win32 Hooks (LowLevelKeyboardProc / LowLevelMouseProc)"] --> B["GDI BitBlt Capture (1080x760 ROI)"]
    B --> C["6-Model 0-VRAM Hybrid OCR (ONNX Runtime CPU + WinRT)"]
    C --> D["Pinnacle Glyph Contour Engine (Otsu + MAD + 4-Conn 1px)"]
    C --> E["Embedded WebView2 (Official Yomitan 26.11.10.0 Backend)"]
    D --> F["Layered Transparent Red Outline Overlay"]
    E --> G["Borderless Resizable Dictionary Popup + Manual Viewer (Real-ESRGAN x4v3)"]
```

---

## Building From Source

### Cloud Build (Recommended — GitHub Actions `windows-latest`)
Every push to `master` or version tag `vX.Y.Z` automatically:
1. Pulls the pre-bundled `offline_models/` + `WebView2Loader.dll` from the permanent `models-cache` pre-release in seconds.
2. Compiles `YomiTanDesktop.exe` natively on `windows-latest` (`C++23`, MinGW-w64).
3. Executes the **Native Windows VM LBBDSA Verification Suite** (live memory/0-VRAM telemetry, 5-model ONNX + Real-ESRGAN verification, dense horizontal & vertical contour + multi-line tests, live `YomiTanDesktop.exe` launch + clean process-tree teardown).
4. Publishes a Permanent GitHub Release with `YomiTanDesktop_vX.Y.Z_HybridOCR_Offline_Win64.zip` and `SHA256SUMS.txt`.

### Local Cross-Compile (Linux / MSYS2 MinGW-w64)
```bash
./build_mingw.sh
```

---

## License

Licensed under the **GNU General Public License v3.0 (GPL-3.0-or-later)** — see [LICENSE](LICENSE). Embeds official [Yomitan](https://github.com/yomidevs/yomitan) `26.11.10.0` (GPL-3.0).
