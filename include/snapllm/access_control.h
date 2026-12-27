/**
 * @file access_control.h
 * @brief Named API keys with limits, and the token usage of every key
 *
 * The admin key (or, on a server that only accepts local connections, anyone)
 * has full control. Named keys can only run models, within their limits.
 * Usage is stored as daily totals; prompts and replies are never stored.
 */

#pragma once

#include <condition_variable>
#include <cstdint>
#include <ctime>
#include <deque>
#include <filesystem>
#include <functional>
#include <istream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace snapllm {

enum class Role {
    Rejected,   ///< Unknown key
    User,       ///< Uses models
    Viewer,     ///< Sees usage, metrics and the audit log, but uses no models
    Operator,   ///< User and viewer, who also loads models and changes routes
    Admin       ///< Everything
};
const char* role_name(Role role);
/// "user", "viewer", "operator" or "admin".
std::optional<Role> parse_role(std::string_view name);
/// Whether a role may send this request. Whatever is not known is only for admins.
bool role_allows(Role role, std::string_view method, std::string_view path);
/// Requests that count towards the limits of a key.
bool is_model_endpoint(std::string_view method, std::string_view path);

/// What a named key may do. Zero and an empty list mean "no limit". Admins have no limits.
struct ApiKeyLimits {
    Role role = Role::User;
    std::vector<std::string> allowed_models;
    uint64_t requests_per_minute = 0;
    uint64_t tokens_per_day = 0;       ///< Input and output, by server date
    uint64_t tokens_per_month = 0;     ///< Input and output, by calendar month
    bool allow_cloud = false;          ///< Chats may leave this network
    double cost_per_month = 0.0;       ///< US dollars for cloud models
};

struct ApiKey {
    std::string id;                    ///< Not secret; used in URLs and usage rows
    std::string name;
    std::string hint;                  ///< Last characters of the key, to recognise it
    std::string hash;                  ///< SHA-256; the key itself is not stored
    int64_t created_at = 0;
    bool enabled = true;
    bool deleted = false;              ///< Kept so that past usage has a name
    ApiKeyLimits limits;
};

/// Who sent a request.
struct Caller {
    using Role = snapllm::Role;
    static constexpr const char* kAdminId = "admin";

    Role role = Role::Rejected;
    std::string key_id;
    ApiKeyLimits limits;

    bool may_use(const std::string& model) const;
};

/// Named keys, stored in a file that only its owner can read.
class ApiKeyStore {
public:
    static constexpr std::string_view kPrefix = "snapllm_";
    static constexpr size_t kMaxKeys = 1000;

    explicit ApiKeyStore(std::filesystem::path path);

    /// Creates a key and returns it with the secret, which cannot be read again.
    /// On failure the secret is empty and `error` explains why.
    std::pair<ApiKey, std::string> create(const std::string& name, const ApiKeyLimits& limits,
                                          std::string& error);
    /// Replaces the name, state and limits of a key.
    bool update(const std::string& id, const std::string& name, bool enabled,
                const ApiKeyLimits& limits, std::string& error);
    bool remove(const std::string& id, std::string& error);

    std::optional<ApiKey> get(const std::string& id) const;  ///< Not deleted ones
    std::optional<ApiKey> find(std::string_view secret) const;  ///< Enabled ones only
    std::vector<ApiKey> list() const;                        ///< Not deleted ones
    std::string name_of(const std::string& id) const;        ///< Also of deleted keys
    bool damaged() const { return !problem_.empty(); }                ///< The file could not be read

private:
    bool save(const std::vector<ApiKey>& keys, std::string& error);
    std::string check_name(const std::string& name, const std::string& own_id) const;

    std::filesystem::path path_;
    mutable std::mutex mutex_;
    std::vector<ApiKey> keys_;
    std::string problem_;              ///< Why the file could not be read. It is then not overwritten
};

struct UsageAmount {
    uint64_t requests = 0;
    uint64_t input_tokens = 0;
    uint64_t cached_tokens = 0;        ///< Part of the input that was still loaded
    uint64_t output_tokens = 0;
    double latency_ms = 0.0;           ///< Sum over the requests
    double cost = 0.0;                 ///< US dollars for cloud models

    uint64_t tokens() const { return input_tokens + output_tokens; }
    UsageAmount& operator+=(const UsageAmount& other);
};

struct UsageRow {
    std::string date;                  ///< YYYY-MM-DD in the server's time zone
    std::string key_id;
    std::string model;
    UsageAmount amount;
};

/// Daily totals per key and model, written to disk a few seconds after a change.
class UsageStore {
public:
    using Clock = std::function<std::time_t()>;
    static constexpr int kKeepDays = 400;

    explicit UsageStore(std::filesystem::path path, Clock clock = {});
    ~UsageStore();
    UsageStore(const UsageStore&) = delete;
    UsageStore& operator=(const UsageStore&) = delete;

    void record(const std::string& key_id, const std::string& model, const UsageAmount& amount);

    struct Refusal {
        std::string message;
        int64_t retry_after = 0;       ///< Seconds
    };
    /// Counts a request of this key, or says which limit it has reached. A running
    /// request may still exceed a token limit, because its length is not known.
    std::optional<Refusal> admit(const std::string& key_id, const ApiKeyLimits& limits);

    /// Sets money aside for a chat with a cloud model, so that chats at the same time
    /// cannot exceed a budget together. It is free again when the result is destroyed,
    /// which must be after `record`. Limits of 0 mean "no limit". On refusal returns
    /// nothing and explains why.
    std::shared_ptr<void> reserve(const std::string& key_id, double key_limit, const std::string& server,
                                  double server_limit, double cost, std::string& error);
    /// This month's cost of the models called "<server>/...".
    double server_cost(const std::string& server) const;

    /// Rows from `from` to `to` inclusive, oldest first. An empty key means all keys.
    std::vector<UsageRow> rows(const std::string& from, const std::string& to,
                               const std::string& key_id = {}) const;
    UsageAmount today(const std::string& key_id) const;
    UsageAmount this_month(const std::string& key_id) const;
    int64_t last_used(const std::string& key_id) const;  ///< 0 if never

    /// Server date, moved by a number of days.
    std::string date(int days = 0) const;
    static bool is_date(const std::string& text);

    bool flush();
    /// Whether this is the content of a usage file that this version can read.
    static bool is_valid(const std::string& content);

private:
    using Day = std::map<std::pair<std::string, std::string>, UsageAmount>;

    struct Content {
        std::map<std::string, Day> days;
        std::unordered_map<std::string, int64_t> last_used;
    };
    static Content parse(std::istream& input);  ///< Throws
    void load();
    UsageAmount total_locked(const std::string& from, const std::string& key_id) const;
    void write_loop();
    double server_cost_locked(const std::string& from, const std::string& server) const;

    std::filesystem::path path_;
    Clock clock_;
    mutable std::mutex mutex_;
    std::map<std::string, Day> days_;
    std::unordered_map<std::string, int64_t> last_used_;
    std::unordered_map<std::string, std::deque<std::time_t>> recent_;  ///< Last minute
    std::map<std::string, double> reserved_by_key_;
    std::map<std::string, double> reserved_by_server_;
    bool changed_ = false;
    bool keep_file_ = false;           ///< It is from a newer version, so do not write it
    bool stopping_ = false;
    std::mutex file_mutex_;
    std::condition_variable wake_;
    std::thread writer_;
};

/// CSV with a header line. Text that a spreadsheet could run as a formula is quoted.
std::string usage_csv(const std::vector<UsageRow>& rows,
                      const std::function<std::string(const std::string&)>& key_name);

}  // namespace snapllm
