#include "scripted_asr.h"

#include <algorithm>
#include <utility>

namespace oorin::stt {
namespace {

std::vector<Word> make_words(const StreamInfo &info,
                             const std::vector<ScriptedWord> &script,
                             std::size_t count, std::string_view language) {
  std::vector<Word> words;
  words.reserve(count);
  for (std::size_t index = 0; index < count && index < script.size(); ++index) {
    Word word;
    word.text = script[index].text;
    word.start.unix_ms = info.start_time.unix_ms + script[index].start_ms;
    word.end.unix_ms = info.start_time.unix_ms + script[index].end_ms;
    words.push_back(std::move(word));
  }
  (void)language;
  return words;
}

std::string join_all(const std::vector<Word> &words,
                     std::string_view language) {
  if (words.empty()) {
    return {};
  }
  return join_words(words, 0, words.size() - 1, language);
}

class ScriptedSession final : public ITranscriptionSession {
public:
  ScriptedSession(StreamInfo info, ScriptedScript script,
                  AsrUpdateCallback callback, bool emit_provisional,
                  std::string language)
      : info_(std::move(info)), script_(std::move(script)),
        callback_(std::move(callback)), emit_provisional_(emit_provisional),
        language_(std::move(language)) {}

  void push_audio(const float *, std::size_t frame_count,
                  std::int64_t first_frame) override {
    if (finished_ || frame_count == 0) {
      return;
    }
    const std::int64_t end_frame =
        first_frame + static_cast<std::int64_t>(frame_count);
    const std::int64_t time_ms =
        end_frame * 1000 / std::max(1, info_.format.sample_rate);

    bool changed = false;
    while (committed_ < script_.words.size() &&
           script_.words[committed_].end_ms <= time_ms) {
      ++committed_;
      changed = true;
    }

    std::size_t provisional_count = committed_;
    if (emit_provisional_) {
      while (provisional_count < script_.words.size() &&
             script_.words[provisional_count].start_ms <= time_ms) {
        ++provisional_count;
      }
    }

    AsrUpdate update;
    update.words = make_words(info_, script_.words, committed_, language_);
    update.committed_text = join_all(update.words, language_);
    if (provisional_count > committed_) {
      const auto provisional_words =
          make_words(info_, script_.words, provisional_count, language_);
      update.provisional_text = join_all(provisional_words, language_);
    }

    const bool provisional_changed =
        update.provisional_text != last_provisional_;
    if (!changed && !provisional_changed) {
      return;
    }
    last_provisional_ = update.provisional_text;
    callback_(update);
  }

  void finish() override {
    if (finished_) {
      return;
    }
    finished_ = true;
    AsrUpdate update;
    update.words = make_words(info_, script_.words, committed_, language_);
    update.committed_text = join_all(update.words, language_);
    update.provisional_text.reset();
    update.final = true;
    callback_(update);
  }

private:
  StreamInfo info_;
  ScriptedScript script_;
  AsrUpdateCallback callback_;
  bool emit_provisional_ = true;
  std::string language_;
  std::size_t committed_ = 0;
  std::optional<std::string> last_provisional_;
  bool finished_ = false;
};

} // namespace

void ScriptedTranscriber::add_script(std::string key, ScriptedScript script) {
  scripts_[std::move(key)] = std::move(script);
}

std::unique_ptr<ITranscriptionSession>
ScriptedTranscriber::create(const StreamInfo &stream,
                            AsrUpdateCallback callback) {
  ScriptedScript script;
  const auto by_key = scripts_.find(stream.key);
  if (by_key != scripts_.end()) {
    script = by_key->second;
  } else {
    const auto by_speaker = scripts_.find(stream.speaker.id);
    if (by_speaker != scripts_.end()) {
      script = by_speaker->second;
    }
  }
  return std::make_unique<ScriptedSession>(stream, std::move(script),
                                           std::move(callback),
                                           emit_provisional_, language_);
}

} // namespace oorin::stt
