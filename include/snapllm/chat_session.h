/**
 * @file chat_session.h
 * @brief Chat generation that keeps the conversation loaded between messages
 *
 * A chat client sends the whole history with every message. Instead of reading
 * it all again, a ChatEngine keeps the latest conversations with a model in its
 * llama.cpp context and only reads what changed since the previous request.
 */

#pragma once

#include "cache_precision.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace snapllm {

struct ChatMessageData;

struct ChatOptions {
    int max_tokens = 2000;
    float temperature = 0.8f;
    float top_p = 0.95f;
    int top_k = 40;
    float repeat_penalty = 1.1f;
    bool reuse_session = true;     ///< Keep the conversation loaded for the next request
    bool no_think = false;         ///< Ask reasoning models to answer directly
    int context_size = 8192;       ///< Tokens a conversation may use, model limit permitting
    bool compaction = true;        ///< Summarise older messages; otherwise they are dropped
    int compaction_percent = 75;   ///< How full the context gets before compaction
    bool guess_ahead = true;       ///< Write several tokens at once where the reply repeats something
    std::string grammar;           ///< The reply has to fit this llama.cpp grammar, unless empty
    std::string owner;             ///< API key of the request; only its own chats are reused
    /// The first message is a text to go on with, not a chat. If there is a second one, it is
    /// what comes after the gap that the model fills.
    bool plain = false;
    std::string ends_at;           ///< What ends the reply early, such as stop words. Only compared
    bool use_saved_reply = true;   ///< An earlier reply to the same request will do
    bool save_reply = true;        ///< The reply may be kept for the same request
    std::vector<uint64_t> conversation;  ///< Hashes to recognise it by; see conversation.h
    std::vector<std::string> stops;      ///< Stop sequences. The caller of the chat applies them

    /// Whether somebody still waits for the reply. Can be called on any thread; empty for yes.
    std::function<bool()> wanted;

    // Only for models on other servers
    std::map<std::string, double> sampling;  ///< The settings that the client itself sent
    std::string response_format;   ///< JSON of the setting with this name, or empty
    std::string via;               ///< SnapLLM servers that already passed this request on
    bool allow_cloud = false;      ///< The chat may leave this network
    double cost_per_month = 0.0;   ///< Budget of the API key in US dollars, 0 for no limit
    std::string team;              ///< Of the API key, or empty
    double team_cost_per_month = 0.0;  ///< Budget that the team shares
};

struct ChatStats {
    size_t prompt_tokens = 0;
    size_t reused_tokens = 0;      ///< Prompt tokens that were already loaded
    size_t generated_tokens = 0;
    double prefill_ms = 0.0;
    double generation_ms = 0.0;
    bool hit_length_limit = false;
    std::string raw_reply;         ///< Reply including any reasoning markup
    std::string error;             ///< Empty on success
    int error_status = 400;        ///< HTTP status for the error
    bool refused_by_rule = false;  ///< By the guardrails. A shorter text would not help
    bool may_retry = false;        ///< The error may be gone a moment later
    double cost = 0.0;             ///< US dollars, for cloud models
    bool from_cache = false;       ///< No model was asked. The tokens are those of the first time
    bool client_left = false;      ///< Nobody read the reply to its end
    bool withheld = false;         ///< A provider ended the reply for a reason of its own, such as a filter
    std::shared_ptr<void> reserved_budget;  ///< Hold it until the cost is recorded
};

/// A conversation that is kept loaded for the next message.
struct ChatSessionInfo {
    std::string model_name;
    size_t token_count = 0;        ///< Read or written so far
    size_t context_size = 0;
    bool in_use = false;           ///< A reply or summary is being written
};

/// A document as the model holds it after reading it.
struct DocumentState {
    std::vector<uint8_t> data;     ///< llama.cpp sequence state
    size_t token_count = 0;
    CachePrecision precision = CachePrecision::FP8;
    std::string model_hash;        ///< SHA-256 of the model file that read it
    uint32_t num_layers = 0;
    uint32_t num_heads = 0;
    uint32_t head_dim = 0;
};

/// A saved document, without copying its data.
struct DocumentRef {
    const std::vector<uint8_t>& data;
    size_t token_count;
    CachePrecision precision;
    std::string model_hash;
};

struct DocumentError {
    enum class Kind { None, TooLong, ModelUnavailable, ModelChanged, Failed };
    Kind kind = Kind::None;
    std::string message;           ///< Suitable for the user

    explicit operator bool() const { return kind != Kind::None; }
};

namespace chat {

/// Number of leading tokens two prompts share.
size_t common_prefix(const std::vector<int32_t>& a, const std::vector<int32_t>& b);

/// Removes an empty <think></think> block at the start, and outer whitespace.
std::string visible_reply(const std::string& raw);

/// How a reply without reasoning starts, if the model's chat template defines it
/// the way Qwen3 does; otherwise empty. Such a model may not close the block itself.
std::string closed_reasoning(const std::string& chat_template);

/// Identifies the first `count` messages of a conversation with a model.
uint64_t fingerprint(const std::string& model,
                     const std::vector<ChatMessageData>& messages, size_t count);

/// Hashes of the first message, the first two, and so on. A reply counts as the same
/// with and without an empty reasoning block.
std::vector<uint64_t> history_hashes(const std::string& scope,
                                     const std::vector<ChatMessageData>& messages);

/**
 * Remembers replies as the model wrote them. Clients send them back without the
 * reasoning markup, and then they would not be recognised as loaded.
 */
class ReplyStore {
public:
    /// `history` is the hash of the messages before the reply.
    void put(uint64_t history, std::string raw);
    /// The original of `shown`, or `shown` itself.
    std::string find(uint64_t history, const std::string& shown);

private:
    static constexpr size_t kMaxBytes = 16 * 1024 * 1024;
    std::mutex mutex_;
    std::list<std::pair<uint64_t, std::string>> entries_;  // Newest first
    std::unordered_map<uint64_t, std::list<std::pair<uint64_t, std::string>>::iterator> by_history_;
    size_t bytes_ = 0;
};

/**
 * Hides an empty <think></think> block at the start of a streamed reply. Models
 * asked not to reason still produce one, spread over several tokens.
 */
class EmptyThinkFilter {
public:
    std::string push(const std::string& text);
    /// Text still held back when the stream ends.
    std::string finish();

private:
    bool active_ = true;
    bool skip_whitespace_ = false;
    std::string held_;
};

/**
 * Remembers which leading messages of a conversation were replaced, and by what
 * summary. Clients resend the full history, so this is looked up by content.
 */
class CompactionStore {
public:
    struct Match {
        size_t covered = 0;        ///< Leading messages that are replaced
        std::string summary;       ///< Empty when they were dropped
    };

    void put(uint64_t key, std::string summary);
    /// The longest replaced prefix of this conversation that leaves a message.
    std::optional<Match> find(const std::string& model,
                              const std::vector<ChatMessageData>& messages);

private:
    static constexpr size_t kCapacity = 128;
    std::mutex mutex_;
    std::list<std::pair<uint64_t, std::string>> entries_;  // Newest first
};

}  // namespace chat
}  // namespace snapllm
