#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <string_view>

namespace oorin::stt {

enum class LogLevel { debug = 0, info = 1, warn = 2, error = 3 };

class Logger {
public:
    static Logger & instance();

    void set_level(LogLevel level) noexcept;
    LogLevel level() const noexcept;

    void log(LogLevel level, std::string_view message);

    // Convenience helpers; they do not evaluate the message when the level is
    // disabled only for the cheap overloads.
    void debug(std::string_view message) { log(LogLevel::debug, message); }
    void info(std::string_view message) { log(LogLevel::info, message); }
    void warn(std::string_view message) { log(LogLevel::warn, message); }
    void error(std::string_view message) { log(LogLevel::error, message); }

private:
    Logger() = default;
    std::atomic<LogLevel> level_{LogLevel::info};
    std::mutex mutex_;
};

bool parse_log_level(std::string_view value, LogLevel & out) noexcept;
std::string_view to_string(LogLevel level) noexcept;

} // namespace oorin::stt
