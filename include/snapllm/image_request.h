/**
 * @file image_request.h
 * @brief The request of /v1/images/generations, as in the OpenAI API
 */

#pragma once

#include "nlohmann/json.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace snapllm {

struct ImageRequest {
    static constexpr int kMaxImages = 10;
    /// Longer texts could overflow the stack in the search patterns of stable-diffusion.cpp. Its
    /// models read far less.
    static constexpr size_t kMaxPromptBytes = 8000;
    static constexpr int64_t kMaxSeed = (int64_t{1} << 53) - 1;  ///< JavaScript cannot count further

    std::string model;             ///< Empty for any
    std::string prompt;
    std::string negative_prompt;
    int count = 1;
    int width = 0;                 ///< 0 for what suits the model
    int height = 0;
    int steps = 0;                 ///< 0 for what suits the model
    float cfg_scale = -1.0f;       ///< Below 0 for what suits the model
    int64_t seed = -1;             ///< -1 chooses one
    int effort = 0;                ///< From -1, fast, to 3, slow. From `quality`
    bool jpeg = false;             ///< PNG otherwise
    int jpeg_quality = 95;
    bool url = false;              ///< Reply with addresses instead of the images
};

/// Returns false and explains why if the request cannot be used.
bool read_image_request(const nlohmann::json& body, ImageRequest& request, std::string& error);

/// What suits a model.
struct ImageDefaults {
    int steps = 20;
    float cfg_scale = 7.0f;
};
/// `architecture` as in DiffusionModelInfo. `effort` as in ImageRequest.
ImageDefaults image_defaults(const std::string& architecture, const std::string& file, int effort = 0);

}  // namespace snapllm
