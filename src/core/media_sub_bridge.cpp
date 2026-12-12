// SPDX-License-Identifier: GPL-3.0-or-later
#include "media_sub_bridge.hpp"
#include "json.hpp"
#include "logger.hpp"

#include <cstring>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#endif

namespace yomi::media {

std::string parse_mpv_sub_response(const std::string& json_line) {
    if (json_line.empty()) return {};
    try {
        auto j = json::parse(json_line);
        if (j.contains("error") && j["error"].as_string_or("") != "success") return {};
        if (j.contains("data") && j["data"].is_string()) {
            std::string s = j["data"].as_string_or("");
            // Trim leading/trailing whitespace & newlines
            size_t a = s.find_first_not_of(" \t\r\n");
            if (a == std::string::npos) return {};
            size_t b = s.find_last_not_of(" \t\r\n");
            return s.substr(a, b - a + 1);
        }
    } catch (...) {}
    return {};
}

bool parse_vlc_udp_packet(
    const std::string& packet_json,
    std::string& out_text,
    bool& out_clear,
    std::string& out_token) {
    out_text.clear();
    out_clear = false;
    out_token.clear();
    if (packet_json.empty()) return false;
    try {
        auto j = json::parse(packet_json);
        if (j.contains("token") && j["token"].is_string()) {
            out_token = j["token"].as_string_or("");
        }
        if (j.contains("clear") && j["clear"].as_bool()) {
            out_clear = true;
            return true;
        }
        if (j.contains("text") && j["text"].is_string()) {
            out_text = j["text"].as_string_or("");
            return !out_text.empty();
        }
        if (j.contains("regions") && j["regions"].is_array()) {
            std::string joined;
            for (const auto& reg : j["regions"].as_array()) {
                if (!reg.contains("segments") || !reg["segments"].is_array()) continue;
                for (const auto& seg : reg["segments"].as_array()) {
                    if (seg.contains("text") && seg["text"].is_string()) {
                        std::string t = seg["text"].as_string_or("");
                        if (!t.empty()) {
                            if (!joined.empty() && joined.back() != '\n') joined.push_back('\n');
                            joined.append(t);
                        }
                    }
                }
            }
            if (!joined.empty()) {
                out_text = std::move(joined);
                return true;
            }
        }
    } catch (...) {}
    return false;
}

MediaSubBridge::~MediaSubBridge() {
    stop();
}

void MediaSubBridge::stop() {
    running_.store(false);
    if (listener_thread_.joinable()) {
        listener_thread_.join();
    }
}

bool MediaSubBridge::start_vlc_udp_listener(uint16_t port) {
#ifdef _WIN32
    if (running_.exchange(true)) return true;
    listener_thread_ = std::thread(&MediaSubBridge::vlc_listener_loop, this, port);
    return true;
#else
    (void)port;
    return false;
#endif
}

void MediaSubBridge::vlc_listener_loop(uint16_t port) {
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        running_.store(false);
        return;
    }

    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) {
        WSACleanup();
        running_.store(false);
        return;
    }

    int reuse = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    DWORD timeout_ms = 250;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        closesocket(sock);
        WSACleanup();
        running_.store(false);
        YOMI_WARN("MEDIA_BRIDGE", "VLC UDP port " + std::to_string(port) + " busy; skipping VLC UDP listener.");
        return;
    }

    YOMI_INFO("MEDIA_BRIDGE", "VLC localhost UDP subtitle bridge active on 127.0.0.1:" + std::to_string(port));
    std::vector<char> buf(65536);

    while (running_.load()) {
        sockaddr_in from{};
        int from_len = sizeof(from);
        int n = recvfrom(sock, buf.data(), static_cast<int>(buf.size() - 1), 0,
                         reinterpret_cast<sockaddr*>(&from), &from_len);
        if (n <= 0) continue;
        if (from.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) continue;

        buf[static_cast<size_t>(n)] = '\0';
        std::string pkt(buf.data(), static_cast<size_t>(n));
        std::string text, token;
        bool clear = false;
        if (parse_vlc_udp_packet(pkt, text, clear, token)) {
            if (!token.empty()) {
                std::string ack = "ack:" + token;
                sendto(sock, ack.data(), static_cast<int>(ack.size()), 0,
                       reinterpret_cast<sockaddr*>(&from), from_len);
            }
            std::lock_guard<std::mutex> lk(vlc_mu_);
            if (clear) {
                vlc_text_.clear();
                vlc_has_text_ = false;
            } else {
                vlc_text_ = std::move(text);
                vlc_updated_ = std::chrono::steady_clock::now();
                vlc_has_text_ = true;
            }
        }
    }

    closesocket(sock);
    WSACleanup();
#else
    (void)port;
#endif
}

SubtitleHit MediaSubBridge::query_mpv_ipc() {
    SubtitleHit out;
#ifdef _WIN32
    auto t0 = std::chrono::steady_clock::now();
    static constexpr const wchar_t* kPipes[] = {
        L"\\\\.\\pipe\\mpvsocket",
        L"\\\\.\\pipe\\mpv-pipe",
        L"\\\\.\\pipe\\mpv"
    };
    const char* req = "{\"command\":[\"get_property\",\"sub-text\"]}\n";
    const DWORD req_len = static_cast<DWORD>(std::strlen(req));

    for (const wchar_t* pipe_name : kPipes) {
        if (!WaitNamedPipeW(pipe_name, 30)) continue;
        HANDLE h = CreateFileW(pipe_name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;

        DWORD written = 0;
        bool ok_w = WriteFile(h, req, req_len, &written, nullptr) != FALSE;
        std::string resp;
        if (ok_w && written == req_len) {
            char rbuf[4096];
            DWORD avail = 0;
            for (int tries = 0; tries < 6; ++tries) {
                if (PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    DWORD rd = 0;
                    if (ReadFile(h, rbuf, sizeof(rbuf) - 1, &rd, nullptr) && rd > 0) {
                        resp.append(rbuf, rd);
                        if (resp.find('\n') != std::string::npos) break;
                    }
                }
                Sleep(5);
            }
        }
        CloseHandle(h);

        if (!resp.empty()) {
            size_t nl = resp.find('\n');
            std::string first_line = (nl == std::string::npos) ? resp : resp.substr(0, nl);
            std::string sub = parse_mpv_sub_response(first_line);
            if (!sub.empty()) {
                auto t1 = std::chrono::steady_clock::now();
                out.found = true;
                out.text = std::move(sub);
                out.source = "MPV IPC";
                out.elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
                return out;
            }
        }
    }
#endif
    return out;
}

SubtitleHit MediaSubBridge::get_cached_vlc_subtitle(int64_t max_age_ms) const {
    SubtitleHit out;
    std::lock_guard<std::mutex> lk(vlc_mu_);
    if (!vlc_has_text_ || vlc_text_.empty()) return out;
    auto age = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - vlc_updated_).count();
    if (age > max_age_ms) return out;
    out.found = true;
    out.text = vlc_text_;
    out.source = "VLC Bridge";
    out.elapsed_ms = 0.1;
    return out;
}

SubtitleHit MediaSubBridge::query_for_process(const std::string& process_stem) const {
    if (process_stem == "mpv" || process_stem == "mpvnet") {
        return query_mpv_ipc();
    }
    if (process_stem == "vlc") {
        return get_cached_vlc_subtitle();
    }
    return {};
}

} // namespace yomi::media
