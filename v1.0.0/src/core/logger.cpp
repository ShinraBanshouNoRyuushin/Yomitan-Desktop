// SPDX-License-Identifier: GPL-3.0-or-later
#include "logger.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <thread>

namespace yomi::log {

namespace {
const char* level_str(Level lvl) {
    switch (lvl) {
        case Level::TRACE: return "TRACE";
        case Level::DEBUG: return "DEBUG";
        case Level::INFO:  return "INFO ";
        case Level::WARN:  return "WARN ";
        case Level::ERR:   return "ERROR";
    }
    return "TRACE";
}

std::string timestamp_us() {
    using namespace std::chrono;
    auto now = system_clock::now();
    auto us = duration_cast<microseconds>(now.time_since_epoch()).count() % 1000000;
    std::time_t tt = system_clock::to_time_t(now);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &tt);
#else
    localtime_r(&tt, &tm_buf);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm_buf, "%Y-%m-%d %H:%M:%S")
        << '.' << std::setw(6) << std::setfill('0') << us;
    return oss.str();
}
} // namespace

TraceLogger& TraceLogger::instance() {
    static TraceLogger inst;
    return inst;
}

void TraceLogger::init(const std::filesystem::path& data_dir) {
    std::lock_guard lock(mu_);
    std::error_code ec;
    std::filesystem::create_directories(data_dir, ec);
    log_path_ = data_dir / "YomiTanDesktop_trace.log";
    if (file_.is_open()) file_.close();
    file_.open(log_path_, std::ios::app);
    // Log initialization immediately
    auto tid = std::hash<std::thread::id>{}(std::this_thread::get_id()) & 0xFFFF;
    std::ostringstream oss;
    oss << "[" << timestamp_us() << "] [INFO ] [TID:" << std::hex << std::setw(4) << std::setfill('0') << tid
        << std::dec << "] [LOGGER] Centralized microsecond TRACE logger initialized -> " << log_path_.string();
    std::string line = oss.str();
    if (file_.is_open()) {
        file_ << line << "\n";
        file_.flush();
    }
    ring_.push_back(line);
    ++total_events_;
}

void TraceLogger::log(Level lvl, std::string_view subsystem, std::string_view message) {
    std::function<void(const std::string&)> cb_copy;
    std::string line;
    {
        std::lock_guard lock(mu_);
        auto tid = std::hash<std::thread::id>{}(std::this_thread::get_id()) & 0xFFFF;
        std::ostringstream oss;
        oss << "[" << timestamp_us() << "] [" << level_str(lvl) << "] [TID:"
            << std::hex << std::setw(4) << std::setfill('0') << tid << std::dec
            << "] [" << subsystem << "] " << message;
        line = oss.str();
        if (file_.is_open()) {
            file_ << line << "\n";
            file_.flush();
        }
        ring_.push_back(line);
        if (ring_.size() > 2000) ring_.pop_front();
        ++total_events_;
        cb_copy = listener_;
    }
    if (cb_copy) cb_copy(line);
}

void TraceLogger::log_io(std::string_view op, std::string_view target, size_t bytes, std::string_view detail) {
    std::ostringstream oss;
    oss << op << " target=\"" << target << "\" bytes=" << bytes;
    if (!detail.empty()) oss << " " << detail;
    log(Level::TRACE, "IO", oss.str());
}

void TraceLogger::set_listener(std::function<void(const std::string&)> cb) {
    std::lock_guard lock(mu_);
    listener_ = std::move(cb);
}

void TraceLogger::clear_memory_buffer() {
    std::lock_guard lock(mu_);
    ring_.clear();
}

std::vector<std::string> TraceLogger::recent_lines(size_t max_lines) const {
    std::lock_guard lock(mu_);
    size_t start = ring_.size() > max_lines ? ring_.size() - max_lines : 0;
    return std::vector<std::string>(ring_.begin() + static_cast<ptrdiff_t>(start), ring_.end());
}

std::filesystem::path TraceLogger::log_file_path() const {
    std::lock_guard lock(mu_);
    return log_path_;
}

uint64_t TraceLogger::total_events() const {
    std::lock_guard lock(mu_);
    return total_events_;
}

} // namespace yomi::log
