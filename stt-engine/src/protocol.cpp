#include "protocol.h"

#include <nlohmann/json.hpp>

#include <cstring>
#include <limits>
#include <string>

namespace oorin::stt {
namespace {

using json = nlohmann::json;

constexpr char kMagic[4] = {'O', 'R', 'S', 'T'};

void put_u16(std::vector<std::uint8_t> &out, std::uint16_t value) {
  out.push_back(static_cast<std::uint8_t>(value & 0xffu));
  out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
}

void put_u32(std::vector<std::uint8_t> &out, std::uint32_t value) {
  for (int index = 0; index < 4; ++index) {
    out.push_back(static_cast<std::uint8_t>((value >> (index * 8)) & 0xffu));
  }
}

void put_u64(std::vector<std::uint8_t> &out, std::uint64_t value) {
  for (int index = 0; index < 8; ++index) {
    out.push_back(static_cast<std::uint8_t>((value >> (index * 8)) & 0xffu));
  }
}

std::uint16_t read_u16(const std::uint8_t *data) {
  return static_cast<std::uint16_t>(data[0]) |
         static_cast<std::uint16_t>(static_cast<std::uint16_t>(data[1]) << 8);
}

std::uint32_t read_u32(const std::uint8_t *data) {
  std::uint32_t value = 0;
  for (int index = 0; index < 4; ++index) {
    value |= static_cast<std::uint32_t>(data[index]) << (index * 8);
  }
  return value;
}

std::uint64_t read_u64(const std::uint8_t *data) {
  std::uint64_t value = 0;
  for (int index = 0; index < 8; ++index) {
    value |= static_cast<std::uint64_t>(data[index]) << (index * 8);
  }
  return value;
}

std::vector<std::uint8_t> json_payload(const json &value) {
  const std::string text = value.dump();
  return std::vector<std::uint8_t>(text.begin(), text.end());
}

bool parse_json(const std::vector<std::uint8_t> &payload, json &out,
                std::string &error) {
  try {
    out = json::parse(payload.begin(), payload.end());
    if (!out.is_object()) {
      error = "payload is not a JSON object";
      return false;
    }
    return true;
  } catch (const std::exception &exception) {
    error = std::string("invalid JSON: ") + exception.what();
    return false;
  }
}

bool require_string(const json &value, const char *key, std::string &out,
                    std::string &error) {
  const auto iterator = value.find(key);
  if (iterator == value.end() || !iterator->is_string()) {
    error = std::string("missing string field '") + key + "'";
    return false;
  }
  out = iterator->get<std::string>();
  return true;
}

bool optional_string(const json &value, const char *key, std::string &out,
                     std::string &error) {
  const auto iterator = value.find(key);
  if (iterator == value.end() || iterator->is_null()) {
    out.clear();
    return true;
  }
  if (!iterator->is_string()) {
    error = std::string("field '") + key + "' must be a string";
    return false;
  }
  out = iterator->get<std::string>();
  return true;
}

bool require_integer(const json &value, const char *key, std::int64_t &out,
                     std::string &error) {
  const auto iterator = value.find(key);
  if (iterator == value.end() || !iterator->is_number_integer()) {
    error = std::string("missing integer field '") + key + "'";
    return false;
  }
  out = iterator->get<std::int64_t>();
  return true;
}

} // namespace

std::vector<std::uint8_t>
encode_frame(FrameType type, const std::vector<std::uint8_t> &payload) {
  std::vector<std::uint8_t> frame;
  frame.reserve(kFrameHeaderSize + payload.size());
  frame.insert(frame.end(), kMagic, kMagic + 4);
  put_u16(frame, kProtocolVersion);
  frame.push_back(static_cast<std::uint8_t>(type));
  frame.push_back(0);
  put_u32(frame, static_cast<std::uint32_t>(payload.size()));
  frame.insert(frame.end(), payload.begin(), payload.end());
  return frame;
}

void FrameReader::append(const void *data, std::size_t size) {
  if (failed() || size == 0) {
    return;
  }
  if (offset_ > 0 && offset_ == buffer_.size()) {
    buffer_.clear();
    offset_ = 0;
  } else if (offset_ > 4096 && offset_ * 2 > buffer_.size()) {
    buffer_.erase(buffer_.begin(),
                  buffer_.begin() + static_cast<std::ptrdiff_t>(offset_));
    offset_ = 0;
  }
  const auto *bytes = static_cast<const std::uint8_t *>(data);
  buffer_.insert(buffer_.end(), bytes, bytes + size);
}

bool FrameReader::next(Frame &frame) {
  if (failed()) {
    return false;
  }
  const std::size_t available = buffer_.size() - offset_;
  if (available < kFrameHeaderSize) {
    return false;
  }

  const std::uint8_t *header = buffer_.data() + offset_;
  if (std::memcmp(header, kMagic, 4) != 0) {
    fail("bad frame magic");
    return false;
  }
  const std::uint16_t version = read_u16(header + 4);
  if (version != kProtocolVersion) {
    fail("unsupported protocol version " + std::to_string(version));
    return false;
  }
  const std::uint8_t type_value = header[6];
  if (type_value < static_cast<std::uint8_t>(FrameType::hello) ||
      type_value > static_cast<std::uint8_t>(FrameType::error)) {
    fail("unknown frame type " + std::to_string(type_value));
    return false;
  }
  const std::uint32_t length = read_u32(header + 8);
  if (length > kMaxFramePayload) {
    fail("frame payload too large: " + std::to_string(length));
    return false;
  }
  if (available < kFrameHeaderSize + length) {
    return false;
  }

  frame.type = static_cast<FrameType>(type_value);
  frame.payload.assign(
      buffer_.begin() + static_cast<std::ptrdiff_t>(offset_ + kFrameHeaderSize),
      buffer_.begin() +
          static_cast<std::ptrdiff_t>(offset_ + kFrameHeaderSize + length));
  offset_ += kFrameHeaderSize + length;
  return true;
}

void FrameReader::reset() noexcept {
  buffer_.clear();
  offset_ = 0;
  error_.clear();
}

bool FrameReader::fail(std::string message) {
  if (error_.empty()) {
    error_ = std::move(message);
  }
  return false;
}

std::vector<std::uint8_t> make_hello(const std::string &client,
                                     const std::string &client_version) {
  json value = json::object();
  value["type"] = "hello";
  value["protocol"] = "orst/1";
  value["client"] = client;
  value["client_version"] = client_version;
  return json_payload(value);
}

std::vector<std::uint8_t> make_stream_start(const StreamStartMessage &message) {
  json value = json::object();
  value["type"] = "stream_start";
  value["stream_id"] = message.stream_id;
  value["speaker"] =
      json{{"id", message.speaker.id}, {"name", message.speaker.name}};
  value["format"] = json{{"sample_rate", message.format.sample_rate},
                         {"channels", message.format.channels},
                         {"sample_format", "f32"}};
  value["start_time_ms"] = message.start_time.unix_ms;
  return json_payload(value);
}

std::vector<std::uint8_t> make_stream_end(const StreamEndMessage &message) {
  json value = json::object();
  value["type"] = "stream_end";
  value["stream_id"] = message.stream_id;
  if (message.end_time.has_value()) {
    value["end_time_ms"] = message.end_time->unix_ms;
  }
  return json_payload(value);
}

std::vector<std::uint8_t> make_ack(const std::string &detail) {
  json value = json::object();
  value["type"] = "ack";
  if (!detail.empty()) {
    value["detail"] = detail;
  }
  return json_payload(value);
}

std::vector<std::uint8_t> make_error(const std::string &message) {
  json value = json::object();
  value["type"] = "error";
  value["message"] = message;
  return json_payload(value);
}

std::vector<std::uint8_t> make_audio(const AudioChunkMessage &message) {
  std::vector<std::uint8_t> payload;
  payload.reserve(16 + message.samples.size() * sizeof(float));
  put_u32(payload, message.stream_id);
  put_u64(payload, message.first_frame);
  put_u32(payload, message.frame_count);
  if (!message.samples.empty()) {
    const auto *bytes =
        reinterpret_cast<const std::uint8_t *>(message.samples.data());
    payload.insert(payload.end(), bytes,
                   bytes + message.samples.size() * sizeof(float));
  }
  return payload;
}

bool parse_hello(const std::vector<std::uint8_t> &payload, HelloMessage &out,
                 std::string &error) {
  json value;
  if (!parse_json(payload, value, error)) {
    return false;
  }
  if (!require_string(value, "protocol", out.protocol, error)) {
    return false;
  }
  if (out.protocol != "orst/1") {
    error = "unsupported hello protocol '" + out.protocol + "'";
    return false;
  }
  if (!optional_string(value, "client", out.client, error)) {
    return false;
  }
  if (!optional_string(value, "client_version", out.client_version, error)) {
    return false;
  }
  return true;
}

bool parse_stream_start(const std::vector<std::uint8_t> &payload,
                        StreamStartMessage &out, std::string &error) {
  json value;
  if (!parse_json(payload, value, error)) {
    return false;
  }

  std::int64_t stream_id = 0;
  if (!require_integer(value, "stream_id", stream_id, error)) {
    return false;
  }
  if (stream_id <= 0 || stream_id > std::numeric_limits<std::uint32_t>::max()) {
    error = "stream_id is out of range";
    return false;
  }
  out.stream_id = static_cast<std::uint32_t>(stream_id);

  const auto speaker = value.find("speaker");
  if (speaker == value.end() || !speaker->is_object()) {
    error = "missing speaker object";
    return false;
  }
  if (!require_string(*speaker, "id", out.speaker.id, error)) {
    return false;
  }
  if (!optional_string(*speaker, "name", out.speaker.name, error)) {
    return false;
  }

  const auto format = value.find("format");
  if (format == value.end() || !format->is_object()) {
    error = "missing format object";
    return false;
  }
  std::int64_t sample_rate = 0;
  std::int64_t channels = 0;
  if (!require_integer(*format, "sample_rate", sample_rate, error)) {
    return false;
  }
  if (!require_integer(*format, "channels", channels, error)) {
    return false;
  }
  if (sample_rate < 1000 || sample_rate > 384000) {
    error = "sample_rate is out of range";
    return false;
  }
  if (channels < 1 || channels > 8) {
    error = "channels is out of range";
    return false;
  }
  out.format.sample_rate = static_cast<int>(sample_rate);
  out.format.channels = static_cast<int>(channels);

  std::string sample_format = "f32";
  if (!optional_string(*format, "sample_format", sample_format, error)) {
    return false;
  }
  if (sample_format != "f32") {
    error = "unsupported sample_format '" + sample_format + "' (only f32)";
    return false;
  }

  std::int64_t start_time = 0;
  if (!require_integer(value, "start_time_ms", start_time, error)) {
    return false;
  }
  out.start_time.unix_ms = start_time;
  return true;
}

bool parse_stream_end(const std::vector<std::uint8_t> &payload,
                      StreamEndMessage &out, std::string &error) {
  json value;
  if (!parse_json(payload, value, error)) {
    return false;
  }
  std::int64_t stream_id = 0;
  if (!require_integer(value, "stream_id", stream_id, error)) {
    return false;
  }
  if (stream_id <= 0 || stream_id > std::numeric_limits<std::uint32_t>::max()) {
    error = "stream_id is out of range";
    return false;
  }
  out.stream_id = static_cast<std::uint32_t>(stream_id);
  out.end_time.reset();
  const auto iterator = value.find("end_time_ms");
  if (iterator != value.end() && !iterator->is_null()) {
    if (!iterator->is_number_integer()) {
      error = "end_time_ms must be an integer";
      return false;
    }
    out.end_time = Timestamp{iterator->get<std::int64_t>()};
  }
  return true;
}

bool parse_audio(const std::vector<std::uint8_t> &payload, int channels,
                 AudioChunkMessage &out, std::string &error) {
  if (channels <= 0) {
    error = "invalid stream channel count";
    return false;
  }
  if (payload.size() < 16) {
    error = "audio payload is too short";
    return false;
  }
  out.stream_id = read_u32(payload.data());
  out.first_frame = read_u64(payload.data() + 4);
  out.frame_count = read_u32(payload.data() + 12);
  if (out.frame_count == 0) {
    error = "audio frame_count must be positive";
    return false;
  }

  const std::uint64_t expected =
      16ull + static_cast<std::uint64_t>(out.frame_count) *
                  static_cast<std::uint64_t>(channels) * sizeof(float);
  if (expected != payload.size()) {
    error = "audio payload size does not match frame_count";
    return false;
  }

  const std::size_t sample_count = static_cast<std::size_t>(out.frame_count) *
                                   static_cast<std::size_t>(channels);
  out.samples.resize(sample_count);
  std::memcpy(out.samples.data(), payload.data() + 16,
              sample_count * sizeof(float));
  return true;
}

std::string frame_type_name(FrameType type) {
  switch (type) {
  case FrameType::hello:
    return "hello";
  case FrameType::stream_start:
    return "stream_start";
  case FrameType::audio:
    return "audio";
  case FrameType::stream_end:
    return "stream_end";
  case FrameType::bye:
    return "bye";
  case FrameType::ack:
    return "ack";
  case FrameType::error:
    return "error";
  }
  return "unknown";
}

} // namespace oorin::stt
