#include "balloonizer.h"

#include <gtest/gtest.h>

#include <limits>
#include <numeric>
#include <string>
#include <vector>

namespace oorin::stt {
namespace {

Word word(std::string text, std::int64_t start, std::int64_t end) {
  Word value;
  value.text = std::move(text);
  value.start.unix_ms = start;
  value.end.unix_ms = end;
  return value;
}

AsrUpdate update_from(std::vector<Word> words, std::string text,
                      bool final = false) {
  AsrUpdate update;
  update.committed_text = std::move(text);
  update.words = std::move(words);
  update.final = final;
  return update;
}

struct Harness {
  std::vector<Balloon> published;

  Harness()
      : balloonizer(
            Speaker{"alice", "Alice"}, "alice", BalloonConfig{3000, 3, "nl"},
            [this](const Balloon &balloon) { published.push_back(balloon); }) {}

  Balloonizer balloonizer;
};

} // namespace

TEST(BalloonizerRules, OpensAndExtendsOneBalloon) {
  Harness harness;
  harness.balloonizer.apply(update_from({word("Hallo", 0, 500)}, "Hallo"));

  ASSERT_EQ(harness.published.size(), 1u);
  EXPECT_EQ(harness.published[0].id, "alice-1");
  EXPECT_EQ(harness.published[0].text, "Hallo");
  EXPECT_EQ(harness.published[0].revision, 1u);
  EXPECT_FALSE(harness.published[0].final);

  harness.balloonizer.apply(update_from(
      {word("Hallo", 0, 500), word("wereld.", 600, 1000)}, "Hallo wereld."));

  ASSERT_GE(harness.published.size(), 2u);
  const Balloon &last = harness.published.back();
  EXPECT_EQ(last.id, "alice-1");
  EXPECT_EQ(last.text, "Hallo wereld.");
  EXPECT_EQ(last.revision, 2u);
  EXPECT_FALSE(last.final);
}

TEST(BalloonizerRules, GapOfExactlyThreeSecondsDoesNotClose) {
  Harness harness;
  harness.balloonizer.apply(
      update_from({word("Een", 0, 500), word("Twee", 3500, 4000)}, "Een Twee"));

  ASSERT_EQ(harness.published.size(), 1u);
  EXPECT_EQ(harness.published[0].text, "Een Twee");
  EXPECT_FALSE(harness.published[0].final);
}

TEST(BalloonizerRules, GapOverThreeSecondsCloses) {
  Harness harness;
  harness.balloonizer.apply(
      update_from({word("Een", 0, 500), word("Twee", 3501, 4000)}, "Een Twee"));

  ASSERT_GE(harness.published.size(), 2u);
  const auto first = harness.published.front();
  EXPECT_EQ(first.id, "alice-1");
  EXPECT_EQ(first.text, "Een");
  EXPECT_TRUE(first.final);

  const Balloon &second = harness.published.back();
  EXPECT_EQ(second.id, "alice-2");
  EXPECT_EQ(second.text, "Twee");
  EXPECT_FALSE(second.final);
  EXPECT_EQ(second.silence_before_ms, 3001);
}

TEST(BalloonizerRules, ThreeSentencesCapTheBalloon) {
  Harness harness;
  harness.balloonizer.apply(
      update_from({word("Een.", 0, 500), word("Twee.", 600, 1000),
                   word("Drie.", 1100, 1500), word("Vier.", 1600, 2000)},
                  "Een. Twee. Drie. Vier."));

  std::vector<std::string> finals;
  for (const auto &balloon : harness.published) {
    if (balloon.final) {
      finals.push_back(balloon.id + ":" + balloon.text);
    }
  }
  ASSERT_EQ(finals.size(), 1u);
  EXPECT_EQ(finals[0], "alice-1:Een. Twee. Drie.");

  const Balloon &open = harness.published.back();
  EXPECT_EQ(open.id, "alice-4");
  EXPECT_EQ(open.text, "Vier.");
  EXPECT_FALSE(open.final);
}

TEST(BalloonizerRules, ProvisionalTextExtendsOnlyTheOpenBalloon) {
  Harness harness;
  AsrUpdate first = update_from({word("Hallo", 0, 500)}, "Hallo");
  first.provisional_text = "Hallo wereld";
  harness.balloonizer.apply(first);

  ASSERT_EQ(harness.published.size(), 1u);
  EXPECT_EQ(harness.published[0].text, "Hallo wereld");
  EXPECT_FALSE(harness.published[0].final);

  AsrUpdate second = update_from(
      {word("Hallo", 0, 500), word("wereld", 600, 1000)}, "Hallo wereld");
  second.provisional_text = "Hallo wereld vandaag";
  harness.balloonizer.apply(second);

  const Balloon &last = harness.published.back();
  EXPECT_EQ(last.text, "Hallo wereld vandaag");
  EXPECT_EQ(last.revision, 2u);
}

TEST(BalloonizerRules, ProvisionalTextIsIgnoredAfterSentenceCap) {
  Harness harness;
  AsrUpdate update =
      update_from({word("Een.", 0, 500), word("Twee.", 600, 1000),
                   word("Drie.", 1100, 1500)},
                  "Een. Twee. Drie.");
  update.provisional_text = "Een. Twee. Drie. Vier.";
  harness.balloonizer.apply(update);

  for (const auto &balloon : harness.published) {
    EXPECT_EQ(balloon.text.find("Vier"), std::string::npos);
  }
}

TEST(BalloonizerRules, FinalUpdateClosesTheLastBalloon) {
  Harness harness;
  harness.balloonizer.apply(
      update_from({word("Hallo", 0, 500)}, "Hallo", true));

  ASSERT_EQ(harness.published.size(), 1u);
  EXPECT_TRUE(harness.published[0].final);
  EXPECT_EQ(harness.published[0].revision, 1u);
}

TEST(BalloonizerRules, FinalizeIsIdempotent) {
  Harness harness;
  harness.balloonizer.apply(update_from({word("Hallo", 0, 500)}, "Hallo"));
  const std::size_t before = harness.published.size();
  harness.balloonizer.finalize();
  harness.balloonizer.finalize();
  EXPECT_EQ(harness.published.size(), before + 1);
  EXPECT_TRUE(harness.published.back().final);
}

TEST(BalloonizerRules, FirstBalloonHasInfiniteSilenceBefore) {
  Harness harness;
  harness.balloonizer.apply(update_from({word("Hallo", 0, 500)}, "Hallo"));
  ASSERT_EQ(harness.published.size(), 1u);
  EXPECT_EQ(harness.published[0].silence_before_ms,
            std::numeric_limits<std::int64_t>::max());
}

} // namespace oorin::stt
