#pragma once

#include "types.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace oorin::stt {

class ITranscriptionSession {
public:
  virtual ~ITranscriptionSession() = default;

  // Interleaved float PCM. `first_frame` is relative to the stream start and
  // is the position of the first frame in this block. Implementations must
  // keep the stream's sample rate and channel count constant.
  virtual void push_audio(const float *samples, std::size_t frame_count,
                          std::int64_t first_frame) = 0;

  // Flush remaining audio and publish a final update. Must be idempotent.
  virtual void finish() = 0;
};

using AsrUpdateCallback = std::function<void(const AsrUpdate &)>;

class ITranscriber {
public:
  virtual ~ITranscriber() = default;

  virtual std::unique_ptr<ITranscriptionSession>
  create(const StreamInfo &stream, AsrUpdateCallback callback) = 0;

  virtual std::string name() const = 0;
};

} // namespace oorin::stt
