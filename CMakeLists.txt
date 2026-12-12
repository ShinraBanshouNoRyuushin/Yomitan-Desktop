cmake_minimum_required(VERSION 3.24)
project(YomiTanDesktop VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(YomiTanDesktop WIN32
    src/main.cpp
    src/webview_host.cpp
    src/overlay_window.cpp
    src/screen_capture.cpp
    src/core/http_client.cpp
    src/core/neural_ocr.cpp
    src/core/ppocr_v4.cpp
    src/core/manga_ocr.cpp
    src/core/ndlocr_v2.cpp
    src/core/hybrid_ocr.cpp
    src/core/winrt_ocr.cpp
    src/core/ocr_word_matcher.cpp
    src/core/offline_tts.cpp
    src/core/image_utils.cpp
    src/core/japanese.cpp
    src/core/logger.cpp
    src/core/native_text_reader.cpp
    src/core/media_sub_bridge.cpp
    src/app_icon.rc
)

target_include_directories(YomiTanDesktop PRIVATE
    src
    deps/webview2/build/native/include
    third_party/onnxruntime
)

target_compile_definitions(YomiTanDesktop PRIVATE UNICODE _UNICODE)
target_link_libraries(YomiTanDesktop PRIVATE
    ole32 oleaut32 oleacc uuid shell32 gdi32 user32 winhttp runtimeobject shlwapi comctl32 ws2_32
)
