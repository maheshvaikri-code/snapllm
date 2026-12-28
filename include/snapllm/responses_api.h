/**
 * @file responses_api.h
 * @brief The Responses API of OpenAI, on top of the chat completions of SnapLLM
 *
 * Requests are translated into chat completion requests, so that everything that applies
 * to chats applies here as well. SnapLLM does not store chats, so each request has to
 * contain the whole conversation.
 */

#pragma once

#include "snapllm/reply_parser.h"

#include "nlohmann/json.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace snapllm {

/// What the reply repeats from the request.
struct ResponsesRequest {
    nlohmann::ordered_json chat;    ///< The same request for /v1/chat/completions
    nlohmann::ordered_json repeated;
    std::vector<std::string> left_out;  ///< Types of tools that only OpenAI can run
};

/// `body` keeps the order of the properties in schemas. On failure returns nothing and
/// explains why.
std::optional<ResponsesRequest> read_responses_request(const nlohmann::ordered_json& body, std::string& error);

struct ResponsesResult {
    std::string model;
    uint64_t input_tokens = 0;
    uint64_t cached_tokens = 0;
    uint64_t output_tokens = 0;
    bool cut_off = false;           ///< max_output_tokens or the conversation size was reached
    std::string error;              ///< The reply failed
    bool busy = false;              ///< Because all models were busy
    int64_t completed_at = 0;
};

/// Builds the reply from its parts, and the events for a streamed one.
class ResponsesWriter {
public:
    using Send = std::function<void(const std::string& event, const nlohmann::ordered_json& data)>;
    using NewId = std::function<std::string(const char* prefix)>;

    /// `send` may be empty if the reply is not streamed.
    ResponsesWriter(const ResponsesRequest& request, int64_t created_at, NewId new_id, Send send);

    /// Before anything is known about the reply.
    void start(const std::string& model);
    void add(const std::vector<ReplyPart>& parts, uint64_t tokens_so_far, bool one_call);
    /// Sends the last events and returns the whole reply.
    nlohmann::ordered_json finish(const ResponsesResult& result);
    size_t calls() const { return calls_; }

private:
    nlohmann::ordered_json response(const char* status) const;
    void send(const char* event, nlohmann::ordered_json data);
    void open(ReplyPart::Kind kind);
    void close(const char* status);
    void add_call(const ReplyPart& part);

    nlohmann::ordered_json response_;
    NewId new_id_;
    Send send_;
    nlohmann::ordered_json output_ = nlohmann::ordered_json::array();
    std::optional<ReplyPart::Kind> open_;
    std::string text_;              // Of the open item
    uint64_t sequence_ = 0;
    uint64_t reasoning_tokens_ = 0;
    size_t calls_ = 0;
};

}  // namespace snapllm
