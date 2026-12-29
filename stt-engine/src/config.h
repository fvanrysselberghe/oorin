#pragma once

#include "log.h"

#include <cstdint>
#include <string>

namespace oorin::stt {

struct Config {
  std::string language = "nl";

  std::string listen_host = "127.0.0.1";
  std::uint16_t listen_port = 8767;

  bool conversation_enabled = true;
  std::string conversation_host = "127.0.0.1";
  std::uint16_t conversation_port = 8766;

  std::string jsonl_path;
  std::string session_id;

  std::string asr = "auto"; // auto | audio_cpp | scripted
  std::string model_path;
  std::string model_spec_override;
  std::string backend = "cpu";
  int device = 0;
  int threads = 4;

  double chunk_seconds = 2.0;
  double partial_seconds = 0.5;

  int max_sentences = 3;
  int silence_gap_ms = 3000;
  int order_hold_ms = 100;

  LogLevel log_level = LogLevel::info;
  bool inline_execution = false;

  std::string config_path;
  bool help = false;
  bool version = false;
};

// Throws std::runtime_error on an unknown flag or an invalid value.
Config parse_config(int argc, char **argv);
std::string usage_text();

// Loads a JSON config file into `config`. Unknown keys are rejected so typos
// do not silently fall back to defaults.
void load_config_file(const std::string &path, Config &config);

} // namespace oorin::stt
