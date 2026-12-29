#include "protocol.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace oorin::stt {

TEST(ProtocolTest, HelloRoundTrip) {
  const auto payload = make_hello("mumble-plugin", "0.1.0");
  const auto frame = encode_frame(FrameType::hello, payload);
  FrameReader reader;
  reader.append(frame.data(), frame.size());

  Frame decoded;
  ASSERT_TRUE(reader.next(decoded));
  EXPECT_EQ(decoded.type, FrameType::hello);

  HelloMessage hello;
  std::string error;
  ASSERT_TRUE(parse_hello(decoded.payload, hello, error)) << error;
  EXPECT_EQ(hello.protocol, "orst/1");
  EXPECT_EQ(hello.client, "mumble-plugin");
  EXPECT_EQ(hello.client_version, "0.1.0");
}

TEST(ProtocolTest, ReadsFramesSplitAcrossAppends) {
  const auto first = encode_frame(FrameType::hello, make_hello("a", "b"));
  const auto second = encode_frame(FrameType::bye, make_hello("a", "b"));

  std::vector<std::uint8_t> combined = first;
  combined.insert(combined.end(), second.begin(), second.end());

  FrameReader reader;
  Frame frame;
  std::vector<FrameType> types;
  for (std::size_t index = 0; index < combined.size(); ++index) {
    reader.append(&combined[index], 1);
    while (reader.next(frame)) {
      types.push_back(frame.type);
    }
  }
  ASSERT_EQ(types.size(), 2u);
  EXPECT_EQ(types[0], FrameType::hello);
  EXPECT_EQ(types[1], FrameType::bye);
  EXPECT_FALSE(reader.failed());
}

TEST(ProtocolTest, RejectsBadMagic) {
  std::vector<std::uint8_t> bytes = {'B', 'A', 'D', '!', 1, 0,
                                     1,   0,   0,   0,   0, 0};
  FrameReader reader;
  reader.append(bytes.data(), bytes.size());
  Frame frame;
  EXPECT_FALSE(reader.next(frame));
  EXPECT_FALSE(reader.error().empty());
}

TEST(ProtocolTest, RejectsWrongProtocolVersion) {
  std::vector<std::uint8_t> bytes = {'O', 'R', 'S', 'T', 2, 0,
                                     1,   0,   0,   0,   0, 0};
  FrameReader reader;
  reader.append(bytes.data(), bytes.size());
  Frame frame;
  EXPECT_FALSE(reader.next(frame));
  EXPECT_NE(reader.error().find("version"), std::string::npos);
}

TEST(ProtocolTest, StreamEndRoundTrip) {
  StreamEndMessage message;
  message.stream_id = 9;
  message.end_time = Timestamp{1767225601000};

  StreamEndMessage decoded;
  std::string error;
  ASSERT_TRUE(parse_stream_end(make_stream_end(message), decoded, error))
      << error;
  EXPECT_EQ(decoded.stream_id, 9u);
  ASSERT_TRUE(decoded.end_time.has_value());
  EXPECT_EQ(decoded.end_time->unix_ms, 1767225601000);
}

TEST(ProtocolTest, RejectsOversizedPayload) {
  std::vector<std::uint8_t> bytes = {'O', 'R', 'S', 'T', 1, 0, 1, 0};
  const std::uint32_t too_large = 5u * 1024u * 1024u;
  for (int index = 0; index < 4; ++index) {
    bytes.push_back(
        static_cast<std::uint8_t>((too_large >> (index * 8)) & 0xffu));
  }
  FrameReader reader;
  reader.append(bytes.data(), bytes.size());
  Frame frame;
  EXPECT_FALSE(reader.next(frame));
  EXPECT_NE(reader.error().find("too large"), std::string::npos);
}

TEST(ProtocolTest, AudioRoundTrip) {
  AudioChunkMessage message;
  message.stream_id = 7;
  message.first_frame = 480;
  message.frame_count = 2;
  message.samples = {0.0f, 0.5f, -0.5f, 1.0f}; // stereo, two frames

  const auto payload = make_audio(message);
  AudioChunkMessage decoded;
  std::string error;
  ASSERT_TRUE(parse_audio(payload, 2, decoded, error)) << error;
  EXPECT_EQ(decoded.stream_id, 7u);
  EXPECT_EQ(decoded.first_frame, 480u);
  EXPECT_EQ(decoded.frame_count, 2u);
  ASSERT_EQ(decoded.samples.size(), 4u);
  EXPECT_FLOAT_EQ(decoded.samples[1], 0.5f);
  EXPECT_FLOAT_EQ(decoded.samples[2], -0.5f);
}

TEST(ProtocolTest, RejectsAudioWithWrongSize) {
  AudioChunkMessage message;
  message.stream_id = 1;
  message.frame_count = 2;
  message.samples = {0.0f, 0.0f};
  const auto payload = make_audio(message);
  AudioChunkMessage decoded;
  std::string error;
  EXPECT_FALSE(parse_audio(payload, 2, decoded, error));
}

TEST(ProtocolTest, StreamStartRoundTrip) {
  StreamStartMessage message;
  message.stream_id = 3;
  message.speaker.id = "mumble:42";
  message.speaker.name = "Alice";
  message.format.sample_rate = 48000;
  message.format.channels = 1;
  message.start_time = Timestamp{1767225600123};

  StreamStartMessage decoded;
  std::string error;
  ASSERT_TRUE(parse_stream_start(make_stream_start(message), decoded, error))
      << error;
  EXPECT_EQ(decoded.stream_id, 3u);
  EXPECT_EQ(decoded.speaker.id, "mumble:42");
  EXPECT_EQ(decoded.speaker.name, "Alice");
  EXPECT_EQ(decoded.format.sample_rate, 48000);
  EXPECT_EQ(decoded.format.channels, 1);
  EXPECT_EQ(decoded.start_time.unix_ms, 1767225600123);
}

TEST(ProtocolTest, RejectsUnknownStreamId) {
  StreamStartMessage message;
  message.stream_id = 0;
  message.speaker.id = "a";
  message.format.sample_rate = 16000;
  message.format.channels = 1;
  message.start_time = Timestamp{0};

  StreamStartMessage decoded;
  std::string error;
  EXPECT_FALSE(parse_stream_start(make_stream_start(message), decoded, error));
}

TEST(ProtocolTest, FrameTypeNames) {
  EXPECT_EQ(frame_type_name(FrameType::audio), "audio");
  EXPECT_EQ(frame_type_name(FrameType::stream_end), "stream_end");
}

} // namespace oorin::stt
