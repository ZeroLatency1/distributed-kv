// include/common/logger.hpp
//
// Minimal structured logger.
//
// Design goals for Stage 0/1:
//   - Thread-safe: all log calls are serialised with a mutex.
//   - Simple text format: ISO-8601 timestamp | level | component | message.
//   - std::format-style interface so we can use {} placeholders.
//   - No third-party dependencies.
//
// In later stages this will grow to emit JSON/structured log records with
// fields like node_id, term, role, request_id, log_index, commit_index.

#pragma once

#include <chrono>
#include <ctime>
#include <format>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>

namespace kv {

// Log severity levels — ordered so numeric comparisons work.
enum class LogLevel { DEBUG = 0, INFO, WARN, ERROR };

class Logger {
public:
    explicit Logger(std::string component, LogLevel min_level = LogLevel::DEBUG)
        : component_{std::move(component)}, min_level_{min_level} {}

    // Variadic template wrappers that call std::format then write one record.
    template<typename... Args>
    void debug(std::format_string<Args...> fmt, Args&&... args) {
        log(LogLevel::DEBUG, std::format(fmt, std::forward<Args>(args)...));
    }

    template<typename... Args>
    void info(std::format_string<Args...> fmt, Args&&... args) {
        log(LogLevel::INFO, std::format(fmt, std::forward<Args>(args)...));
    }

    template<typename... Args>
    void warn(std::format_string<Args...> fmt, Args&&... args) {
        log(LogLevel::WARN, std::format(fmt, std::forward<Args>(args)...));
    }

    template<typename... Args>
    void error(std::format_string<Args...> fmt, Args&&... args) {
        log(LogLevel::ERROR, std::format(fmt, std::forward<Args>(args)...));
    }

    void set_level(LogLevel lvl) {
        std::lock_guard lk{mu_};
        min_level_ = lvl;
    }

private:
    std::string component_;
    LogLevel    min_level_;
    std::mutex  mu_;           // serialises concurrent writes to std::cerr

    static std::string_view level_str(LogLevel lvl) {
        switch (lvl) {
            case LogLevel::DEBUG: return "DEBUG";
            case LogLevel::INFO:  return "INFO ";
            case LogLevel::WARN:  return "WARN ";
            case LogLevel::ERROR: return "ERROR";
        }
        return "?????";
    }

    // ISO-8601 UTC timestamp, e.g. "2024-11-01T12:34:56Z"
    static std::string now_str() {
        using namespace std::chrono;
        auto tp  = system_clock::now();
        auto tt  = system_clock::to_time_t(tp);
        std::tm tm{};
        gmtime_r(&tt, &tm);          // POSIX; safe on Linux
        char buf[32];
        std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
        return buf;
    }

    void log(LogLevel lvl, const std::string& msg) {
        if (lvl < min_level_) return;
        std::lock_guard lk{mu_};
        // Format: TIMESTAMP | LEVEL | COMPONENT | MESSAGE
        std::cerr << now_str()
                  << " | " << level_str(lvl)
                  << " | " << component_
                  << " | " << msg
                  << '\n';
    }
};

} // namespace kv
