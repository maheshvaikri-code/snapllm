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

}  // namespace snapllm
