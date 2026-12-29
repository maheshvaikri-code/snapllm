/**
 * @file traces.h
 * @brief Tells a monitoring tool how long each request to a model took, and which models were tried
 *
 * Requests only add to a list. A thread sends it, and drops the oldest if the tool does not answer.
 */

#pragma once

#include "snapllm/outgoing_posts.h"
#include "snapllm/trace_format.h"

#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>

namespace snapllm::traces {

// ----------------------------------------------------------------------------
// The request that a thread works on
// ----------------------------------------------------------------------------

struct Active {
    static constexpr size_t kMaxModels = 100;   ///< A long document needs many steps

    Trace trace;
    bool sampled = true;                        ///< Otherwise it only passes on that it is not
    bool streams = false;
    bool tried_models = false;                  ///< Each attempt was added as it happened
    std::string current;                        ///< Id of the model span that runs now
    std::string operation;                      ///< "chat", "embeddings" ...
};

/// Of this thread. Empty if traces are off, or for requests that are not for models.
std::optional<Active>& active();
/// The header "traceparent" for a request to another server, or empty.
std::string outgoing_parent();

// ----------------------------------------------------------------------------
// Sending
// ----------------------------------------------------------------------------

class Exporter {
public:
    static constexpr size_t kMaxWaiting = 2000; ///< The oldest are dropped
    static constexpr size_t kMaxInOnePost = 200;
    static constexpr size_t kMaxWaitingSpans = 20000;  ///< One request can have many
    static constexpr size_t kMaxSpansInOnePost = 2000; ///< About 1.5 MB. Tools refuse large posts

    /// `secrets` must outlive this object.
    Exporter(std::filesystem::path path, nlohmann::json resource, encryption::SecretBox& secrets);
    ~Exporter();
    Exporter(const Exporter&) = delete;
    Exporter& operator=(const Exporter&) = delete;

    void start();
    /// Sends what is waiting if that works at once.
    void stop();
    /// Ends the requests that are sent now, and begins no new ones. Does not wait.
    void cancel() { tests_.cancel(); }

    /// Why the settings could not be read, or empty.
    const std::string& problem() const { return problem_; }
    Settings settings() const;
    bool save(const Settings& settings, std::string& error);

    /// Decides whether to record a request. Nothing if traces are off.
    std::optional<Active> begin(std::string_view parent_header) const;
    void add(Trace trace);
    /// Sends one trace now and waits. Returns what went wrong, or an empty text.
    std::string test();

    struct Status {
        int64_t last_success = 0;               ///< Unix time, 0 if never since the start
        std::string problem;                    ///< Of the last try, or empty
        size_t waiting = 0;
        uint64_t sent = 0;
        uint64_t dropped = 0;                   ///< Could not be sent, or were refused
    };
    Status status() const;

private:
    struct Outcome {
        std::string problem;
        bool try_again = false;
        int retry_after = 0;
        bool delivered = false;                 ///< Also if the tool did not accept every part
    };
    Outcome send(const Settings& settings, const std::deque<Trace>& traces, OutgoingPosts& posts,
                 std::chrono::seconds longest) const;
    void loop();
    /// These need `mutex_`.
    void drop_oldest();
    std::deque<Trace> take_batch();

    std::filesystem::path path_;
    nlohmann::json resource_;
    encryption::SecretBox& secrets_;
    std::mutex saving_;                         ///< Requests must not wait for the disk
    mutable std::mutex mutex_;
    Settings settings_;
    std::string problem_;                       ///< The file is then not overwritten
    std::deque<Trace> waiting_;
    size_t spans_ = 0;                          ///< In `waiting_`
    size_t sending_ = 0;  ///< Taken out of `waiting_` for the post on its way
    Status status_;
    bool stopping_ = false;
    bool finished_ = false;                     ///< The thread has ended
    bool now_ = false;                          ///< The settings have changed, so try at once
    std::condition_variable wake_;
    OutgoingPosts posts_;
    OutgoingPosts tests_;
    std::thread thread_;
};

}  // namespace snapllm::traces
