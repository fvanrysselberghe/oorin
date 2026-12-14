#include <MumblePlugin.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <sstream>
#include <string_view>

using namespace std::literals::string_view_literals;

namespace {

constexpr auto kPluginName = "Oorin"sv;
constexpr auto kPluginAuthor = "Oorin"sv;
constexpr auto kPluginDescription =
    "Live transcription and captioning for Mumble"sv;

constexpr auto kPluginVersion = mumble_version_t{0, 1, 0};

[[nodiscard]] constexpr MumbleStringWrapper
wrapString(const std::string_view text) noexcept {
  return {text.data(), text.size(), false};
}

struct ClientInfo {
  mumble_version_t mumble{};
  mumble_version_t api{};
  mumble_version_t minimumApi{};
  bool received{};
};

ClientInfo g_clientInfo{};

mumble_plugin_id_t
    g_pluginId{}; // Internal ID from Mumble, use in communication

mumble_api_t g_api{};   // API struct with function pointers
bool g_apiRegistered{}; // API struct can be used

std::atomic<bool> g_audioEnabled{true};

enum class AudioOrigin : std::uint8_t {
  microphone,
  user,
};

class AudioCapture {
public:
  static constexpr std::size_t MaxInterleavedSamples = 8192;
  static constexpr std::size_t QueueCapacity = 32;

  struct Statistics {
    std::uint64_t capturedChunks;
    std::uint64_t droppedChunks;
    std::uint64_t speechChunks;
    std::uint64_t capturedSamples;
  };

  void reset() noexcept {
    const std::lock_guard lock(mutex_);

    nextWrite_ = 0;
    capturedChunks_.store(0, std::memory_order_relaxed);
    droppedChunks_.store(0, std::memory_order_relaxed);
    speechChunks_.store(0, std::memory_order_relaxed);
    capturedSamples_.store(0, std::memory_order_relaxed);
  }

  template <typename Sample, typename Converter>
  void push(const Sample *samples, const std::uint32_t sampleCount,
            const std::uint16_t channelCount, const std::uint32_t sampleRate,
            const bool isSpeech, const AudioOrigin origin,
            const mumble_userid_t userId, Converter converter) noexcept {
    const std::uint64_t totalSamples =
        static_cast<std::uint64_t>(sampleCount) * channelCount;
    if (samples == nullptr || sampleRate == 0 || channelCount == 0 ||
        totalSamples == 0 || totalSamples > MaxInterleavedSamples) {
      droppedChunks_.fetch_add(1, std::memory_order_relaxed);
      return;
    }

    // The audio thread must never wait on the capture consumer.
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
      droppedChunks_.fetch_add(1, std::memory_order_relaxed);
      return;
    }

    Chunk &chunk = chunks_[nextWrite_];

    const auto count = static_cast<std::size_t>(totalSamples);
    for (std::size_t i = 0; i < count; ++i) {
      chunk.samples[i] = converter(samples[i]);
    }

    chunk.sampleCount = sampleCount;
    chunk.sampleRate = sampleRate;
    chunk.channelCount = channelCount;
    chunk.origin = origin;
    chunk.userId = userId;
    chunk.isSpeech = isSpeech;

    nextWrite_ = (nextWrite_ + 1) % QueueCapacity;

    capturedChunks_.fetch_add(1, std::memory_order_relaxed);
    capturedSamples_.fetch_add(totalSamples, std::memory_order_relaxed);
    if (isSpeech) {
      speechChunks_.fetch_add(1, std::memory_order_relaxed);
    }
  }

  [[nodiscard]] Statistics statistics() const noexcept {
    return {
        capturedChunks_.load(std::memory_order_relaxed),
        droppedChunks_.load(std::memory_order_relaxed),
        speechChunks_.load(std::memory_order_relaxed),
        capturedSamples_.load(std::memory_order_relaxed),
    };
  }

private:
  struct Chunk {
    std::array<float, MaxInterleavedSamples> samples{};
    std::uint32_t sampleCount{};
    std::uint32_t sampleRate{};
    std::uint16_t channelCount{};
    AudioOrigin origin{AudioOrigin::microphone};
    mumble_userid_t userId{};
    bool isSpeech{};
  };

  mutable std::mutex mutex_;
  std::array<Chunk, QueueCapacity> chunks_{};
  std::size_t nextWrite_{};

  std::atomic<std::uint64_t> capturedChunks_{};
  std::atomic<std::uint64_t> droppedChunks_{};
  std::atomic<std::uint64_t> speechChunks_{};
  std::atomic<std::uint64_t> capturedSamples_{};
};

AudioCapture g_audioCapture{};

void logMessage(const char *message) noexcept {
  if (g_apiRegistered) {
    g_api.log(g_pluginId, message);
  }
}

} // namespace

// --- Plugin basics - client and plugin information ---
void mumble_setMumbleInfo(mumble_version_t mumbleVersion,
                          mumble_version_t mumbleAPIVersion,
                          mumble_version_t minimumExpectedAPIVersion) {
  g_clientInfo = {mumbleVersion, mumbleAPIVersion, minimumExpectedAPIVersion,
                  true};
}

mumble_version_t mumble_getVersion() { return kPluginVersion; }

MumbleStringWrapper mumble_getAuthor() { return wrapString(kPluginAuthor); }

MumbleStringWrapper mumble_getDescription() {
  return wrapString(kPluginDescription);
}

uint32_t mumble_getFeatures() {
  return static_cast<std::uint32_t>(MUMBLE_FEATURE_AUDIO);
}

// --- Plugin requirements ---

MumbleStringWrapper mumble_getName() { return wrapString(kPluginName); }

mumble_version_t mumble_getAPIVersion() { return MUMBLE_PLUGIN_API_VERSION; }

void mumble_registerAPIFunctions(void *apiStruct) {
  // The pointer is only valid for the duration of this call, so the struct is
  // copied.
  g_api = MUMBLE_API_CAST(apiStruct);
  g_apiRegistered = true;
}

mumble_error_t mumble_init(mumble_plugin_id_t id) {
  g_pluginId = id;

  g_audioEnabled.store(true, std::memory_order_release);
  g_audioCapture.reset();

  char message[160];
  if (g_clientInfo.received) {
    std::snprintf(message, sizeof(message),
                  "Oorin: initialized (Mumble %d.%d.%d, plugin API %d.%d.%d, "
                  "minimum API %d.%d.%d)",
                  static_cast<int>(g_clientInfo.mumble.major),
                  static_cast<int>(g_clientInfo.mumble.minor),
                  static_cast<int>(g_clientInfo.mumble.patch),
                  static_cast<int>(g_clientInfo.api.major),
                  static_cast<int>(g_clientInfo.api.minor),
                  static_cast<int>(g_clientInfo.api.patch),
                  static_cast<int>(g_clientInfo.minimumApi.major),
                  static_cast<int>(g_clientInfo.minimumApi.minor),
                  static_cast<int>(g_clientInfo.minimumApi.patch));
    logMessage(message);
  } else {
    logMessage("Oorin: initialized");
  }

  return MUMBLE_STATUS_OK;
}

void mumble_shutdown() {
  g_audioEnabled.store(false, std::memory_order_release);

  const AudioCapture::Statistics stats = g_audioCapture.statistics();
  char message[160];
  std::snprintf(message, sizeof(message),
                "Oorin: shutdown (captured %llu chunks, %llu speech, %llu "
                "samples, dropped %llu)",
                static_cast<unsigned long long>(stats.capturedChunks),
                static_cast<unsigned long long>(stats.speechChunks),
                static_cast<unsigned long long>(stats.capturedSamples),
                static_cast<unsigned long long>(stats.droppedChunks));
  logMessage(message);

  g_audioCapture.reset();
  g_pluginId = 0;
  g_api = {};
  g_apiRegistered = false;
}

void mumble_releaseResource(const void *) {
  // All strings returned to Mumble are static string literals (needsReleasing
  // == false).
}

// --- ---

uint32_t mumble_deactivateFeatures(uint32_t features) {
  constexpr std::uint32_t audioFeature =
      static_cast<std::uint32_t>(MUMBLE_FEATURE_AUDIO);
  if ((features & audioFeature) != 0) {
    g_audioEnabled.store(false, std::memory_order_release);
  }

  return features & ~audioFeature;
}

// --- Audio Events ---

bool mumble_onAudioSourceFetched(float *outputPCM, uint32_t sampleCount,
                                 uint16_t channelCount, uint32_t sampleRate,
                                 bool isSpeech, mumble_userid_t userID) {
  if (!isSpeech)
    return false;

  if (g_audioEnabled.load(std::memory_order_relaxed)) {
    const mumble_userid_t userId = isSpeech ? userID : 0;
    g_audioCapture.push(outputPCM, sampleCount, channelCount, sampleRate,
                        isSpeech, AudioOrigin::user, userId,
                        [](const float sample) noexcept { return sample; });
  }

  auto bldr = std::stringstream{};
  bldr << "Audio input captured for " << userID;

  logMessage(bldr.str().c_str());

  return false;
}
