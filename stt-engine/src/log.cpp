#include "log.h"

#include "types.h"

#include <chrono>
#include <cstdio>
#include <iostream>

namespace oorin::stt {

Logger &Logger::instance() {
  static Logger logger;
  return logger;
}

void Logger::set_level(LogLevel level) noexcept {
  level_.store(level, std::memory_order_release);
}

LogLevel Logger::level() const noexcept {
  return level_.load(std::memory_order_acquire);
}

void Logger::log(LogLevel level, std::string_view message) {
  if (static_cast<int>(level) <
      static_cast<int>(level_.load(std::memory_order_relaxed))) {
    return;
  }

  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  const std::string stamp = format_iso8601(Timestamp{now});

  const std::lock_guard<std::mutex> lock(mutex_);
  std::cerr << stamp << " [" << to_string(level) << "] " << message << '\n';
  std::cerr.flush();
}

bool parse_log_level(std::string_view value, LogLevel &out) noexcept {
  if (value == "debug") {
    out = LogLevel::debug;
    return true;
  }
  if (value == "info") {
    out = LogLevel::info;
    return true;
  }
  if (value == "warn" || value == "warning") {
    out = LogLevel::warn;
    return true;
  }
  if (value == "error") {
    out = LogLevel::error;
    return true;
  }
  return false;
}

std::string_view to_string(LogLevel level) noexcept {
  switch (level) {
  case LogLevel::debug:
    return "debug";
  case LogLevel::info:
    return "info";
  case LogLevel::warn:
    return "warn";
  case LogLevel::error:
    return "error";
  }
  return "unknown";
}

} // namespace oorin::stt
