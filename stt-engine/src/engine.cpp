#include "engine.h"

#include "balloonizer.h"
#include "log.h"
#include "ordered_output.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace oorin::stt {
namespace {

EpochMs now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string sanitize_id(std::string_view value) {
  std::string result;
  result.reserve(value.size());
  bool last_dash = false;
  for (char character : value) {
    const unsigned char byte = static_cast<unsigned char>(character);
    if (std::isalnum(byte) != 0) {
      result.push_back(character);
      last_dash = false;
    } else if (!last_dash) {
      result.push_back('-');
      last_dash = true;
    }
  }
  while (!result.empty() && result.back() == '-') {
    result.pop_back();
  }
  return result;
}

} // namespace

class StreamProcessor {
public:
  StreamProcessor(StreamInfo info, std::string id_prefix,
                  const EngineConfig &config,
                  std::shared_ptr<ITranscriber> transcriber,
                  std::function<void(const Balloon &)> publish,
                  bool inline_mode)
      : info_(std::move(info)), channels_(info_.format.channels),
        sample_rate_(info_.format.sample_rate), inline_mode_(inline_mode),
        max_queue_frames_(static_cast<std::int64_t>(config.max_queued_seconds) *
                          sample_rate_),
        max_gap_frames_(static_cast<std::int64_t>(config.max_gap_fill_ms) *
                        sample_rate_ / 1000) {
    BalloonConfig balloon_config = config.balloon;
    balloon_config.language = config.language;
    balloonizer_ = std::make_unique<Balloonizer>(
        info_.speaker, std::move(id_prefix), std::move(balloon_config),
        [publish = std::move(publish)](const Balloon &balloon) {
          if (publish) {
            publish(balloon);
          }
        });

    session_ = transcriber->create(info_, [this](const AsrUpdate &update) {
      balloonizer_->apply(update);
    });

    if (!inline_mode_) {
      worker_ = std::thread([this] { run(); });
    }
  }

  ~StreamProcessor() { finish(); }

  const StreamInfo &info() const noexcept { return info_; }

  void push(std::vector<float> samples, std::int64_t first_frame) {
    if (samples.empty()) {
      return;
    }
    if (samples.size() % static_cast<std::size_t>(channels_) != 0) {
      throw std::runtime_error(
          "audio sample count is not a multiple of channels");
    }
    const std::int64_t frame_count =
        static_cast<std::int64_t>(samples.size()) / channels_;
    if (first_frame < 0) {
      throw std::runtime_error("first_frame must not be negative");
    }

    std::int64_t gap = 0;
    {
      const std::lock_guard<std::mutex> lock(push_mutex_);
      if (failed_) {
        throw std::runtime_error(failure_);
      }
      if (first_frame < expected_frame_) {
        throw std::runtime_error(
            "audio fragment overlaps or precedes the stream position");
      }
      gap = first_frame - expected_frame_;
      if (gap > max_gap_frames_) {
        throw std::runtime_error("audio gap is too large to fill");
      }
      if (queued_frames_ + gap + frame_count > max_queue_frames_) {
        throw std::runtime_error("stream audio queue is full");
      }
      queued_frames_ += gap + frame_count;
      expected_frame_ = first_frame + frame_count;
    }

    if (inline_mode_) {
      if (gap > 0) {
        push_silence(gap, first_frame - gap);
      }
      process_audio(std::move(samples), first_frame);
      {
        const std::lock_guard<std::mutex> lock(push_mutex_);
        queued_frames_ -= gap + frame_count;
      }
      return;
    }

    {
      const std::lock_guard<std::mutex> lock(queue_mutex_);
      if (gap > 0) {
        queue_.push_back(
            Command{CommandKind::silence, {}, first_frame - gap, gap});
      }
      queue_.push_back(
          Command{CommandKind::audio, std::move(samples), first_frame, 0});
    }
    wake_.notify_one();
  }

  void finish() {
    if (finished_.exchange(true)) {
      if (worker_.joinable()) {
        worker_.join();
      }
      return;
    }

    if (inline_mode_) {
      process_finish();
      return;
    }

    {
      const std::lock_guard<std::mutex> lock(queue_mutex_);
      queue_.push_back(Command{CommandKind::finish, {}, 0, 0});
    }
    wake_.notify_one();
    if (worker_.joinable()) {
      worker_.join();
    }
  }

private:
  enum class CommandKind { silence, audio, finish };

  struct Command {
    CommandKind kind = CommandKind::audio;
    std::vector<float> samples;
    std::int64_t first_frame = 0;
    std::int64_t silence_frames = 0;
  };

  void run() {
    while (true) {
      Command command;
      {
        std::unique_lock<std::mutex> lock(queue_mutex_);
        wake_.wait(lock, [this] { return !queue_.empty(); });
        command = std::move(queue_.front());
        queue_.pop_front();
      }
      if (command.kind == CommandKind::finish) {
        process_finish();
        return;
      }
      if (command.kind == CommandKind::silence) {
        push_silence(command.silence_frames, command.first_frame);
        consumed_frame_ = command.first_frame + command.silence_frames;
        {
          const std::lock_guard<std::mutex> lock(push_mutex_);
          queued_frames_ -= command.silence_frames;
        }
        continue;
      }
      const std::int64_t frames =
          static_cast<std::int64_t>(command.samples.size()) / channels_;
      process_audio(std::move(command.samples), command.first_frame);
      consumed_frame_ = command.first_frame + frames;
      {
        const std::lock_guard<std::mutex> lock(push_mutex_);
        queued_frames_ -= frames;
      }
    }
  }

  void push_silence(std::int64_t frames, std::int64_t first_frame) {
    if (frames <= 0) {
      return;
    }
    constexpr std::int64_t kChunkFrames = 4096;
    std::vector<float> silence(static_cast<std::size_t>(kChunkFrames) *
                                   static_cast<std::size_t>(channels_),
                               0.0f);
    while (frames > 0) {
      const std::int64_t chunk = std::min(frames, kChunkFrames);
      session_->push_audio(silence.data(), static_cast<std::size_t>(chunk),
                           first_frame);
      first_frame += chunk;
      frames -= chunk;
    }
  }

  void process_audio(std::vector<float> samples, std::int64_t first_frame) {
    if (failed_) {
      return;
    }
    const std::size_t frames =
        samples.size() / static_cast<std::size_t>(channels_);
    try {
      session_->push_audio(samples.data(), frames, first_frame);
    } catch (const std::exception &exception) {
      fail(std::string("ASR failed: ") + exception.what());
    }
  }

  void process_finish() {
    if (!failed_) {
      try {
        session_->finish();
      } catch (const std::exception &exception) {
        fail(std::string("ASR finish failed: ") + exception.what());
      }
    }
    if (balloonizer_) {
      balloonizer_->finalize();
    }
  }

  void fail(std::string message) {
    {
      const std::lock_guard<std::mutex> lock(push_mutex_);
      failed_ = true;
      failure_ = std::move(message);
    }
    Logger::instance().error("stream " + info_.key + ": " + failure_);
    if (balloonizer_) {
      balloonizer_->finalize();
    }
  }

  StreamInfo info_;
  int channels_ = 1;
  int sample_rate_ = 16000;
  bool inline_mode_ = false;
  std::int64_t max_queue_frames_ = 0;
  std::int64_t max_gap_frames_ = 0;

  std::unique_ptr<ITranscriptionSession> session_;
  std::unique_ptr<Balloonizer> balloonizer_;

  std::mutex push_mutex_;
  std::int64_t expected_frame_ = 0;
  std::int64_t queued_frames_ = 0;
  bool failed_ = false;
  std::string failure_;

  std::mutex queue_mutex_;
  std::condition_variable wake_;
  std::deque<Command> queue_;
  std::thread worker_;
  std::int64_t consumed_frame_ = 0;
  std::atomic<bool> finished_{false};
};

struct Engine::Impl {
  Impl(EngineConfig value, std::shared_ptr<ITranscriber> asr,
       std::shared_ptr<IBalloonSink> balloon_sink)
      : config(std::move(value)), transcriber(std::move(asr)),
        sink(std::move(balloon_sink)) {}

  void start() {
    if (started) {
      return;
    }
    session.id = config.session_id;
    session.started_at = Timestamp{now_ms()};
    output = std::make_unique<OrderedOutput>(sink, config.order_hold_ms);
    output->session_start(session);
    started = true;
  }

  void stop() {
    if (!started) {
      return;
    }
    std::map<std::string, std::shared_ptr<StreamProcessor>> finishing;
    {
      const std::lock_guard<std::mutex> lock(streams_mutex);
      finishing.swap(streams);
    }
    for (auto &entry : finishing) {
      entry.second->finish();
    }
    output->flush();
    session.ended_at = Timestamp{now_ms()};
    output->session_end(session);
    output.reset();
    started = false;
  }

  void start_stream(const StreamInfo &info) {
    if (!started) {
      throw std::runtime_error("engine is not started");
    }
    if (info.key.empty()) {
      throw std::runtime_error("stream key must not be empty");
    }
    if (info.format.sample_rate < 1000 || info.format.sample_rate > 384000) {
      throw std::runtime_error("invalid stream sample rate");
    }
    if (info.format.channels < 1 || info.format.channels > 8) {
      throw std::runtime_error("invalid stream channel count");
    }

    auto publish = [this](const Balloon &balloon) {
      if (output) {
        output->publish(balloon);
        if (config.order_hold_ms == 0 && config.flush_on_publish) {
          output->flush();
        }
      }
    };

    std::string prefix = sanitize_id(info.speaker.id);
    if (prefix.empty()) {
      prefix = sanitize_id(info.key);
    }
    if (prefix.empty()) {
      prefix = "stream";
    }

    {
      const std::lock_guard<std::mutex> lock(streams_mutex);
      if (streams.find(info.key) != streams.end()) {
        throw std::runtime_error("duplicate stream key " + info.key);
      }
      const int serial = ++prefix_serials[prefix];
      if (serial > 1) {
        prefix += "-" + std::to_string(serial);
      }
    }

    auto processor = std::make_shared<StreamProcessor>(
        info, prefix, config, transcriber, std::move(publish),
        config.inline_execution);

    const std::lock_guard<std::mutex> lock(streams_mutex);
    if (streams.find(info.key) != streams.end()) {
      throw std::runtime_error("duplicate stream key " + info.key);
    }
    streams.emplace(info.key, std::move(processor));
    Logger::instance().info("stream " + info.key + " started for speaker " +
                            info.speaker.id);
  }

  std::shared_ptr<StreamProcessor> find(const std::string &key) {
    const std::lock_guard<std::mutex> lock(streams_mutex);
    const auto iterator = streams.find(key);
    if (iterator == streams.end()) {
      throw std::runtime_error("unknown stream " + key);
    }
    return iterator->second;
  }

  void end_stream(const std::string &key) {
    std::shared_ptr<StreamProcessor> processor;
    {
      const std::lock_guard<std::mutex> lock(streams_mutex);
      const auto iterator = streams.find(key);
      if (iterator == streams.end()) {
        return;
      }
      processor = std::move(iterator->second);
      streams.erase(iterator);
    }
    processor->finish();
    if (output) {
      output->flush();
    }
    Logger::instance().info("stream " + key + " ended");
  }

  std::size_t active_streams() const {
    const std::lock_guard<std::mutex> lock(streams_mutex);
    return streams.size();
  }

  EngineConfig config;
  std::shared_ptr<ITranscriber> transcriber;
  std::shared_ptr<IBalloonSink> sink;

  mutable std::mutex streams_mutex;
  std::map<std::string, std::shared_ptr<StreamProcessor>> streams;
  std::map<std::string, int> prefix_serials;
  std::unique_ptr<OrderedOutput> output;
  SessionInfo session;
  bool started = false;
};

Engine::Engine(EngineConfig config, std::shared_ptr<ITranscriber> transcriber,
               std::shared_ptr<IBalloonSink> sink)
    : impl_(std::make_unique<Impl>(std::move(config), std::move(transcriber),
                                   std::move(sink))) {}

Engine::~Engine() { impl_->stop(); }

void Engine::start() { impl_->start(); }

void Engine::stop() { impl_->stop(); }

void Engine::start_stream(const StreamInfo &info) { impl_->start_stream(info); }

void Engine::push_audio(const std::string &stream_key,
                        const float *interleaved_samples,
                        std::size_t frame_count, std::int64_t first_frame) {
  if (interleaved_samples == nullptr && frame_count > 0) {
    throw std::runtime_error("audio samples must not be null");
  }
  if (frame_count == 0) {
    return;
  }
  if (interleaved_samples == nullptr) {
    throw std::runtime_error("audio samples must not be null");
  }
  auto processor = impl_->find(stream_key);
  const int channels = processor->info().format.channels;
  std::vector<float> samples(
      interleaved_samples,
      interleaved_samples + static_cast<std::size_t>(frame_count) * channels);
  processor->push(std::move(samples), first_frame);
}

void Engine::push_audio(const std::string &stream_key,
                        std::vector<float> interleaved_samples,
                        std::int64_t first_frame) {
  auto processor = impl_->find(stream_key);
  processor->push(std::move(interleaved_samples), first_frame);
}

void Engine::end_stream(const std::string &stream_key) {
  impl_->end_stream(stream_key);
}

void Engine::flush() {
  if (impl_->output) {
    impl_->output->flush();
  }
}

std::size_t Engine::active_streams() const { return impl_->active_streams(); }

} // namespace oorin::stt
