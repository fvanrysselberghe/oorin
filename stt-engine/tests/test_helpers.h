#pragma once

#include "sink.h"
#include "types.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace oorin::stt::test {

class TempDir {
public:
  TempDir() {
    static std::uint64_t counter = 0;
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("oorin-stt-" + std::to_string(stamp) + "-" +
             std::to_string(++counter));
    std::filesystem::create_directories(path_);
  }

  ~TempDir() {
    std::error_code error;
    std::filesystem::remove_all(path_, error);
  }

  const std::filesystem::path &path() const { return path_; }

  std::filesystem::path file(const std::string &name) const {
    return path_ / name;
  }

private:
  std::filesystem::path path_;
};

inline void append_u16(std::vector<std::uint8_t> &out, std::uint16_t value) {
  out.push_back(static_cast<std::uint8_t>(value & 0xffu));
  out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
}

inline void append_u32(std::vector<std::uint8_t> &out, std::uint32_t value) {
  for (int index = 0; index < 4; ++index) {
    out.push_back(static_cast<std::uint8_t>((value >> (index * 8)) & 0xffu));
  }
}

inline std::vector<std::uint8_t> make_wav(int sample_rate, int channels,
                                          const std::vector<float> &samples,
                                          bool float32 = false) {
  const std::uint16_t bits = float32 ? 32 : 16;
  const std::uint16_t format = float32 ? 3 : 1;
  const std::uint16_t block_align =
      static_cast<std::uint16_t>(channels * bits / 8);
  const std::uint32_t byte_rate =
      static_cast<std::uint32_t>(sample_rate) * block_align;
  const std::uint32_t data_size =
      static_cast<std::uint32_t>(samples.size() * (bits / 8));

  std::vector<std::uint8_t> out;
  out.reserve(44 + data_size);
  const char riff[] = {'R', 'I', 'F', 'F'};
  out.insert(out.end(), riff, riff + 4);
  append_u32(out, 36 + data_size);
  const char wave[] = {'W', 'A', 'V', 'E'};
  out.insert(out.end(), wave, wave + 4);
  const char fmt[] = {'f', 'm', 't', ' '};
  out.insert(out.end(), fmt, fmt + 4);
  append_u32(out, 16);
  append_u16(out, format);
  append_u16(out, static_cast<std::uint16_t>(channels));
  append_u32(out, static_cast<std::uint32_t>(sample_rate));
  append_u32(out, byte_rate);
  append_u16(out, block_align);
  append_u16(out, bits);
  const char data[] = {'d', 'a', 't', 'a'};
  out.insert(out.end(), data, data + 4);
  append_u32(out, data_size);

  for (float sample : samples) {
    if (float32) {
      std::uint32_t raw = 0;
      std::memcpy(&raw, &sample, sizeof(raw));
      append_u32(out, raw);
    } else {
      const float clamped = std::max(-1.0f, std::min(1.0f, sample));
      const auto value = static_cast<std::int16_t>(clamped * 32767.0f);
      append_u16(out, static_cast<std::uint16_t>(value));
    }
  }
  return out;
}

inline void write_file(const std::filesystem::path &path,
                       const std::vector<std::uint8_t> &bytes) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    throw std::runtime_error("cannot write " + path.string());
  }
  output.write(reinterpret_cast<const char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
}

inline void write_text(const std::filesystem::path &path,
                       const std::string &text) {
  write_file(path, std::vector<std::uint8_t>(text.begin(), text.end()));
}

inline std::string read_text(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot read " + path.string());
  }
  return std::string(std::istreambuf_iterator<char>(input),
                     std::istreambuf_iterator<char>());
}

class CollectingSink final : public IBalloonSink {
public:
  void on_session_start(const SessionInfo &session) override {
    const std::lock_guard<std::mutex> lock(mutex_);
    starts_.push_back(session);
    changed_.notify_all();
  }

  void on_balloon(const Balloon &balloon) override {
    const std::lock_guard<std::mutex> lock(mutex_);
    balloons_.push_back(balloon);
    changed_.notify_all();
  }

  void on_session_end(const SessionInfo &session) override {
    const std::lock_guard<std::mutex> lock(mutex_);
    ends_.push_back(session);
    changed_.notify_all();
  }

  std::vector<Balloon> balloons() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return balloons_;
  }

  std::vector<SessionInfo> starts() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return starts_;
  }

  std::vector<SessionInfo> ends() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return ends_;
  }

  std::optional<Balloon> last(const std::string &id) const {
    const std::lock_guard<std::mutex> lock(mutex_);
    for (auto iterator = balloons_.rbegin(); iterator != balloons_.rend();
         ++iterator) {
      if (iterator->id == id) {
        return *iterator;
      }
    }
    return std::nullopt;
  }

  bool wait_for_final(std::size_t minimum,
                      std::chrono::milliseconds timeout) const {
    std::unique_lock<std::mutex> lock(mutex_);
    return changed_.wait_for(lock, timeout, [this, minimum] {
      std::size_t finals = 0;
      for (const auto &balloon : balloons_) {
        if (balloon.final) {
          ++finals;
        }
      }
      return finals >= minimum;
    });
  }

  bool wait_for_balloons(std::size_t minimum,
                         std::chrono::milliseconds timeout) const {
    std::unique_lock<std::mutex> lock(mutex_);
    return changed_.wait_for(
        lock, timeout, [this, minimum] { return balloons_.size() >= minimum; });
  }

private:
  mutable std::mutex mutex_;
  mutable std::condition_variable changed_;
  std::vector<Balloon> balloons_;
  std::vector<SessionInfo> starts_;
  std::vector<SessionInfo> ends_;
};

} // namespace oorin::stt::test
