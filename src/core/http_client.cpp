// SPDX-License-Identifier: GPL-3.0-or-later
#include "http_client.hpp"
#include "logger.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  #include <winhttp.h>

namespace yomi::net {

namespace {
std::wstring to_wide(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
} // namespace

HttpDownloadResult http_get_bytes(
    std::string_view url,
    int timeout_sec,
    const DownloadProgressCb& progress_cb,
    uint64_t max_bytes) {
    HttpDownloadResult res;
    if (!url.starts_with("http://") && !url.starts_with("https://")) {
        res.error = "Only http:// and https:// URLs are supported";
        return res;
    }

    std::wstring wurl = to_wide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        res.error = "Invalid URL";
        return res;
    }

    HINTERNET hSession = WinHttpOpen(L"YomiTanDesktop-Cpp23/4.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { res.error = "WinHttpOpen failed"; return res; }

    DWORD ms = static_cast<DWORD>(std::max(10, timeout_sec) * 1000);
    WinHttpSetTimeouts(hSession, ms, ms, ms, ms);

    HINTERNET hConnect = WinHttpConnect(hSession, uc.lpszHostName, uc.nPort, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); res.error = "WinHttpConnect failed"; return res; }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", uc.lpszUrlPath, nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession);
        res.error = "WinHttpOpenRequest failed"; return res;
    }

    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

    if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD err = GetLastError();
        WinHttpCloseHandle(hRequest); WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession);
        res.error = "HTTP request failed (WinHTTP error " + std::to_string(err) + ")";
        YOMI_ERR("WINHTTP", res.error + " url=" + std::string(url));
        return res;
    }

    DWORD status = 0, sz = sizeof(status);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
    res.status_code = static_cast<int>(status);

    uint64_t expected_total = 0;
    wchar_t cl_buf[64]{};
    DWORD cl_sz = sizeof(cl_buf);
    if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH,
                            WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_sz, WINHTTP_NO_HEADER_INDEX)) {
        expected_total = _wcstoui64(cl_buf, nullptr, 10);
        if (expected_total > 0 && expected_total <= max_bytes) {
            res.body.reserve(static_cast<size_t>(expected_total));
        }
    }

    uint64_t last_cb_bytes = 0;
    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
        size_t old = res.body.size();
        if (static_cast<uint64_t>(old) + avail > max_bytes) {
            res.error = "Download exceeded " + std::to_string(max_bytes / (1024ULL * 1024ULL)) + " MB limit";
            break;
        }
        res.body.resize(old + avail);
        DWORD read_n = 0;
        if (!WinHttpReadData(hRequest, res.body.data() + old, avail, &read_n)) {
            res.error = "WinHttpReadData failed (err=" + std::to_string(GetLastError()) + ")";
            res.body.resize(old);
            break;
        }
        res.body.resize(old + read_n);
        if (progress_cb && (res.body.size() - last_cb_bytes >= 512 * 1024 || res.body.size() == expected_total)) {
            last_cb_bytes = res.body.size();
            progress_cb(res.body.size(), expected_total);
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (res.error.empty() && expected_total > 0 && res.body.size() < expected_total) {
        res.error = "Truncated download: received " + std::to_string(res.body.size()) +
                    " of " + std::to_string(expected_total) + " bytes";
    }

    YOMI_IO("WINHTTP_GET", url, res.body.size(),
            "status=" + std::to_string(res.status_code) +
            (res.error.empty() ? "" : (" err=\"" + res.error + "\"")));
    if (res.error.empty() && res.status_code >= 200 && res.status_code < 300) {
        res.ok = true;
    } else if (res.error.empty()) {
        res.error = "HTTP status " + std::to_string(res.status_code);
    }
    return res;
}

} // namespace yomi::net

#else // Linux / POSIX

  #include <arpa/inet.h>
  #include <netdb.h>
  #include <sys/socket.h>
  #include <sys/wait.h>
  #include <unistd.h>

namespace yomi::net {

HttpDownloadResult http_get_bytes(
    std::string_view url,
    int timeout_sec,
    const DownloadProgressCb& progress_cb,
    uint64_t max_bytes) {
    HttpDownloadResult res;
    if (!url.starts_with("http://") && !url.starts_with("https://")) {
        res.error = "Only http:// and https:// URLs are supported";
        return res;
    }
    int pipefd[2]{};
    if (pipe(pipefd) != 0) { res.error = "pipe failed"; return res; }
    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        std::string tstr = std::to_string(std::max(5, timeout_sec));
        std::string ustr(url);
        execlp("curl", "curl", "-fsSL", "--max-time", tstr.c_str(),
               "-A", "Mozilla/5.0 (compatible; Google-Agent; +https://developers.google.com/crawling/docs/crawlers-fetchers/google-agent)",
               ustr.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    close(pipefd[1]);
    uint8_t buf[65536];
    ssize_t n = 0;
    while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) {
        if (res.body.size() + static_cast<size_t>(n) > max_bytes) {
            res.error = "Download exceeded limit";
            break;
        }
        res.body.insert(res.body.end(), buf, buf + n);
        if (progress_cb) progress_cb(res.body.size(), 0);
    }
    close(pipefd[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    if (res.error.empty() && WIFEXITED(st) && WEXITSTATUS(st) == 0) {
        res.ok = true;
        res.status_code = 200;
    } else if (res.error.empty()) {
        res.error = "curl exited with status " + std::to_string(WIFEXITED(st) ? WEXITSTATUS(st) : -1);
    }
    return res;
}

} // namespace yomi::net
#endif
