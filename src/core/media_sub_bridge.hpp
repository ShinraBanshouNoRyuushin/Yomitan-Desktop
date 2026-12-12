// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace yomi::media {

struct SubtitleHit {
    bool found = false;
    std::string text;
    std::string source; // "MPV IPC" or "VLC Bridge"
    double elapsed_ms = 0.0;
};

// Pure JSON helpers (unit-testable on any platform)
[[nodiscard]] std::string parse_mpv_sub_response(const std::string& json_line);
[[nodiscard]] bool parse_vlc_udp_packet(
    const std::string& packet_json,
    std::string& out_text,
    bool& out_clear,
    std::string& out_token);

// Tier 1 Direct Media Player Subtitle Bridge:
// - MPV: queries \\.\pipe\mpvsocket / \\.\pipe\mpv-pipe via JSON IPC (<2 ms)
// - VLC: listens on 127.0.0.1:19634 UDP for live VLC sub-filter packets (0 ms lookup)
class MediaSubBridge {
public:
    MediaSubBridge() = default;
    ~MediaSubBridge();

    MediaSubBridge(const MediaSubBridge&) = delete;
    MediaSubBridge& operator=(const MediaSubBridge&) = delete;

    bool start_vlc_udp_listener(uint16_t port = 19634);
    void stop();

    // Query direct subtitle text for known media players ("mpv" or "vlc")
    [[nodiscard]] SubtitleHit query_for_process(const std::string& process_stem) const;

    // Direct MPV IPC probe (queries Windows named pipes)
    [[nodiscard]] static SubtitleHit query_mpv_ipc();

    // Latest cached VLC subtitle (valid if received within max_age_ms)
    [[nodiscard]] SubtitleHit get_cached_vlc_subtitle(int64_t max_age_ms = 12000) const;

private:
    void vlc_listener_loop(uint16_t port);

    std::atomic<bool> running_{false};
    std::thread listener_thread_;
    mutable std::mutex vlc_mu_;
    std::string vlc_text_;
    std::chrono::steady_clock::time_point vlc_updated_{};
    bool vlc_has_text_ = false;
};

} // namespace yomi::media
