// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace yomi::net {

struct HttpDownloadResult {
    bool ok = false;
    int status_code = 0;
    std::vector<uint8_t> body;
    std::string error;

    [[nodiscard]] std::string body_string() const {
        return std::string(reinterpret_cast<const char*>(body.data()), body.size());
    }
};

using DownloadProgressCb = std::function<void(uint64_t received, uint64_t total)>;

// Native C++23 HTTP/HTTPS client:
// - Windows 11: Native WinHTTP API (TLS 1.2/1.3, automatic GitHub/CDN redirects, up to 512 MB)
// - Linux: Local HTTP sockets for 127.0.0.1/localhost + system curl for HTTPS
[[nodiscard]] HttpDownloadResult http_get_bytes(
    std::string_view url,
    int timeout_sec = 60,
    const DownloadProgressCb& progress_cb = nullptr,
    uint64_t max_bytes = 512ULL * 1024 * 1024);

} // namespace yomi::net
