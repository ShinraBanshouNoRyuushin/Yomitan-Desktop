#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$ROOT/build"

WINDRES="${WINDRES:-x86_64-w64-mingw32-windres}"
CXX="${CXX:-x86_64-w64-mingw32-g++-posix}"

"$WINDRES" "$ROOT/src/app_icon.rc" -O coff -o "$ROOT/build/app_icon.res"

"$CXX" -std=c++23 -O2 -Wall -Wextra -Wno-unused-parameter \
    -DUNICODE -D_UNICODE \
    -I"$ROOT/src" \
    -I"$ROOT/deps/webview2/build/native/include" \
    -I"$ROOT/third_party/onnxruntime" \
    "$ROOT/src/main.cpp" \
    "$ROOT/src/webview_host.cpp" \
    "$ROOT/src/overlay_window.cpp" \
    "$ROOT/src/screen_capture.cpp" \
    "$ROOT/src/core/"*.cpp \
    "$ROOT/build/app_icon.res" \
    -mwindows -municode -static -static-libgcc -static-libstdc++ \
    -lole32 -loleaut32 -luuid -lshell32 -lgdi32 -luser32 -lwinhttp -lruntimeobject -lshlwapi \
    -o "$ROOT/build/YomiTanDesktop.exe"

echo "Built: $ROOT/build/YomiTanDesktop.exe"
ls -lh "$ROOT/build/YomiTanDesktop.exe"
