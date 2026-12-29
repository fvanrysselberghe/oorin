#include "asr.h"
#include "engine.h"
#include "replay.h"
#include "scripted_asr.h"

#include "test_helpers.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace oorin::stt {
namespace {

constexpr EpochMs kBase = 1767225600000;

std::vector<float> tone(std::size_t frames) {
  return std::vector<float>(frames, 0.0f);
}

} // namespace

TEST(ReplayTest, StreamsTwoFilesAndProducesBalloons) {
  test::TempDir directory;
  const auto alice_path = directory.file("alice.wav");
  const auto bob_path = directory.file("bob.wav");
  test::write_file(alice_path, test::make_wav(48000, 1, tone(48000)));
  test::write_file(bob_path, test::make_wav(48000, 1, tone(48000)));

  auto transcriber = std::make_shared<ScriptedTranscriber>();
  transcriber->set_language("nl");
  transcriber->add_script("alice",
                          {{{"Hallo", 100, 300}, {"wereld.", 400, 700}}});
  transcriber->add_script("bob", {{{"Hoi", 100, 200}}});

  auto sink = std::make_shared<test::CollectingSink>();
  EngineConfig config;
  config.session_id = "replay-test";
  config.language = "nl";
  config.balloon.language = "nl";
  config.inline_execution = true;
  config.order_hold_ms = 0;
  config.flush_on_publish = false;

  Engine engine(config, transcriber, sink);
  engine.start();

  ReplayConfig replay;
  replay.language = "nl";
  replay.base_time_ms = kBase;
  replay.chunk_ms = 20;

  std::vector<ReplayStream> streams;
  ReplayStream alice;
  alice.file = alice_path.string();
  alice.speaker = Speaker{"alice", "Alice"};
  alice.start_ms = 0;
  streams.push_back(alice);

  ReplayStream bob;
  bob.file = bob_path.string();
  bob.speaker = Speaker{"bob", "Bob"};
  bob.start_ms = 0;
  streams.push_back(bob);

  const ReplayStats stats = run_replay(replay, streams, engine);
  engine.stop();

  EXPECT_EQ(stats.streams, 2u);
  EXPECT_EQ(stats.chunks, 100u);
  EXPECT_EQ(stats.frames, 96000u);

  const auto balloons = sink->balloons();
  ASSERT_GE(balloons.size(), 2u);
  EXPECT_EQ(balloons[0].id, "alice-1");
  EXPECT_EQ(balloons[0].revision, 1u);
  EXPECT_EQ(balloons[1].id, "bob-1");
  EXPECT_EQ(balloons[1].revision, 1u);

  const auto alice_balloon = sink->last("alice-1");
  const auto bob_balloon = sink->last("bob-1");
  ASSERT_TRUE(alice_balloon.has_value());
  ASSERT_TRUE(bob_balloon.has_value());
  EXPECT_EQ(alice_balloon->text, "Hallo wereld.");
  EXPECT_TRUE(alice_balloon->final);
  EXPECT_EQ(bob_balloon->text, "Hoi");
  EXPECT_TRUE(bob_balloon->final);
  EXPECT_EQ(alice_balloon->first_word.unix_ms, kBase + 100);
}

TEST(ReplayTest, MissingFileThrows) {
  auto transcriber = std::make_shared<ScriptedTranscriber>();
  auto sink = std::make_shared<test::CollectingSink>();
  EngineConfig config;
  config.session_id = "replay-test";
  config.inline_execution = true;
  config.order_hold_ms = 0;
  config.flush_on_publish = false;
  Engine engine(config, transcriber, sink);
  engine.start();

  ReplayConfig replay;
  ReplayStream stream;
  stream.file = "definitely-not-a-file.wav";
  stream.speaker = Speaker{"alice", "Alice"};

  EXPECT_THROW(run_replay(replay, {stream}, engine), std::runtime_error);
  engine.stop();
}

} // namespace oorin::stt
