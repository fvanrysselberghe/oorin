#include "types.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <utility>

namespace oorin::stt {
namespace {

bool is_space(unsigned char value) noexcept { return std::isspace(value) != 0; }

bool is_punctuation_only(std::string_view text) noexcept {
  if (text.empty()) {
    return false;
  }
  for (char value : text) {
    const unsigned char byte = static_cast<unsigned char>(value);
    if (std::isalnum(byte) != 0 || byte >= 0x80) {
      return false;
    }
    if (std::ispunct(byte) == 0) {
      return false;
    }
  }
  return true;
}

} // namespace

std::string format_iso8601(Timestamp value) {
  EpochMs milliseconds = value.unix_ms;
  EpochMs seconds = milliseconds / 1000;
  EpochMs remainder = milliseconds % 1000;
  if (remainder < 0) {
    remainder += 1000;
    --seconds;
  }

  std::time_t raw = static_cast<std::time_t>(seconds);
  std::tm parts{};
#if defined(_WIN32)
  gmtime_s(&parts, &raw);
#else
  gmtime_r(&raw, &parts);
#endif

  char date[32] = {};
  std::strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &parts);

  char result[48] = {};
  std::snprintf(result, sizeof(result), "%s.%03lld+00:00", date,
                static_cast<long long>(remainder));
  return std::string(result);
}

Word make_word(const StreamInfo &stream, std::string text,
               std::int64_t start_sample, std::int64_t end_sample,
               float confidence) {
  Word word;
  word.text = std::move(text);
  word.confidence = confidence;
  const std::int64_t rate =
      stream.format.sample_rate > 0 ? stream.format.sample_rate : 1;
  word.start.unix_ms = stream.start_time.unix_ms + start_sample * 1000 / rate;
  word.end.unix_ms = stream.start_time.unix_ms + end_sample * 1000 / rate;
  return word;
}

std::string normalize_whitespace(std::string_view text) {
  std::string result;
  result.reserve(text.size());
  bool pending_space = false;
  for (char value : text) {
    const unsigned char byte = static_cast<unsigned char>(value);
    if (is_space(byte)) {
      if (!result.empty()) {
        pending_space = true;
      }
      continue;
    }
    if (pending_space && !result.empty()) {
      result.push_back(' ');
    }
    pending_space = false;
    result.push_back(value);
  }
  return result;
}

bool language_uses_spaces(std::string_view language) noexcept {
  return !(language == "zh" || language == "ja");
}

std::string join_words(const std::vector<Word> &words, std::size_t first,
                       std::size_t last, std::string_view language) {
  if (words.empty() || first > last || last >= words.size()) {
    return {};
  }

  const bool spaces = language_uses_spaces(language);
  std::string result;
  for (std::size_t i = first; i <= last; ++i) {
    const std::string text = normalize_whitespace(words[i].text);
    if (text.empty()) {
      continue;
    }
    if (!result.empty()) {
      const bool punctuation = is_punctuation_only(text);
      if (spaces && !punctuation) {
        result.push_back(' ');
      }
    }
    result += text;
  }
  return normalize_whitespace(result);
}

} // namespace oorin::stt
