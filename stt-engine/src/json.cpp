#include "json.h"

namespace oorin::stt {

nlohmann::json speaker_json(const Speaker &speaker) {
  nlohmann::json value = nlohmann::json::object();
  value["id"] = speaker.id;
  value["name"] = speaker.name;
  return value;
}

nlohmann::json balloon_json(const Balloon &balloon) {
  nlohmann::json value = nlohmann::json::object();
  value["id"] = balloon.id;
  value["speaker"] = speaker_json(balloon.speaker);
  value["timestamp"] = format_iso8601(balloon.first_word);
  value["revision"] = balloon.revision;
  value["text"] = balloon.text;
  value["final"] = balloon.final;
  return value;
}

std::string dump_json(const nlohmann::json &value) {
  return value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

} // namespace oorin::stt
