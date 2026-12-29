#include "asr_audio_cpp.h"

#include "log.h"

#include "engine/framework/core/backend.h"
#include "engine/framework/runtime/model.h"
#include "engine/framework/runtime/registry.h"
#include "engine/framework/runtime/session.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace oorin::stt {
namespace {

engine::core::BackendType parse_backend(const std::string &value) {
  if (value == "cpu") {
    return engine::core::BackendType::Cpu;
  }
  if (value == "cuda") {
    return engine::core::BackendType::Cuda;
  }
  if (value == "hip" || value == "rocm") {
    return engine::core::BackendType::Hip;
  }
  if (value == "vulkan") {
    return engine::core::BackendType::Vulkan;
  }
  if (value == "metal") {
    return engine::core::BackendType::Metal;
  }
  if (value == "webgpu") {
    return engine::core::BackendType::WebGPU;
  }
  if (value == "sycl") {
    return engine::core::BackendType::Sycl;
  }
  if (value == "best") {
    return engine::core::BackendType::BestAvailable;
  }
  throw std::runtime_error("unsupported audio.cpp backend: " + value);
}

Word convert_word(const StreamInfo &info,
                  const engine::runtime::WordTimestamp &value) {
  return make_word(info, value.word, value.span.start_sample,
                   value.span.end_sample, value.confidence);
}

std::vector<Word>
convert_words(const StreamInfo &info,
              const std::vector<engine::runtime::WordTimestamp> &values) {
  std::vector<Word> words;
  words.reserve(values.size());
  for (const auto &value : values) {
    words.push_back(convert_word(info, value));
  }
  return words;
}

class AudioCppSession final : public ITranscriptionSession {
public:
  AudioCppSession(StreamInfo info, const AudioCppConfig &config,
                  std::unique_ptr<engine::runtime::IVoiceTaskSession> base,
                  AsrUpdateCallback callback)
      : info_(std::move(info)), callback_(std::move(callback)),
        base_(std::move(base)) {
    streaming_ = dynamic_cast<engine::runtime::IStreamingVoiceTaskSession *>(
        base_.get());
    if (streaming_ == nullptr) {
      throw std::runtime_error(
          "cohere_asr2 did not create a streaming ASR session");
    }

    engine::runtime::TaskRequest request;
    request.options["language"] = config.language;
    request.options["audio_chunk_mode"] = config.chunk_mode;
    request.options["audio_chunk_duration_sec"] =
        std::to_string(config.chunk_seconds);
    request.options["streaming_partial_interval_sec"] =
        std::to_string(config.partial_seconds);
    request.options["return_timestamps"] = "true";
    request.options["transcript_mode"] = "verbatim";
    request_ = std::move(request);

    streaming_->set_stream_event_sink(
        [this](const engine::runtime::StreamEvent &event) {
          handle_event(event);
        });
    base_->prepare(engine::runtime::build_preparation_request(request_));
    streaming_->start_stream(request_);
  }

  ~AudioCppSession() override {
    if (streaming_ != nullptr) {
      streaming_->set_stream_event_sink({});
    }
  }

  void push_audio(const float *samples, std::size_t frame_count,
                  std::int64_t first_frame) override {
    if (finished_) {
      return;
    }
    if (samples == nullptr && frame_count > 0) {
      throw std::runtime_error("audio samples must not be null");
    }
    engine::runtime::AudioChunk chunk;
    chunk.sample_rate = info_.format.sample_rate;
    chunk.channels = info_.format.channels;
    chunk.start_sample = first_frame;
    const std::size_t sample_count =
        frame_count * static_cast<std::size_t>(info_.format.channels);
    chunk.samples.assign(samples, samples + sample_count);
    streaming_->process_audio_chunk(std::move(chunk));
  }

  void finish() override {
    if (finished_) {
      return;
    }
    finished_ = true;

    engine::runtime::TaskResult result = streaming_->finish_stream();
    if (!result.word_timestamps.empty()) {
      words_ = convert_words(info_, result.word_timestamps);
    }
    if (result.text_output.has_value()) {
      committed_text_ = result.text_output->text;
    }
    snapshot_.reset();
    publish(true);
    if (streaming_ != nullptr) {
      streaming_->set_stream_event_sink({});
    }
  }

private:
  void handle_event(const engine::runtime::StreamEvent &event) {
    if (!event.word_timestamps.empty()) {
      switch (event.word_timestamps_update) {
      case engine::runtime::WordTimestampsUpdate::Append:
        for (const auto &value : event.word_timestamps) {
          words_.push_back(convert_word(info_, value));
        }
        break;
      case engine::runtime::WordTimestampsUpdate::Replace:
      case engine::runtime::WordTimestampsUpdate::ReplaceFinal:
        words_ = convert_words(info_, event.word_timestamps);
        break;
      }
    }
    if (event.partial_text.has_value()) {
      committed_text_ += event.partial_text->text;
    }
    if (event.partial_text_snapshot.has_value()) {
      snapshot_ = event.partial_text_snapshot->text;
    }
    publish(false);
  }

  void publish(bool final) {
    AsrUpdate update;
    update.words = words_;
    update.committed_text = committed_text_;
    update.provisional_text = snapshot_;
    update.final = final;
    if (callback_) {
      callback_(update);
    }
  }

  StreamInfo info_;
  AsrUpdateCallback callback_;
  std::unique_ptr<engine::runtime::IVoiceTaskSession> base_;
  engine::runtime::IStreamingVoiceTaskSession *streaming_ = nullptr;
  engine::runtime::TaskRequest request_;
  std::vector<Word> words_;
  std::string committed_text_;
  std::optional<std::string> snapshot_;
  bool finished_ = false;
};

class AudioCppTranscriber final : public ITranscriber {
public:
  explicit AudioCppTranscriber(const AudioCppConfig &config) : config_(config) {
    if (config_.model_path.empty()) {
      throw std::runtime_error("audio.cpp model path is empty");
    }

    registry_ = engine::runtime::make_default_registry();

    std::filesystem::path model_path(config_.model_path);
    if (std::filesystem::is_directory(model_path)) {
      std::vector<std::filesystem::path> candidates;
      for (const auto &entry :
           std::filesystem::directory_iterator(model_path)) {
        if (entry.is_regular_file() && entry.path().extension() == ".gguf") {
          candidates.push_back(entry.path());
        }
      }
      if (candidates.size() != 1) {
        throw std::runtime_error(
            "model directory must contain exactly one .gguf file: " +
            model_path.string());
      }
      model_path = candidates.front();
    }

    engine::runtime::ModelLoadRequest request;
    request.model_path = model_path;
    request.family_hint = config_.family;
    if (!config_.model_spec_override.empty()) {
      request.model_spec_override =
          std::filesystem::path(config_.model_spec_override);
    }
    model_ = registry_.load(request);
    if (!model_) {
      throw std::runtime_error("audio.cpp returned no model");
    }

    bool asr_streaming = false;
    for (const auto &capability : model_->capabilities().supported_tasks) {
      if (capability.task != engine::runtime::VoiceTaskKind::Asr) {
        continue;
      }
      for (const auto mode : capability.modes) {
        if (mode == engine::runtime::RunMode::Streaming) {
          asr_streaming = true;
        }
      }
    }
    if (!asr_streaming) {
      throw std::runtime_error(
          "model does not support streaming ASR; cohere_asr2 is required");
    }

    session_options_.backend.type = parse_backend(config_.backend);
    session_options_.backend.device = config_.device;
    session_options_.backend.threads = config_.threads;
    session_options_.options = config_.session_options;

    Logger::instance().info(
        "audio.cpp model loaded: " + model_->metadata().family + " (" +
        model_->metadata().variant + ")");
  }

  std::unique_ptr<ITranscriptionSession>
  create(const StreamInfo &stream, AsrUpdateCallback callback) override {
    std::unique_ptr<engine::runtime::IVoiceTaskSession> base;
    {
      const std::lock_guard<std::mutex> lock(create_mutex_);
      base = model_->create_task_session({engine::runtime::VoiceTaskKind::Asr,
                                          engine::runtime::RunMode::Streaming},
                                         session_options_);
    }
    engine::runtime::finish_model_load_trace();
    return std::make_unique<AudioCppSession>(stream, config_, std::move(base),
                                             std::move(callback));
  }

  std::string name() const override { return "audio_cpp"; }

private:
  AudioCppConfig config_;
  engine::runtime::ModelRegistry registry_;
  std::unique_ptr<engine::runtime::ILoadedVoiceModel> model_;
  engine::runtime::SessionOptions session_options_;
  std::mutex create_mutex_;
};

} // namespace

std::unique_ptr<ITranscriber>
make_audio_cpp_transcriber(const AudioCppConfig &config) {
  return std::make_unique<AudioCppTranscriber>(config);
}

} // namespace oorin::stt
