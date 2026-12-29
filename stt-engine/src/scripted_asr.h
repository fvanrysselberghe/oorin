#pragma once

#include "asr.h"
#include "types.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

namespace oorin::stt {

struct ScriptedWord {
  std::string text;
  // Stream-relative milliseconds.
  std::int64_t start_ms = 0;
  std::int64_t end_ms = 0;
};

struct ScriptedScript {
  std::vector<ScriptedWord> words;
};

class ScriptedTranscriber final : public ITranscriber {
public:
  ScriptedTranscriber() = default;

  // Scripts are looked up by StreamInfo::key first, then by speaker id.
  void add_script(std::string key, ScriptedScript script);
  void set_emit_provisional(bool enabled) noexcept {
    emit_provisional_ = enabled;
  }
  void set_language(std::string language) { language_ = std::move(language); }

  std::unique_ptr<ITranscriptionSession>
  create(const StreamInfo &stream, AsrUpdateCallback callback) override;

  std::string name() const override { return "scripted"; }

private:
  std::unordered_map<std::string, ScriptedScript> scripts_;
  bool emit_provisional_ = true;
  std::string language_ = "nl";
};
} // namespace oorin::stt