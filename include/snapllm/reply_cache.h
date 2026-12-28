/**
 * @file reply_cache.h
 * @brief Keeps finished replies, for when exactly the same request comes again
 *
 * Only in memory: a restart forgets everything. Each API key has its own replies.
 */

#pragma once

#include "chat_message.h"
#include "chat_session.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace snapllm {

struct SavedReply {
    std::string model;
    std::string text;              ///< As the model wrote it, up to where the reader had enough
    size_t prompt_tokens = 0;
    size_t generated_tokens = 0;
    bool hit_length_limit = false;
    double cost = 0.0;             ///< US dollars that it cost once
};

class ReplyCache {
public:
    using Key = std::array<unsigned char, 32>;
    using Clock = std::chrono::steady_clock;

    struct Settings {
        bool on = false;
        std::chrono::minutes keep{60};
        size_t max_bytes = 64 * 1024 * 1024;
    };
    struct Numbers {
        size_t replies = 0;
        size_t bytes = 0;
        uint64_t hits = 0;
        uint64_t misses = 0;       ///< Requests that a model had to answer
        uint64_t saved_tokens = 0; ///< Read and written, that no model had to compute
        double saved_cost = 0.0;   ///< US dollars
    };

    /// Everything that a reply depends on. `messages` are those that the model gets.
    static Key key(const std::string& model, const std::vector<ChatMessageData>& messages, const ChatOptions& options);

    /// Forgets what no longer fits. When switched off, that is everything.
    void configure(const Settings& settings);
    bool on() const { return on_; }
    /// The largest reply that is kept, so that one cannot push out most of the others.
    size_t max_reply_bytes() const;

    /// Null if there is none. Otherwise it counts as a hit.
    std::shared_ptr<const SavedReply> find(const Key& key, Clock::time_point now = Clock::now());
    void count_miss() { ++misses_; }
    /// Changes when something is forgotten. Ask before the model starts: a reply that began
    /// before that is not kept, because the model may have changed.
    uint64_t version() const { return version_; }
    void put(const Key& key, SavedReply reply, uint64_t version, Clock::time_point now = Clock::now());

    /// Of one model, when its name may stand for another one now.
    void forget(const std::string& model);
    void clear();
    Numbers numbers(Clock::time_point now = Clock::now());

private:
    struct Entry {
        Key key;
        std::shared_ptr<const SavedReply> reply;
        size_t bytes = 0;
        Clock::time_point saved;
    };
    using Entries = std::list<Entry>;

    void remove(Entries::iterator entry);
    void remove_old(Clock::time_point now);
    void make_room(size_t bytes);

    mutable std::mutex mutex_;
    Settings settings_;
    Entries entries_;              // Used last comes first
    std::map<Key, Entries::iterator> by_key_;
    size_t bytes_ = 0;
    Clock::time_point cleaned_{};  // When old ones were removed
    uint64_t hits_ = 0;
    uint64_t saved_tokens_ = 0;
    double saved_cost_ = 0.0;
    std::atomic<uint64_t> misses_{0};
    std::atomic<uint64_t> version_{0};
    std::atomic<bool> on_{false};
};

}  // namespace snapllm
