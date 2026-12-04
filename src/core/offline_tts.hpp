// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace yomi::audio {

// 100% Pure C++23 Offline Japanese TTS Engine (0 MB VRAM, 0 network calls)
// Uses Windows 11 native SAPI5 / Speech_OneCore Japanese voices (Haruka / Ayumi / Ichiro / Sayaka)
// on a dedicated STA COM background worker thread so UI never blocks.
class OfflineTtsEngine {
public:
    OfflineTtsEngine();
    ~OfflineTtsEngine();

    OfflineTtsEngine(const OfflineTtsEngine&) = delete;
    OfflineTtsEngine& operator=(const OfflineTtsEngine&) = delete;

    // Speaks Japanese text asynchronously (cancels any currently playing utterance).
    void speak_async(std::string_view text);

    // Stops any currently playing speech immediately.
    void stop();

    [[nodiscard]] bool is_ready() const { return ready_.load(); }
    [[nodiscard]] std::string active_voice_name() const;

private:
    void worker_loop();

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::string pending_text_;
    bool has_pending_ = false;
    bool stop_requested_ = false;
    std::atomic<bool> running_{true};
    std::atomic<bool> ready_{false};
    std::string voice_name_;
    std::thread worker_;
};

} // namespace yomi::audio
