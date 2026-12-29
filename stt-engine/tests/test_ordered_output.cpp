#include "ordered_output.h"

#include "test_helpers.h"

#include <gtest/gtest.h>

#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace oorin::stt {
namespace {

Balloon balloon(std::string id, std::int64_t first_ms,
                std::int64_t silence_before, std::string text) {
  Balloon value;
  value.id = std::move(id);
  value.speaker = Speaker{"alice", "Alice"};
  value.first_word.unix_ms = first_ms;
  value.last_word_end.unix_ms = first_ms + 100;
  value.silence_before_ms = silence_before;
  value.text = std::move(text);
  value.final = false;
  return value;
}

SessionInfo session_info() {
  SessionInfo info;
  info.id = "s1";
  info.started_at.unix_ms = 0;
  return info;
}

} // namespace

TEST(OrderedOutputTest, OrdersOpeningsByTimestamp) {
  auto sink = std::make_shared<test::CollectingSink>();
  OrderedOutput output(sink, 0);
  output.session_start(session_info());

  output.publish(balloon("b", 1000, 0, "b"));
  output.publish(balloon("a", 500, 0, "a"));
  output.flush();

  const auto balloons = sink->balloons();
  ASSERT_EQ(balloons.size(), 2u);
  EXPECT_EQ(balloons[0].id, "a");
  EXPECT_EQ(balloons[1].id, "b");
}

TEST(OrderedOutputTest, TiesUseShortestSilenceBefore) {
  auto sink = std::make_shared<test::CollectingSink>();
  OrderedOutput output(sink, 0);
  output.session_start(session_info());

  output.publish(balloon("long-gap", 1000, 500, "long"));
  output.publish(balloon("short-gap", 1000, 50, "short"));
  output.publish(balloon("no-previous", 1000,
                         std::numeric_limits<std::int64_t>::max(), "none"));
  output.flush();

  const auto balloons = sink->balloons();
  ASSERT_EQ(balloons.size(), 3u);
  EXPECT_EQ(balloons[0].id, "short-gap");
  EXPECT_EQ(balloons[1].id, "long-gap");
  EXPECT_EQ(balloons[2].id, "no-previous");
}

TEST(OrderedOutputTest, IdBreaksRemainingTies) {
  auto sink = std::make_shared<test::CollectingSink>();
  OrderedOutput output(sink, 0);
  output.session_start(session_info());

  output.publish(balloon("z", 1000, 10, "z"));
  output.publish(balloon("a", 1000, 10, "a"));
  output.flush();

  const auto balloons = sink->balloons();
  ASSERT_EQ(balloons.size(), 2u);
  EXPECT_EQ(balloons[0].id, "a");
  EXPECT_EQ(balloons[1].id, "z");
}

TEST(OrderedOutputTest, CoalescedOpenKeepsRevisionOne) {
  auto sink = std::make_shared<test::CollectingSink>();
  OrderedOutput output(sink, 0);
  output.session_start(session_info());

  output.publish(balloon("a", 1000, 0, "Hallo"));
  Balloon updated = balloon("a", 1000, 0, "Hallo wereld.");
  updated.revision = 2;
  output.publish(updated);
  output.flush();

  const auto balloons = sink->balloons();
  ASSERT_EQ(balloons.size(), 2u);
  EXPECT_EQ(balloons[0].revision, 1u);
  EXPECT_EQ(balloons[0].text, "Hallo");
  EXPECT_EQ(balloons[1].revision, 2u);
  EXPECT_EQ(balloons[1].text, "Hallo wereld.");
}

TEST(OrderedOutputTest, UpdatesToOpenBalloonsPassThrough) {
  auto sink = std::make_shared<test::CollectingSink>();
  OrderedOutput output(sink, 0);
  output.session_start(session_info());

  output.publish(balloon("a", 1000, 0, "a"));
  output.flush();
  ASSERT_EQ(sink->balloons().size(), 1u);

  Balloon update = balloon("a", 1000, 0, "a extended");
  update.revision = 2;
  output.publish(update);
  EXPECT_EQ(sink->balloons().size(), 2u);
  EXPECT_EQ(sink->balloons().back().text, "a extended");
}

TEST(OrderedOutputTest, SessionEndFlushesPendingAndEnds) {
  auto sink = std::make_shared<test::CollectingSink>();
  OrderedOutput output(sink, 0);
  output.session_start(session_info());
  output.publish(balloon("a", 1000, 0, "a"));

  SessionInfo end = session_info();
  end.ended_at.unix_ms = 2000;
  output.session_end(end);

  EXPECT_EQ(sink->balloons().size(), 1u);
  ASSERT_EQ(sink->ends().size(), 1u);
  EXPECT_EQ(sink->ends()[0].ended_at.unix_ms, 2000);
}

} // namespace oorin::stt
