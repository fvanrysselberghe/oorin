#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace oorin::stt {

struct WavAudio {
    int sample_rate = 0;
    int channels = 0;
    // Interleaved float PCM in [-1, 1].
    std::vector<float> samples;

    std::size_t frame_count() const noexcept {
        return channels > 0 ? samples.size() / static_cast<std::size_t>(channels)
                            : 0;
    }
};

// Throws std::runtime_error with a descriptive message on malformed input.
WavAudio read_wav_file(const std::filesystem::path & path);
WavAudio parse_wav(const std::uint8_t * data, std::size_t size);

} // namespace oorin::stt
