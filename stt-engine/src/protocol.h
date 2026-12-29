#pragma once

#include "types.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace oorin::stt {

// Inbound wire protocol. Every frame is:
//   magic "ORST" (4), version u16, type u8, flags u8, payload length u32 (LE)
// followed by the payload.
inline constexpr std::uint16_t kProtocolVersion = 1;
inline constexpr std::size_t kFrameHeaderSize = 12;
inline constexpr std::size_t kMaxFramePayload = 4u * 1024u * 1024u;

enum class FrameType : std::uint8_t {
  hello = 1,
  stream_start = 2,
  audio = 3,
  stream_end = 4,
  bye = 5,
  ack = 6,
  error = 7,
};

struct Frame {
  FrameType type = FrameType::bye;
  std::vector<std::uint8_t> payload;
};

std::vector<std::uint8_t>
encode_frame(FrameType type, const std::vector<std::uint8_t> &payload);

// Incremental reader. `append` buffers bytes; `next` extracts one complete
// frame at a time. `error` is set when the stream is unrecoverable.
class FrameReader {
public:
  void append(const void *data, std::size_t size);
  bool next(Frame &frame);
  const std::string &error() const noexcept { return error_; }
  bool failed() const noexcept { return !error_.empty(); }
  void reset() noexcept;

private:
  bool fail(std::string message);
  std::vector<std::uint8_t> buffer_;
  std::size_t offset_ = 0;
  std::string error_;
};

struct HelloMessage {
  std::string protocol;
  std::string client;
  std::string client_version;
};

struct StreamStartMessage {
  std::uint32_t stream_id = 0;
  Speaker speaker;
  StreamFormat format;
  Timestamp start_time;
};

struct StreamEndMessage {
  std::uint32_t stream_id = 0;
  std::optional<Timestamp> end_time;
};

struct AudioChunkMessage {
  std::uint32_t stream_id = 0;
  std::uint64_t first_frame = 0;
  std::uint32_t frame_count = 0;
  std::vector<float> samples;
};

std::vector<std::uint8_t> make_hello(const std::string &client,
                                     const std::string &client_version);
std::vector<std::uint8_t> make_stream_start(const StreamStartMessage &message);
std::vector<std::uint8_t> make_stream_end(const StreamEndMessage &message);
std::vector<std::uint8_t> make_audio(const AudioChunkMessage &message);
std::vector<std::uint8_t> make_ack(const std::string &detail);
std::vector<std::uint8_t> make_error(const std::string &message);

bool parse_hello(const std::vector<std::uint8_t> &payload, HelloMessage &out,
                 std::string &error);
bool parse_stream_start(const std::vector<std::uint8_t> &payload,
                        StreamStartMessage &out, std::string &error);
bool parse_stream_end(const std::vector<std::uint8_t> &payload,
                      StreamEndMessage &out, std::string &error);
bool parse_audio(const std::vector<std::uint8_t> &payload, int channels,
                 AudioChunkMessage &out, std::string &error);

std::string frame_type_name(FrameType type);

} // namespace oorin::stt
