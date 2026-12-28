/**
 * @file ranking_request.h
 * @brief The request and the reply of /v1/rerank, as in the APIs of Cohere, Jina and vLLM
 */

#pragma once

#include "nlohmann/json.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace snapllm {

struct RankingRequest {
    static constexpr size_t kMaxDocuments = 1000;
    static constexpr size_t kMaxQueryBytes = 64 * 1024;    ///< It is read again with every document
    static constexpr size_t kMaxBytes = 8 * 1024 * 1024;   ///< Of all documents together

    std::string model;
    std::string query;
    std::vector<std::string> documents;
    size_t top_n = 0;              ///< 0 for all
    size_t max_tokens_per_document = 0;  ///< Longer ones are cut off. 0 refuses those that are too long
    bool return_documents = false;
};

/// Returns false and explains why if the request cannot be used.
bool read_ranking_request(const nlohmann::ordered_json& body, RankingRequest& request, std::string& error);

/// The best documents first.
nlohmann::ordered_json ranking_reply(const RankingRequest& request, const std::vector<float>& scores,
                                     const std::string& model, size_t tokens);

/// Reads the reply of another server, which has to have a score for each of the `count` documents.
/// Returns false if it is not such a reply.
bool read_ranking_reply(const std::string& reply, size_t count, std::vector<float>& scores, size_t& tokens);

}  // namespace snapllm
