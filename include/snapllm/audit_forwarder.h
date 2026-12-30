/**
 * @file audit_forwarder.h
 * @brief Sends new entries of the audit log to another program, such as Splunk
 *
 * The files of the log are the queue. A small file beside them says what has arrived, so nothing is lost
 * while the other side is away or SnapLLM restarts. An entry can arrive twice, with the same number.
 */

#pragma once

#include "snapllm/audit_format.h"
#include "snapllm/outgoing_posts.h"

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace snapllm::audit_forward {

class Forwarder {
public:
    static constexpr size_t kMaxInOnePost = 500;

    struct Log {
        std::string name;
        AuditLog* log;
    };
    using NameOf = std::function<std::string(const std::string& actor)>;

    /// `secrets` and the logs must outlive this object.
    Forwarder(std::filesystem::path path, std::filesystem::path positions_path, Source source, encryption::SecretBox& secrets,
              std::vector<Log> logs, NameOf name_of);
    ~Forwarder();
    Forwarder(const Forwarder&) = delete;
    Forwarder& operator=(const Forwarder&) = delete;

    void start();
    /// Sends what is waiting if that works at once.
    void stop();
    /// Ends a test that runs now. Does not wait.
    void cancel() { tests_.cancel(); }

    /// Why the settings could not be read, or empty.
    const std::string& problem() const { return problem_; }
    Settings settings() const;
    /// The first time, sending begins with the next entry. Later it goes on where it was.
    bool save(const Settings& settings, std::string& error);
    /// Tries to send everything that waits, for at most this long.
    void flush(std::chrono::seconds longest);
    /// Sends one entry now that is not in the log. Returns what went wrong, or an empty text.
    std::string test(AuditEntry entry);

    struct Status {
        int64_t last_success = 0;               ///< Unix time, 0 if never since the start or the last change
        std::string problem;                    ///< Of the last try, or empty
        std::optional<std::chrono::steady_clock::time_point> failing_since;
        uint64_t waiting = 0;
        uint64_t sent = 0;
        uint64_t lost = 0;                      ///< Refused, or gone from the log before they were sent
    };
    Status status() const;

private:
    struct Outcome {
        Verdict verdict;
        int retry_after = 0;
    };
    Outcome send(const Settings& settings, const std::vector<Item>& items, OutgoingPosts& posts, std::chrono::seconds longest) const;
    /// Sends until nothing waits. Returns false if it has to try again later.
    bool send_waiting(bool last, int& retry_after);
    void save_state();
    /// Whether it accepts an entry that is surely good.
    bool accepts_others(const Settings& settings, bool last);
    void loop();

    std::filesystem::path path_;
    std::filesystem::path positions_path_;
    Source source_;
    encryption::SecretBox& secrets_;
    std::vector<Log> logs_;
    NameOf name_of_;
    std::string changed_outside_;               ///< What the settings are now, if somebody changed the file
    std::string problem_;                       ///< The file is then not overwritten
    std::mutex saving_;                         ///< Of files
    mutable std::mutex mutex_;                  ///< Never held while a log is asked
    Settings settings_;
    uint64_t changes_ = 0;                      ///< Of the settings
    Positions positions_;
    Status status_;
    size_t at_once_ = kMaxInOnePost;            ///< Fewer if the other side refuses large posts
    bool more_ = true;                          ///< There may be something to send
    bool now_ = false;                          ///< Without a pause
    uint64_t asked_ = 0;                        ///< Calls of `flush`
    uint64_t answered_ = 0;
    bool stopping_ = false;
    bool finished_ = false;                     ///< The thread has ended
    std::condition_variable wake_;
    OutgoingPosts posts_;
    OutgoingPosts tests_;
    std::thread thread_;
};

}  // namespace snapllm::audit_forward
