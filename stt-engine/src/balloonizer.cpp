#include "balloonizer.h"

#include <algorithm>
#include <limits>
#include <string_view>

namespace oorin::stt {
namespace {

bool ends_with(std::string_view value, std::string_view suffix) {
  return value.size() >= suffix.size() &&
         value.compare(value.size() - suffix.size(), suffix.size(), suffix) ==
             0;
}

bool is_closing_quote(unsigned char byte) {
  return byte == '"' || byte == '\'' || byte == ')' || byte == ']' ||
         byte == '}';
}

bool is_utf8_terminal(std::string_view value) {
  return ends_with(value, "\xE3\x80\x82") || // 。
         ends_with(value, "\xEF\xBC\x81") || // ！
         ends_with(value, "\xEF\xBC\x9F") || // ？
         ends_with(value, "\xE2\x80\xA6");   // …
}

std::string_view strip_trailing_closers(std::string_view value) {
  while (!value.empty()) {
    const unsigned char byte = static_cast<unsigned char>(value.back());
    if (byte < 0x80 && is_closing_quote(byte)) {
      value.remove_suffix(1);
      continue;
    }
    if (ends_with(value, "\xE2\x80\x9D") || // ”
        ends_with(value, "\xE2\x80\x99") || // ’
        ends_with(value, "\xC2\xBB")) {     // »
      value.remove_suffix(2);
      continue;
    }
    break;
  }
  return value;
}

} // namespace

int trailing_sentence_marks(std::string_view word) {
  while (!word.empty()) {
    const unsigned char byte = static_cast<unsigned char>(word.back());
    if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n') {
      word.remove_suffix(1);
      continue;
    }
    break;
  }
  word = strip_trailing_closers(word);
  if (word.empty()) {
    return 0;
  }
  if (is_utf8_terminal(word)) {
    return 1;
  }
  const char last = word.back();
  if (last == '.' || last == '!' || last == '?') {
    return 1;
  }
  return 0;
}

Balloonizer::Balloonizer(Speaker speaker, std::string id_prefix,
                         BalloonConfig config, Emit emit)
    : speaker_(std::move(speaker)), id_prefix_(std::move(id_prefix)),
      config_(std::move(config)), emit_(std::move(emit)) {}

void Balloonizer::apply(const AsrUpdate &update) {
  words_ = update.words;
  committed_text_ = update.committed_text;
  provisional_text_ = update.provisional_text;
  if (update.final) {
    finalized_ = true;
  }
  const auto computed = compute(finalized_);
  emit_changes(computed);
}

void Balloonizer::finalize() {
  if (manual_finalized_) {
    return;
  }
  manual_finalized_ = true;
  finalized_ = true;
  const auto computed = compute(true);
  emit_changes(computed);
}

std::vector<Balloonizer::Computed>
Balloonizer::compute(bool stream_final) const {
  std::vector<Computed> result;
  if (words_.empty()) {
    return result;
  }

  std::optional<Timestamp> previous_end;

  auto close = [&](std::size_t first, std::size_t last, bool final) {
    Computed entry;
    entry.first = first;
    entry.last = last;
    entry.final = final;

    Balloon balloon;
    balloon.speaker = speaker_;
    balloon.id = id_prefix_ + "-" + std::to_string(first + 1);
    balloon.first_word = words_[first].start;
    balloon.last_word_end = words_[last].end;
    balloon.text = join_words(words_, first, last, config_.language);
    balloon.final = final;
    if (previous_end.has_value()) {
      balloon.silence_before_ms =
          balloon.first_word.unix_ms - previous_end->unix_ms;
    }
    previous_end = words_[last].end;
    entry.balloon = std::move(balloon);
    result.push_back(std::move(entry));
  };

  std::size_t start = 0;
  int sentences = 0;
  for (std::size_t index = 0; index < words_.size(); ++index) {
    if (index > start) {
      const std::int64_t gap =
          words_[index].start.unix_ms - words_[index - 1].end.unix_ms;
      if (gap > config_.silence_gap_ms) {
        close(start, index - 1, true);
        start = index;
        sentences = 0;
      }
    }

    sentences += trailing_sentence_marks(words_[index].text);
    if (config_.max_sentences > 0 && sentences >= config_.max_sentences) {
      close(start, index, true);
      start = index + 1;
      sentences = 0;
    }
  }

  if (start < words_.size()) {
    close(start, words_.size() - 1, stream_final);
  }

  // The provisional snapshot belongs only to the last balloon, and only if
  // that balloon is still open. It never creates or moves a boundary.
  if (!result.empty() && !result.back().balloon.final &&
      provisional_text_.has_value()) {
    const std::string base = normalize_whitespace(committed_text_);
    const std::string snapshot = normalize_whitespace(*provisional_text_);
    if (!base.empty() && snapshot.size() > base.size() &&
        snapshot.compare(0, base.size(), base) == 0) {
      std::string tail = snapshot.substr(base.size());
      const auto first_non_space = tail.find_first_not_of(' ');
      if (first_non_space != std::string::npos) {
        tail.erase(0, first_non_space);
      } else {
        tail.clear();
      }
      if (!tail.empty()) {
        Balloon &balloon = result.back().balloon;
        if (!balloon.text.empty() && language_uses_spaces(config_.language)) {
          balloon.text.push_back(' ');
        }
        balloon.text += tail;
        balloon.text = normalize_whitespace(balloon.text);
      }
    }
  }

  return result;
}

void Balloonizer::emit_changes(const std::vector<Computed> &computed) {
  for (const Computed &entry : computed) {
    const Balloon &balloon = entry.balloon;
    const auto iterator = emitted_.find(balloon.id);
    if (iterator == emitted_.end()) {
      Emitted state;
      state.text = balloon.text;
      state.final = balloon.final;
      state.revision = 1;
      emitted_.emplace(balloon.id, state);

      Balloon published = balloon;
      published.revision = 1;
      emit_(published);
      continue;
    }

    Emitted &state = iterator->second;
    if (state.final) {
      continue;
    }
    if (state.text == balloon.text && state.final == balloon.final) {
      continue;
    }

    state.text = balloon.text;
    state.final = balloon.final;
    ++state.revision;

    Balloon published = balloon;
    published.revision = state.revision;
    emit_(published);
  }
}

} // namespace oorin::stt
