/**
 * @file access_control.h
 * @brief Named API keys with limits, and the token usage of every key
 *
 * The admin key (or, on a server that only accepts local connections, anyone)
 * has full control. Named keys can only run models, within their limits. Keys and
 * people can belong to a team, whose limits they share. Both limits have to allow
 * a request.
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
#include <tuple>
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
    std::string team;                  ///< Id of the team whose limits count as well, or empty
    std::vector<std::string> allowed_models;
    uint64_t requests_per_minute = 0;
    uint64_t tokens_per_day = 0;       ///< Input and output, by server date
    uint64_t tokens_per_month = 0;     ///< Input and output, by calendar month
    bool allow_cloud = false;          ///< Chats may leave this network
    double cost_per_month = 0.0;       ///< US dollars for cloud models
    std::vector<std::string> tool_servers;  ///< Whose tools may be used. Empty: none, "*": all
};

/// When and from where a key works. Teams and people have no such limits.
struct ApiKeyAccess {
    int64_t expires_at = 0;            ///< Unix time; 0 means never
    std::vector<std::string> networks; ///< Such as "10.0.0.0/8". Empty means everywhere
    int64_t old_until = 0;             ///< The secret before the last renewal works until then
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
    std::string owner{};               ///< The person who made it. It then has the limits of this person
    ApiKeyAccess access{};
    int64_t end_chosen_at = 0;         ///< When `expires_at` was last changed
    int64_t renewed_at = 0;            ///< 0 if it never was
    std::string old_hint{};            ///< Of the secret before the last renewal, and its hash
    std::string old_hash{};

    bool expired(int64_t now) const { return access.expires_at != 0 && now >= access.expires_at; }
    bool old_works(int64_t now) const { return !old_hash.empty() && now < access.old_until && !expired(now); }
};

/// What a secret leads to.
struct FoundKey {
    enum class State {
        Unknown,                       ///< Also if the key is turned off or deleted
        Works,
        Expired,
        Replaced                       ///< It was renewed, and the old secret has ended
    };
    State state = State::Unknown;
    ApiKey key{};                      ///< Unless it is unknown
};

/// Keys and people who share limits.
struct Team {
    std::string id;
    std::string name;
    int64_t created_at = 0;
    bool enabled = true;               ///< Otherwise its members cannot use models
    bool deleted = false;              ///< Kept so that past usage has a name
    ApiKeyLimits limits;               ///< For all together. Role and team have no meaning here
};

/// Who sent a request.
struct Caller {
    using Role = snapllm::Role;
    static constexpr const char* kAdminId = "admin";

    Role role = Role::Rejected;
    std::string key_id;
    ApiKeyLimits limits;
    std::optional<Team> team;          ///< What `limits.team` names. If it is missing, no model may be used
    std::string refused{};             ///< Why a key that was given out does not work now. `key_id` names it
    std::string personal_key{};        ///< Id of the key, if a person uses one instead of signing in
    bool wrong_address = false;        ///< It is refused because of where the request comes from

    /// Whether the key and its team both allow a model, by its name or as part of `route`.
    bool may_use(const std::string& model, const std::string& route = {}) const;
    bool may_use_cloud() const;
    /// Unlike models, tools have to be allowed: they can change things.
    bool may_use_tools_of(const std::string& server) const;
    /// Why the team does not let this caller use any model, or empty.
    std::string team_problem() const;
};

/// Named keys and teams, stored in one file that only its owner can read. They are together
/// so that a key can never be restored without the limits of its team.
class ApiKeyStore {
public:
    static constexpr size_t kMaxTeams = 200;
    static constexpr std::string_view kPrefix = "snapllm_";
    static constexpr size_t kMaxKeys = 1000;
    static constexpr size_t kMaxNetworks = 100;
    static constexpr size_t kMaxOfOnePerson = 10;
    static constexpr size_t kMaxPersonal = 10000;             ///< Of all people
    static constexpr int64_t kMaxOldSeconds = 30 * 86400;     ///< For the old secret after a renewal
    static constexpr int64_t kLatestExpiry = 253402300799;    ///< The end of the year 9999
    using Clock = std::function<std::time_t()>;

    explicit ApiKeyStore(std::filesystem::path path, Clock clock = {});

    /// Creates a key and returns it with the secret, which cannot be read again.
    /// On failure the secret is empty and `error` explains why.
    std::pair<ApiKey, std::string> create(const std::string& name, const ApiKeyLimits& limits,
                                          std::string& error, const ApiKeyAccess& access = {},
                                          const std::string& owner = {});
    /// Replaces the name, state and limits of a key, and also when and where it works if that is
    /// given. The time of the old secret can only get shorter.
    bool update(const std::string& id, const std::string& name, bool enabled,
                const ApiKeyLimits& limits, std::string& error,
                const std::optional<ApiKeyAccess>& access = std::nullopt);
    /// Gives the key a new secret. The present one works for `keep_old_seconds` more, but not
    /// longer than it would have, and one from an earlier renewal ends now. Without `expires_at`
    /// the end stays as it is.
    std::pair<ApiKey, std::string> renew(const std::string& id, int64_t keep_old_seconds,
                                         std::optional<int64_t> expires_at, std::string& error);
    bool remove(const std::string& id, std::string& error);

    std::optional<ApiKey> get(const std::string& id) const;  ///< Not deleted ones
    FoundKey look_up(std::string_view secret) const;
    std::optional<ApiKey> find(std::string_view secret) const;  ///< Only one that works now
    int64_t now() const { return static_cast<int64_t>(clock_()); }
    std::vector<ApiKey> list() const;                        ///< Not deleted ones
    std::string name_of(const std::string& id) const;        ///< Also of deleted keys
    bool damaged() const { return !problem_.empty(); }                ///< The file could not be read

    std::optional<Team> create_team(const std::string& name, bool enabled, const ApiKeyLimits& limits,
                                    std::string& error);
    bool update_team(const std::string& id, const std::string& name, bool enabled,
                     const ApiKeyLimits& limits, std::string& error);
    /// Only a team without keys, because they would lose its limits.
    bool remove_team(const std::string& id, std::string& error);
    std::optional<Team> team(const std::string& id) const;   ///< Not deleted ones
    std::vector<Team> teams() const;                         ///< Not deleted ones
    std::string team_name_of(const std::string& id) const;   ///< Also of deleted teams

private:
    bool save(std::vector<ApiKey> keys, std::vector<Team> teams, std::string& error);
    /// Names are unique for each owner, so that nobody learns the names of others.
    std::string check_name(const std::string& name, const std::string& own_id, const std::string& owner) const;
    std::string check_team_name(const std::string& name, const std::string& own_id) const;
    bool has_team(const std::string& id) const;
    /// Brings the networks into their usual form. The end must be later than now, unless it is `before`.
    std::string check_access(ApiKeyAccess& access, int64_t before) const;

    std::filesystem::path path_;
    Clock clock_;
    mutable std::mutex mutex_;
    std::vector<ApiKey> keys_;
    std::vector<Team> teams_;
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
    std::string team{};                ///< Of the key at that time, or empty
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

    /// Usage stays with the team that it was recorded for, also if the key moves or is deleted.
    void record(const std::string& key_id, const std::string& model, const UsageAmount& amount,
                const std::string& team = {});

    struct Refusal {
        std::string message;
        int64_t retry_after = 0;       ///< Seconds
    };
    /// Counts a request of this caller, or says which limit of the key or its team is
    /// reached. A running request may still exceed a token limit, because its length is
    /// not known. `is_new` is false to check the tokens again during a request.
    std::optional<Refusal> admit(const Caller& caller, bool is_new = true, size_t requests = 1);

    /// Whose budgets a chat with a cloud model counts against. Limits of 0 mean "no limit".
    struct Payer {
        std::string key_id;
        double key_limit = 0.0;
        std::string team;
        double team_limit = 0.0;
    };

    /// Sets money aside for a chat with a cloud model, so that chats at the same time
    /// cannot exceed a budget together. It is free again when the result is destroyed,
    /// which must be after `record`. Limits of 0 mean "no limit". On refusal returns
    /// nothing and explains why.
    std::shared_ptr<void> reserve(const Payer& payer, const std::string& server,
                                  double server_limit, double cost, std::string& error);
    enum class Budget { Key, Team, Server };
    /// Whether a chat was refused this month because the rest of this budget was too small.
    bool budget_refused(Budget kind, const std::string& id, double limit) const;
    /// This month's cost of the models called "<server>/...".
    double server_cost(const std::string& server) const;

    /// Rows from `from` to `to` inclusive, oldest first. An empty key or team means all.
    std::vector<UsageRow> rows(const std::string& from, const std::string& to,
                               const std::string& key_id = {}, const std::string& team = {}) const;
    UsageAmount team_today(const std::string& team) const;
    UsageAmount team_this_month(const std::string& team) const;
    UsageAmount today(const std::string& key_id) const;
    UsageAmount this_month(const std::string& key_id) const;
    /// For personal keys, whose usage counts for the person. Remembers the time, about once a minute.
    void mark_used(const std::string& key_id);
    void forget(const std::string& key_id);
    int64_t last_used(const std::string& key_id) const;  ///< 0 if never

    /// Server date, moved by a number of days.
    std::string date(int days = 0) const;
    static bool is_date(const std::string& text);

    bool flush();
    /// Whether this is the content of a usage file that this version can read.
    static bool is_valid(const std::string& content);

private:
    using Who = std::tuple<std::string, std::string, std::string>;  ///< Key, model and team
    using Day = std::map<Who, UsageAmount>;

    struct Content {
        std::map<std::string, Day> days;
        std::unordered_map<std::string, int64_t> last_used;
    };
    static Content parse(std::istream& input);  ///< Throws
    void load();
    UsageAmount total_locked(const std::string& from, const std::string& key_id) const;
    UsageAmount team_total_locked(const std::string& from, const std::string& team) const;
    void write_loop();
    double server_cost_locked(const std::string& from, const std::string& server) const;

    std::filesystem::path path_;
    Clock clock_;
    mutable std::mutex mutex_;
    std::map<std::string, Day> days_;
    std::unordered_map<std::string, std::map<std::string, UsageAmount>> team_days_;  ///< Sums of days_
    std::unordered_map<std::string, int64_t> last_used_;
    std::unordered_map<std::string, std::deque<std::time_t>> recent_;  ///< Last minute
    std::map<std::string, double> reserved_by_key_;
    std::map<std::string, double> reserved_by_team_;
    std::map<std::string, double> reserved_by_server_;
    std::map<std::pair<Budget, std::string>, std::pair<std::string, double>> refused_;  ///< Month and limit. Not stored
    bool changed_ = false;
    bool keep_file_ = false;           ///< It is from a newer version, so do not write it
    bool stopping_ = false;
    std::mutex file_mutex_;
    std::condition_variable wake_;
    std::thread writer_;
};

/// A field of a CSV file, changed so that no spreadsheet runs it as a formula.
std::string csv_field(std::string text);
/// CSV with a header line.
std::string usage_csv(const std::vector<UsageRow>& rows,
                      const std::function<std::string(const std::string&)>& key_name,
                      const std::function<std::string(const std::string&)>& team_name);

}  // namespace snapllm
