# Contributing to YomiTanDesktop

Thank you for your interest in improving **YomiTanDesktop**!

## Development Workflow
1. Fork the repository and create a feature branch from `master`.
2. Keep all C++23 code warning-clean under `-std=c++23 -Wall -Wextra -Wno-unused-parameter`.
3. Never commit heavy binary ONNX models (`offline_models/`), compiled `.exe` artifacts, or personal credential files (`github_token*.json`, `token.json`, `desktop_prefs.json`).
4. Run the native Windows CI & LBBDSA workflow (`.github/workflows/ci_build_and_release.yml`) and verify zero defects across programmatic and visual checks before opening a Pull Request.
