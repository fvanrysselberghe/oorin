#pragma once

#include "asr.h"

#include <memory>
#include <string>
#include <unordered_map>

#if defined(OORIN_HAVE_AUDIO_CPP)

namespace oorin::stt {

struct AudioCppConfig {
  std::string model_path;
  std::string model_spec_override;
  std::string family = "cohere_asr2";
  std::string language = "nl";

  // Engine core backend name: cpu, cuda, hip/rocm, vulkan, metal, webgpu,
  // sycl, best.
  std::string backend = "cpu";
  int device = 0;
  int threads = 4;

  double chunk_seconds = 2.0;
  double partial_seconds = 0.5;
  std::string chunk_mode = "fixed";

  // Optional session options forwarded to audio.cpp, e.g. a VAD path. The
  // first release uses fixed chunking and needs none.
  std::unordered_map<std::string, std::string> session_options;
};

// Loads the model at construction. Throws std::runtime_error with the
// audio.cpp error detail when the model or the streaming ASR capability is
// unavailable.
std::unique_ptr<ITranscriber>
make_audio_cpp_transcriber(const AudioCppConfig &config);

} // namespace oorin::stt

#endif // OORIN_HAVE_AUDIO_CPP
