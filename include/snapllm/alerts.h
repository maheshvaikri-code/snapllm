/**
 * @file alerts.h
 * @brief Looks for problems and reports them to webhooks
 *
 * One thread looks at limits and servers, another one sends. A webhook that does not
 * answer is tried again later and does not hold up the others. What was not sent yet is
 * lost when the server ends.
 */

#pragma once

#include "snapllm/alert_rules.h"
#include "snapllm/outgoing_posts.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace snapllm::alerts {

class Alerts {
public:
    static constexpr size_t kMaxQueued = 100;           ///< Per webhook. The oldest are dropped

    /// `secrets` must outlive this object. `state` keeps what was reported already.
    Alerts(std::filesystem::path path, std::filesystem::path state, encryption::SecretBox& secrets);
    ~Alerts();
    Alerts(const Alerts&) = delete;
    Alerts& operator=(const Alerts&) = delete;

    /// Begins to look and to send. `look` is called from another thread until `stop`.
    void start(std::function<Situation()> look);
    void stop();
    /// Ends the requests that are sent now, and begins no new ones. Does not wait.
    void cancel();

    struct Delivery {
        int64_t last_success = 0;                       ///< Unix time, 0 if never since the start
        std::string problem;                            ///< Of the last try, or empty
        size_t waiting = 0;
    };
    struct Entry {
        Webhook webhook;
        Delivery delivery;
    };
    /// Why the settings could not be read, or empty.
    const std::string& problem() const { return problem_; }
    int warn_at_percent() const;
    bool set_warn_at_percent(int percent, std::string& error);
    std::vector<Entry> list() const;
    std::optional<Webhook> get(const std::string& id) const;

    /// Adds a webhook if its id is empty. Returns it as it was saved.
    std::optional<Webhook> save(Webhook webhook, bool new_secret, std::string& error);
    /// Returns false and sets no error if there is no such webhook.
    bool remove(const std::string& id, std::string& error);
    /// Sends a test now and waits. Returns what went wrong, or an empty text.
    std::string test(const Webhook& webhook);

    void wrong_keys(const std::string& address);
    /// The caller has to limit how often it reports this.
    void key_from_wrong_place(const std::string& id, const std::string& name, const std::string& address);
    std::vector<Alert> recent() const;                  ///< Newest first

private:
    using Clock = std::chrono::steady_clock;
    struct Queue {
        std::deque<Alert> alerts;
        Delivery delivery;
        int failures = 0;                               ///< In a row
        Clock::time_point next{};                       ///< Not before
        Clock::time_point tried{};
    };
    struct Outcome {
        std::string problem;
        bool try_again = false;
    };

    Outcome send(const Webhook& webhook, const Alert& alert);
    bool store(const Settings& settings, std::string& error);
    void report(std::vector<Alert> alerts);             ///< With `mutex_` held
    void save_state();
    void look_loop();
    void send_loop();

    std::filesystem::path path_;
    std::filesystem::path state_path_;
    encryption::SecretBox& secrets_;
    std::function<Situation()> look_;
    mutable std::mutex mutex_;
    Settings settings_;
    std::string problem_;                               ///< Why the file could not be read. It is then not overwritten
    Watch watch_;
    std::deque<Alert> recent_;
    std::unordered_map<std::string, Queue> queues_;
    bool look_now_ = false;
    bool stopping_ = false;
    std::condition_variable looking_;
    std::condition_variable sending_;
    OutgoingPosts posts_;
    std::mutex state_mutex_;
    std::string saved_state_;
    std::thread looker_;
    std::thread sender_;
};

}  // namespace snapllm::alerts
