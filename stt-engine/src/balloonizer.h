#pragma once

#include "types.h"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace oorin::stt {

class Balloonizer {
public:
  using Emit = std::function<void(const Balloon &)>;

  Balloonizer(Speaker speaker, std::string id_prefix, BalloonConfig config,
              Emit emit);

  // Replaces the full committed state and publishes changed balloons.
  void apply(const AsrUpdate &update);

  // Finalizes the current balloon without a new ASR update (stream end).
  void finalize();

  const std::vector<Word> &words() const noexcept { return words_; }
  const Speaker &speaker() const noexcept { return speaker_; }

private:
  struct Computed {
    std::size_t first = 0;
    std::size_t last = 0;
    bool final = false;
    Balloon balloon;
  };

  std::vector<Computed> compute(bool stream_final) const;
  void emit_changes(const std::vector<Computed> &computed);

  Speaker speaker_;
  std::string id_prefix_;
  BalloonConfig config_;
  Emit emit_;

  std::vector<Word> words_;
  std::string committed_text_;
  std::optional<std::string> provisional_text_;
  bool finalized_ = false;
  bool manual_finalized_ = false;

  struct Emitted {
    std::string text;
    bool final = false;
    std::uint64_t revision = 0;
  };
  std::map<std::string, Emitted> emitted_;
  std::map<std::string, int> ordinals_;
};

// Counts sentence-ending punctuation at the end of a word. A run of terminal
// marks counts once. Exposed for tests and for future rule changes.
int trailing_sentence_marks(std::string_view word);

} // namespace oorin::stt
