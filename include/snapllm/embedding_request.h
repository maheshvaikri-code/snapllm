/**
 * @file embedding_request.h
 * @brief The request and the reply of /v1/embeddings, as in the OpenAI API
 */

#pragma once

#include "nlohmann/json.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace snapllm {

struct EmbeddingRequest {
    static constexpr size_t kMaxTexts = 2048;
    static constexpr size_t kMaxBytes = 8 * 1024 * 1024;   ///< Of all texts together
    static constexpr size_t kMaxDimensions = 65536;

    std::string model;
    std::vector<std::string> texts;
    size_t dimensions = 0;         ///< 0 for as many as the model has
    bool base64 = false;           ///< Numbers as base64 of 32-bit floats, not as text
};

/// Returns false and explains why if the request cannot be used.
bool read_embedding_request(const nlohmann::ordered_json& body, EmbeddingRequest& request, std::string& error);

/// Written directly, because it can have millions of numbers.
std::string embedding_reply(const std::vector<std::vector<float>>& vectors, bool base64,
                            const std::string& model, size_t tokens);

/// Reads the reply of another server, which has to have `count` vectors of the same size.
/// Returns false if it is not such a reply.
bool read_embedding_reply(const std::string& reply, size_t count, std::vector<std::vector<float>>& vectors,
                          size_t& tokens);

/// Whether the names stand for one model on several servers, such as "a/bge-m3" and
/// "b/bge-m3". Vectors of different models cannot be compared.
bool is_one_model(const std::vector<std::string>& models);

}  // namespace snapllm
