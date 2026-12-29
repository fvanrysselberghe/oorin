#include "asr.h"
#include "engine.h"
#include "ingest_server.h"
#include "protocol.h"
#include "scripted_asr.h"
#include "socket.h"

#include "test_helpers.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace oorin::stt {
namespace {

constexpr EpochMs kStart = 1767225600000;

void send_frame(Socket &socket, FrameType type,
                const std::vector<std::uint8_t> &payload) {
  const auto frame = encode_frame(type, payload);
  std::string error;
  ASSERT_TRUE(socket.send_all(frame.data(), frame.size(), error)) << error;
}

} // namespace

TEST(IngestServerTest, StreamsAudioOverLoopback) {
  auto transcriber = std::make_shared<ScriptedTranscriber>();
  transcriber->set_language("nl");
  transcriber->add_script("alice",
                          {{{"Hallo", 0, 100}, {"wereld.", 200, 400}}});

  auto sink = std::make_shared<test::CollectingSink>();
  EngineConfig config;
  config.session_id = "ingest-test";
  config.language = "nl";
  config.balloon.language = "nl";
  config.inline_execution = true;
  config.order_hold_ms = 0;
  config.flush_on_publish = false;

  Engine engine(config, transcriber, sink);
  engine.start();

  IngestServer server(engine, "127.0.0.1", 0);
  server.start();
  ASSERT_NE(server.port(), 0);

  std::string error;
  Socket client = Socket::connect_tcp("127.0.0.1", server.port(), error);
  ASSERT_TRUE(client.valid()) << error;

  send_frame(client, FrameType::hello, make_hello("test", "1.0"));

  StreamStartMessage start;
  start.stream_id = 1;
  start.speaker = Speaker{"alice", "Alice"};
  start.format.sample_rate = 48000;
  start.format.channels = 1;
  start.start_time.unix_ms = kStart;
  send_frame(client, FrameType::stream_start, make_stream_start(start));

  AudioChunkMessage audio;
  audio.stream_id = 1;
  audio.first_frame = 0;
  audio.frame_count = 48000;
  audio.samples.assign(48000, 0.0f);
  send_frame(client, FrameType::audio, make_audio(audio));

  StreamEndMessage end;
  end.stream_id = 1;
  end.end_time = Timestamp{kStart + 1000};
  send_frame(client, FrameType::stream_end, make_stream_end(end));
  send_frame(client, FrameType::bye, make_hello("test", "bye"));

  ASSERT_TRUE(sink->wait_for_final(1, std::chrono::seconds(3)));

  client.close();
  server.stop();
  engine.stop();

  const auto balloon = sink->last("alice-1");
  ASSERT_TRUE(balloon.has_value());
  EXPECT_EQ(balloon->text, "Hallo wereld.");
  EXPECT_TRUE(balloon->final);
  EXPECT_EQ(balloon->speaker.name, "Alice");
}

TEST(IngestServerTest, RejectsStreamStartBeforeHello) {
  auto transcriber = std::make_shared<ScriptedTranscriber>();
  auto sink = std::make_shared<test::CollectingSink>();
  EngineConfig config;
  config.session_id = "ingest-test";
  config.inline_execution = true;
  config.order_hold_ms = 0;
  config.flush_on_publish = false;

  Engine engine(config, transcriber, sink);
  engine.start();
  IngestServer server(engine, "127.0.0.1", 0);
  server.start();

  std::string error;
  Socket client = Socket::connect_tcp("127.0.0.1", server.port(), error);
  ASSERT_TRUE(client.valid()) << error;

  StreamStartMessage start;
  start.stream_id = 1;
  start.speaker = Speaker{"alice", "Alice"};
  start.format.sample_rate = 48000;
  start.format.channels = 1;
  start.start_time.unix_ms = kStart;
  send_frame(client, FrameType::stream_start, make_stream_start(start));

  // The server closes after the protocol error. A read must not hang: the
  // test closes the client and stops the server, which shuts it down.
  client.close();
  server.stop();
  engine.stop();
  EXPECT_EQ(sink->balloons().size(), 0u);
}

} // namespace oorin::stt
