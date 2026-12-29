/**
 * @file audit_log.h
 * @brief A record of changes to the server and of refused API keys
 *
 * Entries never contain keys, prompts or replies.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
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

/// One JSON object per line, in files that only their owner can read. The oldest
/// file is removed when a new one is needed.
class AuditLog {
public:
    static constexpr int kOldFiles = 4;

    explicit AuditLog(std::filesystem::path path, uintmax_t max_file_bytes = 5 * 1024 * 1024);

    bool add(AuditEntry entry);
    /// The latest entries, newest first.
    std::vector<AuditEntry> latest(size_t count) const;
    /// The latest entries of two logs.
    static std::vector<AuditEntry> latest_of(const AuditLog& a, const AuditLog& b, size_t count);

private:
    std::filesystem::path file(int age) const;

    std::filesystem::path path_;
    uintmax_t max_file_bytes_;
    mutable std::mutex mutex_;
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
