#include "wav.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace oorin::stt {
namespace {

std::uint16_t read_u16(const std::uint8_t *data) {
  return static_cast<std::uint16_t>(data[0]) |
         static_cast<std::uint16_t>(static_cast<std::uint16_t>(data[1]) << 8);
}

std::uint32_t read_u32(const std::uint8_t *data) {
  return static_cast<std::uint32_t>(data[0]) |
         (static_cast<std::uint32_t>(data[1]) << 8) |
         (static_cast<std::uint32_t>(data[2]) << 16) |
         (static_cast<std::uint32_t>(data[3]) << 24);
}

std::string chunk_id(const std::uint8_t *data) {
  return std::string(reinterpret_cast<const char *>(data), 4);
}

float decode_sample(const std::uint8_t *data, std::uint16_t bits,
                    std::uint16_t format) {
  if (format == 3) { // IEEE float
    if (bits == 32) {
      std::uint32_t raw = read_u32(data);
      float value = 0.0f;
      std::memcpy(&value, &raw, sizeof(value));
      return value;
    }
    if (bits == 64) {
      std::uint64_t raw = 0;
      for (int index = 0; index < 8; ++index) {
        raw |= static_cast<std::uint64_t>(data[index]) << (index * 8);
      }
      double value = 0.0;
      std::memcpy(&value, &raw, sizeof(value));
      return static_cast<float>(value);
    }
    throw std::runtime_error("unsupported float WAV bit depth");
  }

  // PCM. WAV is little-endian and signed.
  if (bits == 16) {
    const auto raw = static_cast<std::int16_t>(read_u16(data));
    return static_cast<float>(raw) / 32768.0f;
  }
  if (bits == 24) {
    std::int32_t raw = static_cast<std::int32_t>(data[0]) |
                       (static_cast<std::int32_t>(data[1]) << 8) |
                       (static_cast<std::int32_t>(data[2]) << 16);
    if ((raw & 0x00800000) != 0) {
      raw |= static_cast<std::int32_t>(0xff000000);
    }
    return static_cast<float>(raw) / 8388608.0f;
  }
  if (bits == 32) {
    const auto raw = static_cast<std::int32_t>(read_u32(data));
    return static_cast<float>(static_cast<double>(raw) / 2147483648.0);
  }
  throw std::runtime_error("unsupported PCM WAV bit depth: " +
                           std::to_string(bits));
}

} // namespace

WavAudio parse_wav(const std::uint8_t *data, std::size_t size) {
  if (data == nullptr || size < 12) {
    throw std::runtime_error("WAV file is too short");
  }
  if (chunk_id(data) != "RIFF" || chunk_id(data + 8) != "WAVE") {
    throw std::runtime_error("not a RIFF/WAVE file");
  }

  std::uint16_t audio_format = 0;
  std::uint16_t channels = 0;
  std::uint32_t sample_rate = 0;
  std::uint16_t bits = 0;
  std::uint16_t block_align = 0;
  bool have_format = false;

  const std::uint8_t *samples = nullptr;
  std::size_t sample_bytes = 0;

  std::size_t offset = 12;
  while (offset + 8 <= size) {
    const std::string id = chunk_id(data + offset);
    const std::uint32_t length = read_u32(data + offset + 4);
    const std::size_t body = offset + 8;
    if (body + length > size) {
      throw std::runtime_error("truncated WAV chunk '" + id + "'");
    }

    if (id == "fmt ") {
      if (length < 16) {
        throw std::runtime_error("WAV fmt chunk is too short");
      }
      audio_format = read_u16(data + body);
      channels = read_u16(data + body + 2);
      sample_rate = read_u32(data + body + 4);
      block_align = read_u16(data + body + 12);
      bits = read_u16(data + body + 14);
      if (audio_format == 0xfffe && length >= 26) {
        // WAVE_FORMAT_EXTENSIBLE: the first two bytes of the
        // sub-format GUID are the actual format tag.
        audio_format = read_u16(data + body + 24);
      }
      have_format = true;
    } else if (id == "data") {
      samples = data + body;
      sample_bytes = length;
    }

    offset = body + length;
    if ((length & 1u) != 0) {
      ++offset; // RIFF chunks are word-aligned.
    }
  }

  if (!have_format) {
    throw std::runtime_error("WAV file has no fmt chunk");
  }
  if (samples == nullptr) {
    throw std::runtime_error("WAV file has no data chunk");
  }
  if (channels == 0) {
    throw std::runtime_error("WAV file has zero channels");
  }
  if (sample_rate == 0) {
    throw std::runtime_error("WAV file has zero sample rate");
  }
  if (bits == 0 || (bits % 8) != 0) {
    throw std::runtime_error("WAV file has an invalid bit depth");
  }
  if (audio_format != 1 && audio_format != 3) {
    throw std::runtime_error("unsupported WAV format tag " +
                             std::to_string(audio_format));
  }

  const std::size_t bytes_per_sample = bits / 8u;
  const std::size_t frame_bytes = bytes_per_sample * channels;
  if (frame_bytes == 0 || block_align != frame_bytes) {
    throw std::runtime_error("WAV block alignment is inconsistent");
  }
  if (sample_bytes % frame_bytes != 0) {
    throw std::runtime_error("WAV data length is not a whole number of frames");
  }

  WavAudio audio;
  audio.sample_rate = static_cast<int>(sample_rate);
  audio.channels = static_cast<int>(channels);
  const std::size_t sample_count = sample_bytes / bytes_per_sample;
  audio.samples.resize(sample_count);
  for (std::size_t index = 0; index < sample_count; ++index) {
    audio.samples[index] =
        decode_sample(samples + index * bytes_per_sample, bits, audio_format);
  }
  return audio;
}

WavAudio read_wav_file(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot open WAV file: " + path.string());
  }
  input.seekg(0, std::ios::end);
  const std::streamoff length = input.tellg();
  if (length < 0) {
    throw std::runtime_error("cannot determine WAV file size: " +
                             path.string());
  }
  input.seekg(0, std::ios::beg);
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
  if (!bytes.empty()) {
    input.read(reinterpret_cast<char *>(bytes.data()), length);
    if (!input) {
      throw std::runtime_error("cannot read WAV file: " + path.string());
    }
  }
  return parse_wav(bytes.data(), bytes.size());
}

} // namespace oorin::stt
