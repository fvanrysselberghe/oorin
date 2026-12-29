#pragma once

#include "asr.h"
#include "sink.h"
#include "types.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace oorin::stt {

struct EngineConfig {
  std::string session_id;
  std::string language = "nl";
  BalloonConfig balloon;
  bool inline_execution = false;
  int order_hold_ms = 100;

  // When order_hold_ms is zero, flush after every published balloon. Set
  // false in inline tests/replays that drive flush() themselves.
  bool flush_on_publish = true;

  // Per-stream audio queue cap. 30 s at the stream's sample rate.
  int max_queued_seconds = 30;

  // Maximum silence inserted for a missing fragment.
  int max_gap_fill_ms = 10000;
};

class Engine {
public:
  Engine(EngineConfig config, std::shared_ptr<ITranscriber> transcriber,
         std::shared_ptr<IBalloonSink> sink);
  ~Engine();

  Engine(const Engine &) = delete;
  Engine &operator=(const Engine &) = delete;

  void start();
  void stop();

  // Throws std::runtime_error on duplicate keys or invalid formats.
  void start_stream(const StreamInfo &info);

  // `first_frame` is relative to the stream start. A forward gap is filled
  // with silence; a backward or too-large gap throws.
  void push_audio(const std::string &stream_key,
                  const float *interleaved_samples, std::size_t frame_count,
                  std::int64_t first_frame);
  void push_audio(const std::string &stream_key,
                  std::vector<float> interleaved_samples,
                  std::int64_t first_frame);

  void end_stream(const std::string &stream_key);

  // Emits ordered balloon openings now.
  void flush();

  std::size_t active_streams() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace oorin::stt
