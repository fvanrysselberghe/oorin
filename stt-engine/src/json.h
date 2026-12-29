#pragma once

#include "types.h"

#include <nlohmann/json.hpp>

#include <string>

namespace oorin::stt {

nlohmann::json speaker_json(const Speaker &speaker);
nlohmann::json balloon_json(const Balloon &balloon);

// Serializes with deterministic key order. nlohmann::json preserves insertion
// order for objects, so building objects in a fixed order is enough.
std::string dump_json(const nlohmann::json &value);

} // namespace oorin::stt
