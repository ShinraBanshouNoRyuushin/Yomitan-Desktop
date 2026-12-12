// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace yomi::log {

enum class Level { TRACE, DEBUG, INFO, WARN, ERR };

class TraceLogger {
public:
    static TraceLogger& instance();

    void init(const std::filesystem::path& data_dir);
    void log(Level lvl, std::string_view subsystem, std::string_view message);
    void log_io(std::string_view op, std::string_view target, size_t bytes, std::string_view detail = "");
    void set_listener(std::function<void(const std::string&)> cb);
    void clear_memory_buffer();

    [[nodiscard]] std::vector<std::string> recent_lines(size_t max_lines = 500) const;
    [[nodiscard]] std::filesystem::path log_file_path() const;
    [[nodiscard]] uint64_t total_events() const;

private:
    TraceLogger() = default;
    mutable std::mutex mu_;
    std::filesystem::path log_path_;
    std::ofstream file_;
    std::deque<std::string> ring_;
    std::function<void(const std::string&)> listener_;
    uint64_t total_events_ = 0;
};

#define YOMI_TRACE(sub, msg) ::yomi::log::TraceLogger::instance().log(::yomi::log::Level::TRACE, (sub), (msg))
#define YOMI_INFO(sub, msg)  ::yomi::log::TraceLogger::instance().log(::yomi::log::Level::INFO,  (sub), (msg))
#define YOMI_WARN(sub, msg)  ::yomi::log::TraceLogger::instance().log(::yomi::log::Level::WARN,  (sub), (msg))
#define YOMI_ERR(sub, msg)   ::yomi::log::TraceLogger::instance().log(::yomi::log::Level::ERR,   (sub), (msg))
#define YOMI_IO(op, tgt, bytes, det) ::yomi::log::TraceLogger::instance().log_io((op), (tgt), (bytes), (det))

} // namespace yomi::log
