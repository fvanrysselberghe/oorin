#include "config.h"

#include "test_helpers.h"

#include <gtest/gtest.h>

#include <initializer_list>
#include <string>
#include <vector>

namespace oorin::stt {
namespace {

Config parse(std::initializer_list<std::string> arguments) {
  std::vector<std::string> storage;
  storage.emplace_back("oorin-stt-engine");
  storage.insert(storage.end(), arguments.begin(), arguments.end());
  std::vector<char *> argv;
  argv.reserve(storage.size());
  for (auto &value : storage) {
    argv.push_back(value.data());
  }
  return parse_config(static_cast<int>(argv.size()), argv.data());
}

} // namespace

TEST(ConfigTest, Defaults) {
  const Config config = parse({});
  EXPECT_EQ(config.language, "nl");
  EXPECT_EQ(config.listen_host, "127.0.0.1");
  EXPECT_EQ(config.listen_port, 8767);
  EXPECT_TRUE(config.conversation_enabled);
  EXPECT_EQ(config.conversation_port, 8766);
  EXPECT_EQ(config.asr, "auto");
  EXPECT_EQ(config.max_sentences, 3);
  EXPECT_EQ(config.silence_gap_ms, 3000);
  EXPECT_EQ(config.chunk_seconds, 2.0);
  EXPECT_EQ(config.partial_seconds, 0.5);
  EXPECT_FALSE(config.session_id.empty());
}

TEST(ConfigTest, CliOverrides) {
  const Config config = parse(
      {"--language", "fr", "--listen-port=9000", "--no-conversation",
       "--max-sentences", "2", "--silence-gap-ms", "1500", "--chunk-seconds",
       "3.5", "--partial-seconds", "0", "--log-level", "debug"});
  EXPECT_EQ(config.language, "fr");
  EXPECT_EQ(config.listen_port, 9000);
  EXPECT_FALSE(config.conversation_enabled);
  EXPECT_EQ(config.max_sentences, 2);
  EXPECT_EQ(config.silence_gap_ms, 1500);
  EXPECT_EQ(config.chunk_seconds, 3.5);
  EXPECT_EQ(config.partial_seconds, 0.0);
  EXPECT_EQ(config.log_level, LogLevel::debug);
}

TEST(ConfigTest, ConfigFileThenCliOverride) {
  test::TempDir directory;
  const auto path = directory.file("engine.json");
  test::write_text(path, "{\"language\":\"fr\",\"listen_port\":9001}");

  const Config config = parse({"--config", path.string(), "--language", "de"});
  EXPECT_EQ(config.language, "de");
  EXPECT_EQ(config.listen_port, 9001);
}

TEST(ConfigTest, RejectsUnknownCliFlag) {
  EXPECT_THROW(parse({"--does-not-exist"}), std::runtime_error);
}

TEST(ConfigTest, RejectsUnknownConfigField) {
  test::TempDir directory;
  const auto path = directory.file("engine.json");
  const std::string text = "{\"typo\":true}";
  test::write_text(path, text);
  EXPECT_THROW(parse({"--config", path.string()}), std::runtime_error);
}

TEST(ConfigTest, RejectsOutOfRangeConfigPort) {
  test::TempDir directory;
  const auto path = directory.file("engine.json");
  test::write_text(path, "{\"listen_port\":70000}");
  EXPECT_THROW(parse({"--config", path.string()}), std::runtime_error);
}

TEST(ConfigTest, ValidatesRanges) {
  EXPECT_THROW(parse({"--chunk-seconds", "0"}), std::runtime_error);
  EXPECT_THROW(parse({"--partial-seconds", "0.01"}), std::runtime_error);
  EXPECT_THROW(parse({"--max-sentences", "0"}), std::runtime_error);
  EXPECT_THROW(parse({"--threads", "0"}), std::runtime_error);
  EXPECT_THROW(parse({"--listen-port", "70000"}), std::runtime_error);
}

TEST(ConfigTest, AudioCppRequiresModel) {
  EXPECT_THROW(parse({"--asr", "audio_cpp"}), std::runtime_error);
}

TEST(ConfigTest, HelpAndVersion) {
  EXPECT_TRUE(parse({"--help"}).help);
  EXPECT_TRUE(parse({"--version"}).version);
}

} // namespace oorin::stt
