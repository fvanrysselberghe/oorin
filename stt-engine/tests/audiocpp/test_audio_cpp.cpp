#include "audiocpp/asr_audio_cpp.h"

#if defined(OORIN_HAVE_AUDIO_CPP)

#include "types.h"

#include "test_helpers.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace oorin::stt {

TEST(AudioCppTest, EmptyModelPathIsRejected) {
  AudioCppConfig config;
  EXPECT_THROW(make_audio_cpp_transcriber(config), std::runtime_error);
}

TEST(AudioCppTest, ModelDirectoryNeedsExactlyOneGguf) {
  test::TempDir directory;
  AudioCppConfig empty;
  empty.model_path = directory.path().string();
  EXPECT_THROW(make_audio_cpp_transcriber(empty), std::runtime_error);

  test::write_text(directory.file("a.gguf"), "not a real model");
  test::write_text(directory.file("b.gguf"), "not a real model");
  AudioCppConfig multiple;
  multiple.model_path = directory.path().string();
  EXPECT_THROW(make_audio_cpp_transcriber(multiple), std::runtime_error);
}

TEST(AudioCppTest, ModelSmokeTest) {
  const char *model = std::getenv("OORIN_TEST_MODEL");
  if (model == nullptr || *model == '\0') {
    GTEST_SKIP() << "set OORIN_TEST_MODEL to a cohere_asr2 GGUF to run";
  }

  AudioCppConfig config;
  config.model_path = model;
  config.language = "nl";
  config.chunk_seconds = 2.0;
  config.partial_seconds = 0.5;
  config.backend = "cpu";
  config.threads = 2;

  auto transcriber = make_audio_cpp_transcriber(config);

  StreamInfo info;
  info.key = "smoke";
  info.speaker = Speaker{"smoke", "Smoke"};
  info.format.sample_rate = 16000;
  info.format.channels = 1;
  info.start_time.unix_ms = 1767225600000;

  bool saw_update = false;
  auto session =
      transcriber->create(info, [&](const AsrUpdate &) { saw_update = true; });

  std::vector<float> silence(16000, 0.0f);
  session->push_audio(silence.data(), silence.size(), 0);
  silence.assign(16000, 0.0f);
  session->push_audio(silence.data(), silence.size(), 16000);
  session->finish();

  EXPECT_TRUE(saw_update);
}

} // namespace oorin::stt

#endif // OORIN_HAVE_AUDIO_CPP
