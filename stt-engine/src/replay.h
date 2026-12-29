#pragma once

#include "asr.h"
#include "engine.h"
#include "scripted_asr.h"
#include "types.h"


#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace oorin::stt {

struct ReplayStream {
  std::string file;
  Speaker speaker;
  std::int64_t start_ms = 0;
  ScriptedScript script;
};

struct ReplayConfig {
  std::string language = "nl";
  EpochMs base_time_ms = 1767225600000; // 2026-01-01T00:00:00Z
  std::size_t chunk_ms = 20;
  // Open balloons are flushed in windows of this size so ties can be
  // resolved deterministically. 0 flushes after every chunk.
  int flush_interval_ms = 500;
};

struct ReplayStats {
  std::size_t streams = 0;
  std::size_t chunks = 0;
  std::size_t frames = 0;
};

// Reads every WAV file, interleaves the streams on the manifest timeline, and
// feeds the engine in inline mode. Throws on malformed input.
ReplayStats run_replay(const ReplayConfig &config,
                       const std::vector<ReplayStream> &streams,
                       Engine &engine);

} // namespace oorin::stt
