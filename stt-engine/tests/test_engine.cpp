#include "asr.h"
#include "engine.h"
#include "scripted_asr.h"

#include "test_helpers.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace oorin::stt {
namespace {

constexpr EpochMs kStart = 1767225600000;

StreamInfo make_stream(const std::string &key, const std::string &speaker_id,
                       const std::string &name) {
  StreamInfo info;
  info.key = key;
  info.speaker = Speaker{speaker_id, name};
  info.format.sample_rate = 48000;
  info.format.channels = 1;
  info.start_time.unix_ms = kStart;
  return info;
}

std::shared_ptr<ScriptedTranscriber> make_scripted(
    const std::vector<std::pair<std::string, ScriptedScript>> &scripts) {
  auto transcriber = std::make_shared<ScriptedTranscriber>();
  transcriber->set_language("nl");
  for (const auto &entry : scripts) {
    transcriber->add_script(entry.first, entry.second);
  }
  return transcriber;
}

std::vector<float> silence(std::size_t frames) {
  return std::vector<float>(frames, 0.0f);
}

EngineConfig engine_config() {
  EngineConfig config;
  config.session_id = "test";
  config.language = "nl";
  config.balloon.language = "nl";
  config.balloon.max_sentences = 3;
  config.balloon.silence_gap_ms = 3000;
  config.inline_execution = true;
  config.order_hold_ms = 0;
  config.flush_on_publish = false;
  return config;
}

} // namespace

TEST(EngineTest, TwoSpeakersProduceFinalBalloons) {
  auto transcriber = make_scripted({
      {"alice", {{{"Hallo", 100, 300}, {"wereld.", 400, 700}}}},
      {"bob", {{{"Hoi", 100, 200}}}},
  });
  auto sink = std::make_shared<test::CollectingSink>();
  Engine engine(engine_config(), transcriber, sink);
  engine.start();

  engine.start_stream(make_stream("alice", "alice", "Alice"));
  engine.start_stream(make_stream("bob", "bob", "Bob"));

  engine.push_audio("alice", silence(48000), 0);
  engine.push_audio("bob", silence(48000), 0);
  engine.flush();

  engine.end_stream("alice");
  engine.end_stream("bob");
  engine.stop();

  const auto balloons = sink->balloons();
  ASSERT_FALSE(balloons.empty());
  const auto alice = sink->last("alice-1");
  const auto bob = sink->last("bob-1");
  ASSERT_TRUE(alice.has_value());
  ASSERT_TRUE(bob.has_value());
  EXPECT_EQ(alice->text, "Hallo wereld.");
  EXPECT_TRUE(alice->final);
  EXPECT_EQ(bob->text, "Hoi");
  EXPECT_TRUE(bob->final);

  // Both open at the same timestamp; Alice wins the id tie-break.
  std::size_t alice_index = balloons.size();
  std::size_t bob_index = balloons.size();
  for (std::size_t index = 0; index < balloons.size(); ++index) {
    if (balloons[index].id == "alice-1" && alice_index == balloons.size()) {
      alice_index = index;
    }
    if (balloons[index].id == "bob-1" && bob_index == balloons.size()) {
      bob_index = index;
    }
  }
  EXPECT_LT(alice_index, bob_index);
  ASSERT_EQ(sink->starts().size(), 1u);
  ASSERT_EQ(sink->ends().size(), 1u);
}

TEST(EngineTest, InterleavedChunksOpenInTimestampOrder) {
  auto transcriber = make_scripted({
      {"alice", {{{"Hallo", 100, 300}, {"wereld.", 400, 700}}}},
      {"bob", {{{"Hoi", 100, 200}}}},
  });
  auto sink = std::make_shared<test::CollectingSink>();
  Engine engine(engine_config(), transcriber, sink);
  engine.start();
  engine.start_stream(make_stream("alice", "alice", "Alice"));
  engine.start_stream(make_stream("bob", "bob", "Bob"));

  const std::size_t chunks = 25; // 500 ms in 20 ms chunks
  for (std::size_t index = 0; index < chunks; ++index) {
    const std::int64_t first = static_cast<std::int64_t>(index) * 960;
    engine.push_audio("alice", silence(960), first);
    engine.push_audio("bob", silence(960), first);
  }
  engine.flush();

  const auto balloons = sink->balloons();
  ASSERT_GE(balloons.size(), 2u);
  EXPECT_EQ(balloons[0].id, "alice-1");
  EXPECT_EQ(balloons[1].id, "bob-1");
  engine.end_stream("alice");
  engine.end_stream("bob");
  engine.stop();
}

TEST(EngineTest, SameSpeakerGapCreatesSecondBalloon) {
  auto transcriber = make_scripted({
      {"alice", {{{"Een", 0, 500}, {"Twee", 4002, 4500}}}},
  });
  auto sink = std::make_shared<test::CollectingSink>();
  Engine engine(engine_config(), transcriber, sink);
  engine.start();
  engine.start_stream(make_stream("alice", "alice", "Alice"));
  engine.push_audio("alice", silence(48000 * 6 / 1), 0);
  engine.flush();
  engine.end_stream("alice");
  engine.stop();

  const auto first = sink->last("alice-1");
  const auto second = sink->last("alice-2");
  ASSERT_TRUE(first.has_value());
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(first->text, "Een");
  EXPECT_TRUE(first->final);
  EXPECT_EQ(second->text, "Twee");
  EXPECT_TRUE(second->final);
}

TEST(EngineTest, SpeakerInterjectionDoesNotCloseBalloon) {
  auto transcriber = make_scripted({
      {"alice", {{{"Een", 0, 500}, {"Twee", 1000, 1500}}}},
      {"bob", {{{"Hoi", 600, 800}}}},
  });
  auto sink = std::make_shared<test::CollectingSink>();
  Engine engine(engine_config(), transcriber, sink);
  engine.start();
  engine.start_stream(make_stream("alice", "alice", "Alice"));
  engine.start_stream(make_stream("bob", "bob", "Bob"));
  engine.push_audio("alice", silence(48000 * 3), 0);
  engine.push_audio("bob", silence(48000 * 3), 0);
  engine.flush();
  engine.end_stream("alice");
  engine.end_stream("bob");
  engine.stop();

  const auto alice = sink->last("alice-1");
  ASSERT_TRUE(alice.has_value());
  EXPECT_EQ(alice->text, "Een Twee");
  EXPECT_TRUE(alice->final);
  EXPECT_FALSE(sink->last("alice-2").has_value());
}

TEST(EngineTest, ForwardGapIsFilledWithSilence) {
  auto transcriber = make_scripted({
      {"alice", {{{"Hallo", 0, 5}}}},
  });
  auto sink = std::make_shared<test::CollectingSink>();
  Engine engine(engine_config(), transcriber, sink);
  engine.start();
  engine.start_stream(make_stream("alice", "alice", "Alice"));
  engine.push_audio("alice", silence(100), 480);
  engine.flush();
  engine.end_stream("alice");
  engine.stop();

  const auto balloon = sink->last("alice-1");
  ASSERT_TRUE(balloon.has_value());
  EXPECT_EQ(balloon->text, "Hallo");
}

TEST(EngineTest, BackwardFrameIsRejected) {
  auto transcriber = make_scripted({{"alice", ScriptedScript{}}});
  auto sink = std::make_shared<test::CollectingSink>();
  Engine engine(engine_config(), transcriber, sink);
  engine.start();
  engine.start_stream(make_stream("alice", "alice", "Alice"));
  engine.push_audio("alice", silence(1000), 0);
  EXPECT_THROW(engine.push_audio("alice", silence(1000), 500),
               std::runtime_error);
  engine.end_stream("alice");
  engine.stop();
}

TEST(EngineTest, DuplicateStreamIsRejected) {
  auto transcriber = make_scripted({{"alice", ScriptedScript{}}});
  auto sink = std::make_shared<test::CollectingSink>();
  Engine engine(engine_config(), transcriber, sink);
  engine.start();
  engine.start_stream(make_stream("alice", "alice", "Alice"));
  EXPECT_THROW(engine.start_stream(make_stream("alice", "alice", "Alice")),
               std::runtime_error);
  engine.end_stream("alice");
  engine.stop();
}

TEST(EngineTest, EndStreamFlushesFinalState) {
  auto transcriber = make_scripted({
      {"alice", {{{"Hallo.", 0, 100}}}},
  });
  auto sink = std::make_shared<test::CollectingSink>();
  Engine engine(engine_config(), transcriber, sink);
  engine.start();
  engine.start_stream(make_stream("alice", "alice", "Alice"));
  engine.push_audio("alice", silence(4800), 0);
  engine.end_stream("alice");
  engine.stop();

  const auto balloon = sink->last("alice-1");
  ASSERT_TRUE(balloon.has_value());
  EXPECT_TRUE(balloon->final);
}

} // namespace oorin::stt
