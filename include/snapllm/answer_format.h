/**
 * @file answer_format.h
 * @brief Answers that have to be JSON, or a tool call
 *
 * A JSON schema becomes a llama.cpp grammar. The model can then only write text that
 * fits, instead of being asked to and sometimes failing.
 */

#pragma once

#include "snapllm/tool_messages.h"

#include "nlohmann/json.hpp"

#include <optional>
#include <string>

namespace snapllm {

struct AnswerFormat {
    std::string grammar;       ///< Empty if the model may write anything
    std::string instructions;  ///< Tells the model what is expected
    std::string forwarded;     ///< `response_format` for models on other servers, or empty
};

/// A grammar for `schema`. With `strict`, fails if the schema has a rule that a grammar
/// cannot enforce; otherwise such rules are only part of the instructions.
std::optional<std::string> schema_grammar(const nlohmann::ordered_json& schema, bool strict, std::string& error);

/// `body` keeps the order of the properties, which the model follows.
/// Reads `response_format` of an OpenAI chat request. Also makes sure that a tool is
/// called if `tools` demands it. On failure returns false and explains why.
bool read_openai_format(const nlohmann::ordered_json& body, const ToolRequest& tools, AnswerFormat& format,
                        std::string& error);

/// The same for `output_config.format` of an Anthropic request.
bool read_anthropic_format(const nlohmann::ordered_json& body, const ToolRequest& tools, AnswerFormat& format,
                           std::string& error);

}  // namespace snapllm
