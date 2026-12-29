#include "../asr.h"
#include "../engine.h"
#include "../log.h"
#include "../replay.h"
#include "../sink.h"

#if defined(OORIN_HAVE_AUDIO_CPP)
#include "asr_audio_cpp.hpp"
#endif

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using nlohmann::json;

struct Options {
  std::string manifest;
  std::string output;
  std::string asr = "auto";
  std::string model;
  std::string language;
  std::string log_level = "info";
  std::int64_t base_time_ms = -1;
  std::size_t chunk_ms = 20;
  int flush_interval_ms = 500;
};

std::string take_value(int &index, int argc, char **argv,
                       const std::string &flag) {
  if (index + 1 >= argc) {
    throw std::runtime_error(flag + " requires a value");
  }
  return argv[++index];
}

Options parse_options(int argc, char **argv) {
  Options options;
  for (int index = 1; index < argc; ++index) {
    const std::string argument = argv[index];
    if (argument == "--manifest") {
      options.manifest = take_value(index, argc, argv, argument);
    } else if (argument == "--output") {
      options.output = take_value(index, argc, argv, argument);
    } else if (argument == "--asr") {
      options.asr = take_value(index, argc, argv, argument);
    } else if (argument == "--model") {
      options.model = take_value(index, argc, argv, argument);
    } else if (argument == "--language") {
      options.language = take_value(index, argc, argv, argument);
    } else if (argument == "--log-level") {
      options.log_level = take_value(index, argc, argv, argument);
    } else if (argument == "--base-time-ms") {
      options.base_time_ms =
          std::stoll(take_value(index, argc, argv, argument));
    } else if (argument == "--chunk-ms") {
      options.chunk_ms = static_cast<std::size_t>(
          std::stoul(take_value(index, argc, argv, argument)));
    } else if (argument == "--flush-ms") {
      options.flush_interval_ms =
          std::stoi(take_value(index, argc, argv, argument));
    } else if (argument == "--help" || argument == "-h") {
      std::cout << "oorin-stt-replay --manifest <json> --output <jsonl> "
                   "[--asr auto|scripted|audio_cpp] [--model <path>] "
                   "[--flush-ms <ms>]\n";
      std::exit(0);
    } else {
      throw std::runtime_error("unknown flag: " + argument);
    }
  }
  if (options.manifest.empty()) {
    throw std::runtime_error("--manifest is required");
  }
  if (options.output.empty()) {
    throw std::runtime_error("--output is required");
  }
  return options;
}

std::string read_file(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot open " + path.string());
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

std::filesystem::path resolve(const std::filesystem::path &root,
                              const std::string &value) {
  const std::filesystem::path path(value);
  return path.is_absolute() ? path : root / path;
}

} // namespace

int main(int argc, char **argv) {
  using namespace oorin::stt;

  try {
    const Options options = parse_options(argc, argv);
    LogLevel level = LogLevel::info;
    if (!parse_log_level(options.log_level, level)) {
      throw std::runtime_error("invalid log level");
    }
    Logger::instance().set_level(level);

    const std::filesystem::path manifest_path =
        std::filesystem::absolute(options.manifest);
    const std::filesystem::path root = manifest_path.parent_path();

    json manifest;
    try {
      manifest = json::parse(read_file(manifest_path));
    } catch (const std::exception &exception) {
      throw std::runtime_error("cannot parse manifest: " +
                               std::string(exception.what()));
    }

    const std::string language =
        options.language.empty() ? manifest.value("language", std::string("nl"))
                                 : options.language;
    const std::int64_t base_time =
        options.base_time_ms >= 0
            ? options.base_time_ms
            : manifest.value("base_time_ms", std::int64_t{1767225600000});

    const auto &raw_streams = manifest.at("streams");
    if (!raw_streams.is_array() || raw_streams.empty()) {
      throw std::runtime_error("manifest streams must be a non-empty array");
    }

    std::vector<ReplayStream> streams;
    auto scripted = std::make_shared<ScriptedTranscriber>();
    scripted->set_language(language);

    for (const auto &raw : raw_streams) {
      ReplayStream stream;
      stream.file = resolve(root, raw.at("file").get<std::string>()).string();
      const auto &speaker = raw.at("speaker");
      stream.speaker.id = speaker.at("id").get<std::string>();
      stream.speaker.name = speaker.value("name", stream.speaker.id);
      stream.start_ms = raw.value("start_ms", std::int64_t{0});
      if (raw.contains("script")) {
        ScriptedScript script;
        for (const auto &word : raw.at("script")) {
          ScriptedWord value;
          value.text = word.at("text").get<std::string>();
          value.start_ms = word.at("start_ms").get<std::int64_t>();
          value.end_ms = word.at("end_ms").get<std::int64_t>();
          if (value.end_ms < value.start_ms) {
            throw std::runtime_error("script word end precedes start");
          }
          script.words.push_back(std::move(value));
        }
        scripted->add_script(stream.speaker.id, std::move(script));
      }
      streams.push_back(std::move(stream));
    }

    std::string mode = options.asr;
    if (mode == "auto") {
      mode = options.model.empty() ? "scripted" : "audio_cpp";
    }

    std::shared_ptr<ITranscriber> transcriber;
    if (mode == "scripted") {
      transcriber = scripted;
    } else if (mode == "audio_cpp") {
#if defined(OORIN_HAVE_AUDIO_CPP)
      if (options.model.empty()) {
        throw std::runtime_error("--asr audio_cpp requires --model");
      }
      AudioCppConfig asr_config;
      asr_config.model_path = options.model;
      asr_config.language = language;
      transcriber = make_audio_cpp_transcriber(asr_config);
#else
      throw std::runtime_error(
          "this build has no audio.cpp backend; rebuild with "
          "-DOOORIN_WITH_AUDIO_CPP=ON");
#endif
    } else {
      throw std::runtime_error("unsupported ASR mode: " + mode);
    }

    auto sink = std::make_shared<JsonlSink>(options.output);

    EngineConfig engine_config;
    engine_config.session_id = "replay-" + manifest_path.stem().string();
    engine_config.language = language;
    engine_config.balloon.language = language;
    engine_config.inline_execution = true;
    engine_config.order_hold_ms = 0;
    engine_config.flush_on_publish = false;

    Engine engine(engine_config, transcriber, sink);
    engine.start();

    ReplayConfig replay_config;
    replay_config.language = language;
    replay_config.base_time_ms = base_time;
    replay_config.chunk_ms = options.chunk_ms;
    replay_config.flush_interval_ms = options.flush_interval_ms;
    const ReplayStats stats = run_replay(replay_config, streams, engine);

    engine.stop();
    std::cout << "replay complete: " << stats.streams << " streams, "
              << stats.chunks << " chunks, " << stats.frames << " frames -> "
              << options.output << "\n";
    return 0;
  } catch (const std::exception &exception) {
    std::cerr << "oorin-stt-replay: " << exception.what() << "\n";
    return 2;
  }
}
