/**
 * @file tool_messages.h
 * @brief Tools, tool calls and tool results in chat requests
 *
 * Models read and write tool calls as text. ReplyParser finds them in replies.
 */

#pragma once

#include "snapllm/chat_message.h"

#include "nlohmann/json.hpp"

#include <string>
#include <vector>

namespace snapllm {

struct ToolDefinition {
    std::string name;
    std::string description;
    std::string parameters;    ///< JSON schema, or empty
};

/// The tool settings of an OpenAI chat request.
struct ToolRequest {
    std::vector<ToolDefinition> tools;   ///< Empty if the model may not call any
    bool required = false;               ///< The model must call a tool
    bool parallel = true;                ///< Several calls in one reply are allowed
};

/// Text given as a string or as an array of text blocks.
bool read_text_content(const nlohmann::json& value, std::string& text);

/// Describes the tools to the model. Empty if there are none.
std::string tool_instructions(const std::vector<ToolDefinition>& tools, bool required = false);
/// A tool call as the model writes it. `input` is a JSON object.
std::string tool_call_text(const std::string& name, const nlohmann::json& input);
std::string tool_result_text(const std::string& result);

/// Reads `tools`, `tool_choice` and `parallel_tool_calls`. On failure returns
/// false and explains why.
bool read_openai_tools(const nlohmann::json& body, ToolRequest& request, std::string& error);

/// Reads `tool_choice` of an Anthropic request, whose tools are already in `request`.
bool read_anthropic_tool_choice(const nlohmann::json& body, ToolRequest& request, std::string& error);

/// Reads `stop`, or another field: one text or an array of them.
bool read_stop_sequences(const nlohmann::json& body, std::vector<std::string>& stops, std::string& error,
                         const char* field = "stop");

/// Reads OpenAI messages, including tool calls and results, and adds
/// `instructions` to the system message.
bool is_known_role(const std::string& role);
bool read_openai_messages(const nlohmann::json& messages, const std::string& instructions,
                          std::vector<ChatMessageData>& result, std::string& error);

}  // namespace snapllm
