#include "wav.h"

#include "test_helpers.h"

#include <gtest/gtest.h>

#include <cmath>
#include <stdexcept>
#include <vector>

namespace oorin::stt {

TEST(WavTest, ParsesPcm16Mono) {
  const std::vector<float> samples = {0.0f, 0.5f, -0.5f};
  const auto bytes = test::make_wav(16000, 1, samples);
  const WavAudio audio = parse_wav(bytes.data(), bytes.size());

  EXPECT_EQ(audio.sample_rate, 16000);
  EXPECT_EQ(audio.channels, 1);
  ASSERT_EQ(audio.samples.size(), 3u);
  EXPECT_NEAR(audio.samples[0], 0.0f, 1e-4f);
  EXPECT_NEAR(audio.samples[1], 0.5f, 1e-3f);
  EXPECT_NEAR(audio.samples[2], -0.5f, 1e-3f);
}

TEST(WavTest, ParsesPcm16StereoInterleaved) {
  const std::vector<float> samples = {0.25f, -0.25f, 0.5f, -0.5f};
  const auto bytes = test::make_wav(48000, 2, samples);
  const WavAudio audio = parse_wav(bytes.data(), bytes.size());

  EXPECT_EQ(audio.channels, 2);
  EXPECT_EQ(audio.frame_count(), 2u);
  EXPECT_NEAR(audio.samples[0], 0.25f, 1e-3f);
  EXPECT_NEAR(audio.samples[1], -0.25f, 1e-3f);
}

TEST(WavTest, ParsesFloat32) {
  const std::vector<float> samples = {0.125f, -0.75f};
  const auto bytes = test::make_wav(16000, 1, samples, true);
  const WavAudio audio = parse_wav(bytes.data(), bytes.size());

  ASSERT_EQ(audio.samples.size(), 2u);
  EXPECT_FLOAT_EQ(audio.samples[0], 0.125f);
  EXPECT_FLOAT_EQ(audio.samples[1], -0.75f);
}

TEST(WavTest, ReadsFromFile) {
  test::TempDir directory;
  const auto path = directory.file("a.wav");
  test::write_file(path, test::make_wav(16000, 1, {0.1f, 0.2f}));

  const WavAudio audio = read_wav_file(path);
  EXPECT_EQ(audio.sample_rate, 16000);
  EXPECT_EQ(audio.frame_count(), 2u);
}

TEST(WavTest, RejectsTruncatedData) {
  auto bytes = test::make_wav(16000, 1, {0.1f, 0.2f});
  bytes.pop_back();
  EXPECT_THROW(parse_wav(bytes.data(), bytes.size()), std::runtime_error);
}

TEST(WavTest, RejectsNonWavAndEmptyInput) {
  const std::uint8_t not_wav[] = {'R', 'I', 'F', 'F', 0,   0,
                                  0,   0,   'X', 'X', 'X', 'X'};
  EXPECT_THROW(parse_wav(not_wav, sizeof(not_wav)), std::runtime_error);
  EXPECT_THROW(parse_wav(nullptr, 0), std::runtime_error);
}

} // namespace oorin::stt
