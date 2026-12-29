#include "replay.h"

#include "log.h"
#include "wav.h"

#include <algorithm>
#include <cstdint>
#include <queue>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace oorin::stt {
namespace {

struct Chunk {
  std::int64_t time_ms = 0;
  std::size_t stream = 0;
  std::size_t offset = 0;
  std::size_t frames = 0;
};

struct LaterChunk {
  bool operator()(const Chunk &left, const Chunk &right) const noexcept {
    if (left.time_ms != right.time_ms) {
      return left.time_ms > right.time_ms;
    }
    if (left.stream != right.stream) {
      return left.stream > right.stream;
    }
    return left.offset > right.offset;
  }
};

} // namespace

ReplayStats run_replay(const ReplayConfig &config,
                       const std::vector<ReplayStream> &streams,
                       Engine &engine) {
  if (config.chunk_ms == 0) {
    throw std::runtime_error("replay chunk_ms must be positive");
  }

  ReplayStats stats;
  stats.streams = streams.size();
  if (streams.empty()) {
    return stats;
  }

  struct Loaded {
    WavAudio audio;
    std::string key;
    std::size_t chunk_frames = 0;
    std::size_t chunk_count = 0;
    std::int64_t start_ms = 0;
  };

  std::vector<Loaded> loaded;
  loaded.reserve(streams.size());

  for (std::size_t index = 0; index < streams.size(); ++index) {
    const ReplayStream &stream = streams[index];
    Loaded entry;
    entry.audio = read_wav_file(stream.file);
    entry.start_ms = stream.start_ms;
    entry.key = stream.speaker.id.empty()
                    ? "stream-" + std::to_string(index + 1)
                    : stream.speaker.id;
    if (streams.size() > 1) {
      // A speaker may legitimately have more than one file. Keep the
      // primary file's key equal to the speaker id so scripts can use
      // either key.
      bool duplicate = false;
      for (const auto &previous : loaded) {
        if (previous.key == entry.key) {
          duplicate = true;
          break;
        }
      }
      if (duplicate) {
        entry.key += "-" + std::to_string(index + 1);
      }
    }
    entry.chunk_frames = static_cast<std::size_t>(std::max<std::int64_t>(
        1, static_cast<std::int64_t>(entry.audio.sample_rate) *
               static_cast<std::int64_t>(config.chunk_ms) / 1000));
    entry.chunk_count = (entry.audio.frame_count() + entry.chunk_frames - 1) /
                        entry.chunk_frames;
    loaded.push_back(std::move(entry));
  }

  for (std::size_t index = 0; index < loaded.size(); ++index) {
    StreamInfo info;
    info.key = loaded[index].key;
    info.speaker = streams[index].speaker;
    info.format.sample_rate = loaded[index].audio.sample_rate;
    info.format.channels = loaded[index].audio.channels;
    info.start_time = Timestamp{config.base_time_ms + streams[index].start_ms};
    engine.start_stream(info);
  }

  std::priority_queue<Chunk, std::vector<Chunk>, LaterChunk> queue;
  for (std::size_t index = 0; index < loaded.size(); ++index) {
    if (loaded[index].chunk_count == 0) {
      continue;
    }
    const std::size_t frames =
        std::min(loaded[index].chunk_frames, loaded[index].audio.frame_count());
    queue.push(Chunk{loaded[index].start_ms, index, 0, frames});
  }

  std::int64_t last_flush_time = 0;

  while (!queue.empty()) {
    const Chunk chunk = queue.top();
    queue.pop();

    if (config.flush_interval_ms <= 0 ||
        chunk.time_ms >= last_flush_time + config.flush_interval_ms) {
      engine.flush();
      last_flush_time = chunk.time_ms;
    }

    Loaded &entry = loaded[chunk.stream];
    const std::size_t channels = static_cast<std::size_t>(entry.audio.channels);
    const std::size_t first_sample = chunk.offset * channels;
    const std::size_t sample_count = chunk.frames * channels;
    std::vector<float> samples(
        entry.audio.samples.begin() + static_cast<std::ptrdiff_t>(first_sample),
        entry.audio.samples.begin() +
            static_cast<std::ptrdiff_t>(first_sample + sample_count));

    engine.push_audio(entry.key, std::move(samples),
                      static_cast<std::int64_t>(chunk.offset));
    stats.chunks++;
    stats.frames += chunk.frames;

    const std::size_t next_offset = chunk.offset + chunk.frames;
    if (next_offset < entry.audio.frame_count()) {
      const std::size_t next_frames =
          std::min(entry.chunk_frames, entry.audio.frame_count() - next_offset);
      const std::int64_t next_time =
          entry.start_ms +
          static_cast<std::int64_t>(
              next_offset * 1000ull /
              static_cast<unsigned long long>(entry.audio.sample_rate));
      queue.push(Chunk{next_time, chunk.stream, next_offset, next_frames});
    }
  }

  engine.flush();
  for (std::size_t index = 0; index < loaded.size(); ++index) {
    engine.end_stream(loaded[index].key);
  }
  engine.flush();

  Logger::instance().info("replay fed " + std::to_string(stats.streams) +
                          " streams, " + std::to_string(stats.chunks) +
                          " chunks, " + std::to_string(stats.frames) +
                          " frames");
  return stats;
}

} // namespace oorin::stt
