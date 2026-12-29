#include <MumblePlugin.h>

#include "stt_client.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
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

std::atomic<oorin::plugin::SttClient *> g_sttClient{nullptr};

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

  auto *client = new oorin::plugin::SttClient();
  client->set_log(
      [](const std::string &text) { logMessage(text.c_str()); });
  client->start();
  g_sttClient.store(client, std::memory_order_release);

  return MUMBLE_STATUS_OK;
}

void mumble_shutdown() {
  g_audioEnabled.store(false, std::memory_order_release);

  auto *client = g_sttClient.exchange(nullptr, std::memory_order_acq_rel);
  if (client != nullptr) {
    client->stop();
    const oorin::plugin::SttClient::Statistics stats = client->statistics();
    char message[200];
    std::snprintf(message, sizeof(message),
                  "Oorin: shutdown (captured %llu packets, sent %llu, dropped "
                  "%llu, reconnects %llu)",
                  static_cast<unsigned long long>(stats.captured),
                  static_cast<unsigned long long>(stats.sent),
                  static_cast<unsigned long long>(stats.dropped),
                  static_cast<unsigned long long>(stats.reconnects));
    logMessage(message);
    delete client;
  }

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
  auto *client = g_sttClient.load(std::memory_order_acquire);
  if (!isSpeech || client == nullptr) {
    return false;
  }
  if (g_audioEnabled.load(std::memory_order_relaxed)) {
    client->push(outputPCM, sampleCount, channelCount, sampleRate, true,
                 static_cast<std::uint32_t>(userID));
  }
  return false;
}

void mumble_onUserTalkingStateChanged(mumble_connection_t connection,
                                      mumble_userid_t userID,
                                      mumble_talking_state_t) {
  auto *client = g_sttClient.load(std::memory_order_acquire);
  if (!g_apiRegistered || client == nullptr || connection == 0) {
    return;
  }
  const char *name = nullptr;
  if (g_api.getUserName(g_pluginId, connection, userID, &name) ==
          MUMBLE_STATUS_OK &&
      name != nullptr) {
    client->set_user_name(static_cast<std::uint32_t>(userID), name);
    if (g_api.freeMemory != nullptr) {
      g_api.freeMemory(g_pluginId, name);
    }
  }
}
