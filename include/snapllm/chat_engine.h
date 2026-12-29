/**
 * @file chat_engine.h
 * @brief Computes several chats with one model at the same time
 */

#pragma once

#include "chat_session.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct llama_context;
struct llama_model;

namespace snapllm {

/// Tokens that the memory of the chats must be able to take back (`n_rs_seq`), so that a model
/// can check guesses. 0 for models that need no preparation, or cannot do it.
uint32_t tokens_to_take_back(const llama_model* model);

/**
 * All chats of a model share one llama.cpp context. A thread of the engine computes the
 * next token of every running chat in one step, which is much faster than one after the
 * other, and reads new prompts in between.
 *
 * Where a reply repeats a part of the conversation, several tokens are written in one step:
 * they are guessed, and the model checks them. See Drafter.
 *
 * The chats also share the memory of the context. Each reserves what it may need before
 * it starts, so running chats never run out of it; a chat that does not fit waits.
 * Finished conversations stay loaded until their space is needed.
 *
 * Hybrid and recurrent models keep one state for the whole text, so a conversation cannot go
 * back to where a new prompt differs. For these, bookmarks keep the state at a few points.
 */
class ChatEngine {
public:
    using Callback = std::function<bool(const std::string&, int, bool)>;

    /// Takes over `context`. `lease` keeps the model loaded. A conversation has at most
    /// `conversation_size` tokens.
    ChatEngine(llama_context* context, std::shared_ptr<void> lease, size_t conversation_size);
    /// Must not be called while run() is.
    ~ChatEngine();
    ChatEngine(const ChatEngine&) = delete;
    ChatEngine& operator=(const ChatEngine&) = delete;

    /**
     * Reads `prompt` and writes a reply, or only reads if `options.max_tokens` is 0.
     * `callback` gets each token on the calling thread; returning false stops the reply.
     * `prompt` must not be empty and must fit into a conversation.
     */
    void run(const std::vector<int32_t>& prompt, const ChatOptions& options,
             const Callback& callback, ChatStats& stats);

    /// The finished conversation that has most in common with `prompt` is the next to go.
    void forget(const std::string& owner, const std::vector<int32_t>& prompt);

    std::vector<ChatSessionInfo> conversations(const std::string& model_name) const;
    const llama_model* model() const;
    size_t conversation_size() const { return conversation_size_; }
    /// The context cannot be used any more.
    bool broken() const;

private:
    struct Job;
    /// A copy of the memory at an earlier point of a conversation, to go on from there.
    struct Bookmark {
        int32_t sequence = 0;
        size_t tokens = 0;             ///< From the beginning
    };
    struct Conversation {
        int32_t sequence = 0;
        std::vector<Bookmark> bookmarks;  ///< In order. Only for models that need them
        std::string owner;
        std::vector<int32_t> tokens;   ///< What the context holds
        size_t prompt_size = 0;        ///< What the next prompt has to contain to go on from here
        bool has_gap = false;          ///< A text with a gap, see ChatOptions::plain
        bool keep = true;
        bool busy = false;
        size_t reserved = 0;           ///< Tokens it may grow to while busy
        uint64_t used = 0;
    };
    struct Step;

    void work();
    void start_waiting_jobs();
    bool start(Job& job);
    Conversation& place(Job& job);
    size_t reusable_tokens(const Conversation& conversation, size_t shared) const;
    void drop_old_gaps(const std::string& owner, const Conversation* except);
    int32_t free_sequence(const Conversation* except, int32_t needed);
    void remove_bookmark(Conversation& conversation, size_t index);
    void set_bookmark(Conversation& conversation);
    bool drop_oldest(const Conversation* except = nullptr);
    void erase(Conversation& conversation);
    size_t memory_in_use() const;
    size_t shared_tokens(const Conversation& conversation, const std::vector<int32_t>& prompt) const;
    std::vector<int32_t> draft(Job& job, size_t most) const;
    void compute(std::unique_lock<std::mutex>& lock);
    void finish(Job& job);
    void fail(const std::string& error);

    llama_context* context_;
    std::shared_ptr<void> lease_;
    const size_t conversation_size_;
    const size_t memory_;              ///< Tokens that all conversations have together
    const size_t max_conversations_;
    const bool divisible_;             ///< Any number of tokens can be taken back or shared
    const size_t longest_draft_;       ///< Wrong guesses that the model can take back

    mutable std::mutex mutex_;
    std::condition_variable work_;
    std::deque<std::shared_ptr<Job>> waiting_;
    std::vector<std::shared_ptr<Job>> running_;
    std::list<Conversation> conversations_;
    uint64_t clock_ = 0;
    size_t reading_step_ = 128;        ///< Prompt tokens per step while others write
    bool broken_ = false;
    bool stop_ = false;
    std::thread thread_;               ///< The only one that uses the context
};

}  // namespace snapllm
