#pragma once

#include "snapllm/document_search.h"

#include "nlohmann/json.hpp"

#include <vector>

namespace snapllm {

/// Passages for a reply, numbered from 1 as the model sees them.
nlohmann::json found_passages_json(const std::vector<FoundPassage>& passages);

}  // namespace snapllm
