#include "balloonizer.h"
#include "types.h"

#include <gtest/gtest.h>

namespace oorin::stt {

TEST(TypesTest, FormatsUtcIso8601) {
  EXPECT_EQ(format_iso8601(Timestamp{0}), "1970-01-01T00:00:00.000+00:00");
  EXPECT_EQ(format_iso8601(Timestamp{1767225600123}),
            "2026-01-01T00:00:00.123+00:00");
}

TEST(TypesTest, NormalizesWhitespace) {
  EXPECT_EQ(normalize_whitespace("  Hallo \t wereld \n "), "Hallo wereld");
  EXPECT_EQ(normalize_whitespace(""), "");
}

TEST(TypesTest, JoinsWordsWithSpacesAndPunctuation) {
  std::vector<Word> words(3);
  words[0].text = "Hallo";
  words[1].text = ",";
  words[2].text = "wereld.";

  EXPECT_EQ(join_words(words, 0, 2, "nl"), "Hallo, wereld.");
}

TEST(TypesTest, JoinsCjkWithoutSpaces) {
  std::vector<Word> words(2);
  words[0].text = "你";
  words[1].text = "好";

  EXPECT_EQ(join_words(words, 0, 1, "zh"), "你好");
  EXPECT_TRUE(language_uses_spaces("nl"));
  EXPECT_FALSE(language_uses_spaces("ja"));
}

TEST(TypesTest, MapsSampleSpansToAbsoluteTime) {
  StreamInfo stream;
  stream.format.sample_rate = 48000;
  stream.start_time.unix_ms = 1767225600000;

  const Word word = make_word(stream, "Hallo", 480, 4800, 0.5f);
  EXPECT_EQ(word.text, "Hallo");
  EXPECT_EQ(word.start.unix_ms, 1767225600010);
  EXPECT_EQ(word.end.unix_ms, 1767225600100);
  EXPECT_FLOAT_EQ(word.confidence, 0.5f);
}

TEST(BalloonizerTest, CountsTrailingSentenceMarks) {
  EXPECT_EQ(trailing_sentence_marks("Hallo."), 1);
  EXPECT_EQ(trailing_sentence_marks("Hallo?!"), 1);
  EXPECT_EQ(trailing_sentence_marks("Hallo"), 0);
  EXPECT_EQ(trailing_sentence_marks("..."), 1);
  EXPECT_EQ(trailing_sentence_marks("e.g."), 1);
  EXPECT_EQ(trailing_sentence_marks("\xE3\x80\x82"), 1);
}

} // namespace oorin::stt
