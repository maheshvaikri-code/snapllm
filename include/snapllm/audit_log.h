/**
 * @file audit_log.h
 * @brief A record of changes to the server and of refused API keys
 *
 * Entries never contain keys, prompts or replies.
 */

#pragma once

#include "encryption.h"

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace snapllm {

struct AuditEntry {
    std::string time;          ///< UTC, ISO 8601; set by the log
    std::string action;        ///< For example "key.create"
    std::string target;        ///< What was changed, in a few words
    std::string actor;         ///< Id of the key, or empty if it was refused
    std::string address;       ///< Of the client; behind a proxy, that of the proxy
    std::string request_id;
    int status = 0;            ///< HTTP status; 400 and above means nothing was changed
};

/// What a check of the log found.
struct AuditProblem {
    enum class Kind {
        Changed,      ///< Not as it was written, or written with another encryption key
        Missing,      ///< Entries are gone, or could not be written
        Order,        ///< Copied or moved
        Restarted,    ///< The numbers begin again, so entries before may be gone
        Start,        ///< Nobody knows where the log began, because the file that says so is gone or was changed
        Unprotected,  ///< Without a checksum, after entries that have one
    };
    Kind kind;
    uint64_t count = 0;        ///< Of entries that follow each other
    std::string after;         ///< Time of the last good entry before it, or empty
};

struct AuditCheck {
    uint64_t good = 0;
    uint64_t earlier = 0;               ///< From before SnapLLM wrote checksums; nothing is known about them
    std::string since;                  ///< When it began to write them
    bool no_key = false;                ///< Nothing could be checked
    uint64_t last_number = 0;
    std::string last_time;
    std::vector<AuditProblem> problems; ///< The first 100
    uint64_t problem_count = 0;
};

/// One JSON object per line, in files that only their owner can read. The oldest
/// file is removed when a new one is needed.
///
/// Each entry has a number and a checksum made with a secret key. A small file beside the log, with a checksum
/// too, says where the log begins, and at an orderly stop where it ended. So a check notices entries that were
/// changed, removed or added by somebody without that key. Two things need a look at what was noted elsewhere:
/// an end that was cut off after a crash, and a log that was replaced as a whole, which then looks new.
class AuditLog {
public:
    static constexpr int kOldFiles = 4;

    /// Returns the key for the checksums, and may create it if asked to.
    using KeySource = std::function<std::optional<encryption::Key>(bool create, std::string& error)>;
    using Filter = std::function<bool(const AuditEntry&)>;

    explicit AuditLog(std::filesystem::path path, KeySource key = {}, uintmax_t max_file_bytes = 5 * 1024 * 1024);
    ~AuditLog();
    AuditLog(const AuditLog&) = delete;
    AuditLog& operator=(const AuditLog&) = delete;

    bool add(AuditEntry entry);
    /// The latest entries that fit, newest first.
    std::vector<AuditEntry> latest(size_t count, const Filter& fits = {}) const;
    /// The latest entries of two logs.
    static std::vector<AuditEntry> latest_of(const AuditLog& a, const AuditLog& b, size_t count, const Filter& fits = {});
    AuditCheck check() const;

private:
    struct State {
        std::string series;          ///< Entries with the same one are numbered together
        std::string since;
        uint64_t first = 1;          ///< Number of the oldest entry that is kept
        uint64_t last = 0;           ///< There were at least so many
        uint64_t earlier = 0;        ///< Entries without a checksum at the beginning
        bool start_unknown = false;
        bool restarted = false;
    };

    std::filesystem::path beside(const std::string& ending) const;
    std::filesystem::path file(int age) const { return beside(age > 0 ? "." + std::to_string(age) : ""); }
    /// Everything that is kept, the newest first. One of them only exists while files are renamed.
    std::vector<std::filesystem::path> files() const;
    bool load_key(bool create) const;
    std::optional<State> read_state() const;
    void save_state();
    void begin();
    void start_new_file();

    std::filesystem::path path_;
    KeySource key_;
    uintmax_t max_file_bytes_;
    mutable std::mutex mutex_;
    mutable std::optional<encryption::Key> secret_;
    mutable bool key_problem_reported_ = false;
    bool started_ = false;       ///< Whether the state is known
    State state_;
    bool state_saved_ = false;
    bool torn_ = true;           ///< The file may end in the middle of a line
};

/// Counts wrong API keys per client address and minute. A correct key is never held
/// up, because many users can share one address, for example behind a proxy.
class WrongKeyCounter {
public:
    using Clock = std::function<std::time_t()>;
    static constexpr int kPerMinute = 20;

    explicit WrongKeyCounter(Clock clock = [] { return std::time(nullptr); }) : clock_(std::move(clock)) {}

    struct Result {
        int count = 0;                 ///< In this minute; stops one above the limit
        int64_t retry_after = 0;       ///< Seconds; 0 if the client is below the limit
        bool report = false;           ///< The first one, or the first over the limit
    };
    Result add(const std::string& address);

private:
    static constexpr size_t kMaximumAddresses = 10000;
    struct Window {
        std::time_t start = 0;
        int count = 0;
    };

    Clock clock_;
    std::mutex mutex_;
    std::map<std::string, Window> windows_;
};

}  // namespace snapllm
