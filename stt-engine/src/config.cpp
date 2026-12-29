#include "config.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <fstream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace oorin::stt {
namespace {

using json = nlohmann::json;

std::string generate_session_id() {
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  std::random_device device;
  std::mt19937 generator(device());
  std::uniform_int_distribution<int> distribution(0, 0xffff);
  std::ostringstream stream;
  stream << "live-" << std::hex << now << '-' << distribution(generator);
  return stream.str();
}

int parse_int(const std::string &value, const std::string &flag) {
  try {
    std::size_t consumed = 0;
    const int result = std::stoi(value, &consumed);
    if (consumed != value.size()) {
      throw std::invalid_argument("trailing characters");
    }
    return result;
  } catch (const std::exception &) {
    throw std::runtime_error("invalid integer for " + flag + ": '" + value +
                             "'");
  }
}

double parse_double(const std::string &value, const std::string &flag) {
  try {
    std::size_t consumed = 0;
    const double result = std::stod(value, &consumed);
    if (consumed != value.size()) {
      throw std::invalid_argument("trailing characters");
    }
    return result;
  } catch (const std::exception &) {
    throw std::runtime_error("invalid number for " + flag + ": '" + value +
                             "'");
  }
}

std::string read_file(const std::string &path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot open config file: " + path);
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

std::string json_string(const json &object, const char *key,
                        const std::string &fallback) {
  const auto iterator = object.find(key);
  if (iterator == object.end()) {
    return fallback;
  }
  if (!iterator->is_string()) {
    throw std::runtime_error(std::string("config field '") + key +
                             "' must be a string");
  }
  return iterator->get<std::string>();
}

bool json_bool(const json &object, const char *key, bool fallback) {
  const auto iterator = object.find(key);
  if (iterator == object.end()) {
    return fallback;
  }
  if (!iterator->is_boolean()) {
    throw std::runtime_error(std::string("config field '") + key +
                             "' must be a boolean");
  }
  return iterator->get<bool>();
}

int json_int(const json &object, const char *key, int fallback) {
  const auto iterator = object.find(key);
  if (iterator == object.end()) {
    return fallback;
  }
  if (!iterator->is_number_integer()) {
    throw std::runtime_error(std::string("config field '") + key +
                             "' must be an integer");
  }
  return iterator->get<int>();
}

double json_double(const json &object, const char *key, double fallback) {
  const auto iterator = object.find(key);
  if (iterator == object.end()) {
    return fallback;
  }
  if (!iterator->is_number()) {
    throw std::runtime_error(std::string("config field '") + key +
                             "' must be a number");
  }
  return iterator->get<double>();
}

void reject_unknown(const json &object,
                    const std::vector<std::string> &allowed) {
  for (auto iterator = object.begin(); iterator != object.end(); ++iterator) {
    bool known = false;
    for (const auto &key : allowed) {
      if (iterator.key() == key) {
        known = true;
        break;
      }
    }
    if (!known) {
      throw std::runtime_error("unknown config field '" + iterator.key() + "'");
    }
  }
}

void validate(Config &config) {
  if (config.language.empty()) {
    throw std::runtime_error("language must not be empty");
  }
  if (config.asr != "auto" && config.asr != "audio_cpp" &&
      config.asr != "scripted") {
    throw std::runtime_error("asr must be one of auto, audio_cpp, scripted");
  }
  if (config.asr == "audio_cpp" && config.model_path.empty()) {
    throw std::runtime_error("--asr audio_cpp requires --model");
  }
  if (config.listen_port == 0) {
    // Ephemeral port is useful for tests; not an error.
  }
  if (config.threads <= 0) {
    throw std::runtime_error("threads must be positive");
  }
  if (config.device < 0) {
    throw std::runtime_error("device must not be negative");
  }
  if (config.chunk_seconds <= 0.0 || config.chunk_seconds > 35.0) {
    throw std::runtime_error("chunk_seconds must be in (0, 35]");
  }
  if (config.partial_seconds != 0.0 &&
      (config.partial_seconds < 0.02 || config.partial_seconds > 5.0)) {
    throw std::runtime_error("partial_seconds must be 0 or between 0.02 and 5");
  }
  if (config.max_sentences < 1) {
    throw std::runtime_error("max_sentences must be at least 1");
  }
  if (config.silence_gap_ms < 0) {
    throw std::runtime_error("silence_gap_ms must not be negative");
  }
  if (config.order_hold_ms < 0) {
    throw std::runtime_error("order_hold_ms must not be negative");
  }
  if (config.session_id.empty()) {
    config.session_id = generate_session_id();
  }
}

} // namespace

void load_config_file(const std::string &path, Config &config) {
  json value;
  try {
    value = json::parse(read_file(path));
  } catch (const std::exception &exception) {
    throw std::runtime_error("cannot parse config file '" + path +
                             "': " + exception.what());
  }
  if (!value.is_object()) {
    throw std::runtime_error("config file root must be an object");
  }

  reject_unknown(value, {"language",
                         "listen_host",
                         "listen_port",
                         "conversation_enabled",
                         "conversation_host",
                         "conversation_port",
                         "jsonl_path",
                         "session_id",
                         "asr",
                         "model",
                         "model_spec_override",
                         "backend",
                         "device",
                         "threads",
                         "chunk_seconds",
                         "partial_seconds",
                         "max_sentences",
                         "silence_gap_ms",
                         "order_hold_ms",
                         "log_level"});

  config.language = json_string(value, "language", config.language);
  config.listen_host = json_string(value, "listen_host", config.listen_host);
  const int listen_port = json_int(value, "listen_port", config.listen_port);
  if (listen_port < 0 || listen_port > 65535) {
    throw std::runtime_error("config listen_port must be in 0..65535");
  }
  config.listen_port = static_cast<std::uint16_t>(listen_port);
  config.conversation_enabled =
      json_bool(value, "conversation_enabled", config.conversation_enabled);
  config.conversation_host =
      json_string(value, "conversation_host", config.conversation_host);
  const int conversation_port =
      json_int(value, "conversation_port", config.conversation_port);
  if (conversation_port < 0 || conversation_port > 65535) {
    throw std::runtime_error("config conversation_port must be in 0..65535");
  }
  config.conversation_port = static_cast<std::uint16_t>(conversation_port);
  config.jsonl_path = json_string(value, "jsonl_path", config.jsonl_path);
  config.session_id = json_string(value, "session_id", config.session_id);
  config.asr = json_string(value, "asr", config.asr);
  config.model_path = json_string(value, "model", config.model_path);
  config.model_spec_override =
      json_string(value, "model_spec_override", config.model_spec_override);
  config.backend = json_string(value, "backend", config.backend);
  config.device = json_int(value, "device", config.device);
  config.threads = json_int(value, "threads", config.threads);
  config.chunk_seconds =
      json_double(value, "chunk_seconds", config.chunk_seconds);
  config.partial_seconds =
      json_double(value, "partial_seconds", config.partial_seconds);
  config.max_sentences = json_int(value, "max_sentences", config.max_sentences);
  config.silence_gap_ms =
      json_int(value, "silence_gap_ms", config.silence_gap_ms);
  config.order_hold_ms = json_int(value, "order_hold_ms", config.order_hold_ms);

  const std::string level = json_string(value, "log_level", "info");
  if (!parse_log_level(level, config.log_level)) {
    throw std::runtime_error("invalid log_level '" + level + "'");
  }
  config.config_path = path;
}

Config parse_config(int argc, char **argv) {
  Config config;

  // The config file is loaded first so explicit flags override it.
  for (int index = 1; index < argc; ++index) {
    const std::string argument = argv[index];
    std::string path;
    if (argument == "--config") {
      if (index + 1 >= argc) {
        throw std::runtime_error("--config requires a path");
      }
      path = argv[++index];
    } else if (argument.rfind("--config=", 0) == 0) {
      path = argument.substr(std::string("--config=").size());
    }
    if (!path.empty()) {
      load_config_file(path, config);
    }
  }

  for (int index = 1; index < argc; ++index) {
    std::string argument = argv[index];
    std::string value;
    bool has_value = false;

    const auto equals = argument.find('=');
    if (equals != std::string::npos && argument.rfind("--", 0) == 0) {
      value = argument.substr(equals + 1);
      argument = argument.substr(0, equals);
      has_value = true;
    }

    auto take_value = [&]() -> std::string {
      if (has_value) {
        has_value = false;
        return value;
      }
      if (index + 1 >= argc) {
        throw std::runtime_error(argument + " requires a value");
      }
      return argv[++index];
    };

    if (argument == "--help" || argument == "-h") {
      config.help = true;
    } else if (argument == "--version") {
      config.version = true;
    } else if (argument == "--config") {
      if (!has_value) {
        ++index; // already consumed in the first pass
      }
    } else if (argument == "--language") {
      config.language = take_value();
    } else if (argument == "--listen-host") {
      config.listen_host = take_value();
    } else if (argument == "--listen-port") {
      const int port = parse_int(take_value(), argument);
      if (port < 0 || port > 65535) {
        throw std::runtime_error("listen-port must be in 0..65535");
      }
      config.listen_port = static_cast<std::uint16_t>(port);
    } else if (argument == "--conversation-host") {
      config.conversation_host = take_value();
    } else if (argument == "--conversation-port") {
      const int port = parse_int(take_value(), argument);
      if (port < 0 || port > 65535) {
        throw std::runtime_error("conversation-port must be in 0..65535");
      }
      config.conversation_port = static_cast<std::uint16_t>(port);
    } else if (argument == "--no-conversation") {
      config.conversation_enabled = false;
    } else if (argument == "--conversation") {
      config.conversation_enabled = true;
    } else if (argument == "--jsonl") {
      config.jsonl_path = take_value();
    } else if (argument == "--session-id") {
      config.session_id = take_value();
    } else if (argument == "--asr") {
      config.asr = take_value();
    } else if (argument == "--model") {
      config.model_path = take_value();
    } else if (argument == "--model-spec") {
      config.model_spec_override = take_value();
    } else if (argument == "--backend") {
      config.backend = take_value();
    } else if (argument == "--device") {
      config.device = parse_int(take_value(), argument);
    } else if (argument == "--threads") {
      config.threads = parse_int(take_value(), argument);
    } else if (argument == "--chunk-seconds") {
      config.chunk_seconds = parse_double(take_value(), argument);
    } else if (argument == "--partial-seconds") {
      config.partial_seconds = parse_double(take_value(), argument);
    } else if (argument == "--max-sentences") {
      config.max_sentences = parse_int(take_value(), argument);
    } else if (argument == "--silence-gap-ms") {
      config.silence_gap_ms = parse_int(take_value(), argument);
    } else if (argument == "--order-hold-ms") {
      config.order_hold_ms = parse_int(take_value(), argument);
    } else if (argument == "--log-level") {
      const std::string level = take_value();
      if (!parse_log_level(level, config.log_level)) {
        throw std::runtime_error("invalid log-level '" + level + "'");
      }
    } else if (argument == "--inline") {
      config.inline_execution = true;
    } else if (argument.rfind("--", 0) == 0) {
      throw std::runtime_error("unknown flag: " + argument);
    } else {
      throw std::runtime_error("unexpected argument: " + argument);
    }
  }

  validate(config);
  return config;
}

std::string usage_text() {
  return R"(oorin-stt-engine - live speech-to-text balloons

Usage:
  oorin-stt-engine [options]

Configuration:
  --config <path>            JSON config file; CLI flags override it
  --language <code>          Recognition language (default: nl)
  --session-id <id>          Conversation session id (default: generated)

Input:
  --listen-host <host>       Ingest bind host (default: 127.0.0.1)
  --listen-port <port>       Ingest TCP port (default: 8767, 0 = ephemeral)

Output:
  --conversation             Enable conversation-server output (default)
  --no-conversation          Disable conversation-server output
  --conversation-host <h>    Conversation ingest host (default: 127.0.0.1)
  --conversation-port <p>    Conversation ingest port (default: 8766)
  --jsonl <path>             Also write the complete output as JSON lines

ASR:
  --asr <mode>               auto | audio_cpp | scripted (default: auto)
  --model <path>             audio.cpp GGUF model path
  --model-spec <path>        Optional audio.cpp model spec override
  --backend <name>           cpu | cuda | hip | vulkan | metal | webgpu | sycl | best
  --device <index>           Backend device index (default: 0)
  --threads <n>              CPU threads (default: 4)
  --chunk-seconds <s>        Committed audio window in seconds (default: 2.0)
  --partial-seconds <s>      Provisional snapshot interval, 0 disables (default: 0.5)

Balloons:
  --max-sentences <n>        Maximum sentences per balloon (default: 3)
  --silence-gap-ms <ms>      Same-speaker gap that closes a balloon (default: 3000)
  --order-hold-ms <ms>       Balloon ordering window (default: 100, 0 = manual flush)

Diagnostics:
  --log-level <level>        debug | info | warn | error (default: info)
  --inline                   Process audio inline (tests and replay)
  --help, -h                 Show this help
  --version                  Show the version
)";
}

} // namespace oorin::stt
