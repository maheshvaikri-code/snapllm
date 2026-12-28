/**
 * @file limits_json.h
 * @brief Limits of API keys and people in requests and replies
 */

#pragma once

#include "snapllm/access_control.h"

#include "nlohmann/json.hpp"

#include <string>

namespace snapllm {

/// Changes only the settings that the request has.
bool read_key_settings(const nlohmann::json& body, std::string& name, bool& enabled, ApiKeyLimits& limits,
                       std::string& error);
nlohmann::json limits_json(const ApiKeyLimits& limits);
/// Reads the limits and the team in a saved file, but not the role. Throws if something is
/// wrong: a limit of -5 must not turn into a huge one.
ApiKeyLimits limits_from_file(const nlohmann::json& item);
/// Reads the id of a team if the request has it. Null and an empty text mean "no team".
bool read_team(const nlohmann::json& body, std::string& team, std::string& error);

}  // namespace snapllm
