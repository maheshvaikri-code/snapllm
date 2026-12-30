/**
 * @file load_balancing.h
 * @brief Decides which of several models answers a chat
 */

#pragma once

#include "snapllm/chat_message.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace snapllm {

/// FNV-1a over several texts. The borders between them count.
struct TextHash {
    uint64_t value = 14695981039346656037ULL;
    void add(const std::string& text);
    void add_pictures(const ChatMessageData& message);
};

enum class RouteMode {
    Order,                     ///< The first model that works
    Overflow,                  ///< In order, but full servers come last
    Share,                     ///< Where the conversation is, or else the least busy one
    Cheapest,                  ///< The lowest price; of equal ones as with Share
    Fastest,                   ///< The quickest replies lately
    Split                      ///< Each model gets its share of the new conversations
};
inline constexpr RouteMode kRouteModes[] = {RouteMode::Order, RouteMode::Overflow, RouteMode::Share, RouteMode::Cheapest, RouteMode::Fastest, RouteMode::Split};

/// Whether conversations stay where they are, and new ones take turns.
inline bool keeps_conversations(RouteMode mode) { return mode != RouteMode::Order && mode != RouteMode::Overflow; }

const char* route_mode_name(RouteMode mode);
std::optional<RouteMode> parse_route_mode(const std::string& name);

/// Without a try for so long, a model may have become faster, or work again.
inline constexpr double kOldSeconds = 600.0;
/// With Fastest, about one of so many new conversations goes to a model that was not tried for kOldSeconds.
inline constexpr uint64_t kTryOthers = 20;

/// The state of a model and the computer that runs it.
struct ModelState {
    size_t chats = 0;          ///< In progress on that computer
    size_t parallel = 1;       ///< Chats it can answer at the same time
    bool paused = false;       ///< It failed recently
    double price = 0.0;        ///< Of this request, about. Models of one's own cost nothing
    double seconds = 0.0;      ///< For a usual reply; 0 if it is not known
    double tried_ago = 1e9;    ///< Seconds since the end of the latest try
    bool being_tried = false;  ///< This model has a chat in progress
    bool failing = false;      ///< Its latest replies were all errors
    int share = 0;             ///< With Split. 0: only if the others cannot answer
};

/// How long models take, from their latest replies. Only in memory.
class ModelSpeeds {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr size_t kMaxModels = 2000;
    static constexpr double kUsualTokens = 200.0;
    static constexpr int kFailures = 3;  ///< In a row

    struct Speed {
        double seconds = 0.0;  ///< For a reply of kUsualTokens, with the wait for its first word
        bool exact = false;    ///< Otherwise there were only very short replies, and this is how long they took
        bool failing = false;
        Clock::time_point tried{};
    };

    /// `first` and `last` are the seconds until the first and the last piece of the reply.
    void add(const std::string& model, double first, double last, size_t tokens, Clock::time_point now = Clock::now());
    /// It ended without a time: with an error, or because the client left.
    void add_failure(const std::string& model, bool error, Clock::time_point now = Clock::now());
    std::optional<Speed> find(const std::string& model) const;

private:
    struct Entry {
        double first = 0.0;
        double per_token = 0.0;
        double short_reply = 0.0;
        int failures = 0;
        std::optional<Clock::time_point> measured;  ///< With `per_token`
        Clock::time_point tried{};
    };
    Entry& entry_of(const std::string& model);

    mutable std::mutex mutex_;
    std::unordered_map<std::string, Entry> entries_;
};

/// Sorts the models of a route, best first. None is left out: a paused or full one is
/// better than none. `preferred` already has the conversation in memory, or is empty.
/// `turn` should be different each time, so that equal models take turns. With `explore`, models whose
/// speed is not known get a try.
std::vector<std::string> arrange_models(
    std::vector<std::string> models, RouteMode mode,
    const std::function<ModelState(const std::string&)>& state_of,
    const std::string& preferred = {}, uint64_t turn = 0, bool explore = true);

/// A text that grows while someone types, in pieces for ChatPlacement: the same ones for the next
/// letter. Empty if the text is so short that it does not matter who has it in memory.
std::vector<ChatMessageData> pieces_of_text(const std::string& owner, const std::string& text);

/// Remembers which model answered a conversation, because that one can answer the next
/// message without reading everything again. Keeps only hashes, and only in memory.
class ChatPlacement {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr size_t kMaxChats = 10000;
    static constexpr auto kKeep = std::chrono::minutes(30);

    explicit ChatPlacement(size_t most = kMaxChats) : most_(most) {}

    void remember(const std::vector<ChatMessageData>& messages, const std::string& model,
                  Clock::time_point now = Clock::now());
    /// The model with the longest known beginning of this conversation, or empty.
    std::string find(const std::vector<ChatMessageData>& messages,
                     Clock::time_point now = Clock::now()) const;

    /// The same with hashes of beginnings, the shortest first.
    void remember_key(uint64_t key, const std::string& model, Clock::time_point now = Clock::now());
    std::string find_keys(const std::vector<uint64_t>& beginnings, Clock::time_point now = Clock::now()) const;

private:
    struct Entry {
        uint64_t key;
        std::string model;
        Clock::time_point used;
    };

    const size_t most_;
    mutable std::mutex mutex_;
    std::list<Entry> entries_;     ///< Latest first
    std::unordered_map<uint64_t, std::list<Entry>::iterator> by_key_;
};

}  // namespace snapllm
