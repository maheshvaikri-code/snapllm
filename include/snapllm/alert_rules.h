/**
 * @file alert_rules.h
 * @brief What is worth an alert, and what is sent to a webhook
 *
 * Nothing here uses the network. Alerts have names and amounts, never prompts, replies or keys.
 */

#pragma once

#include "snapllm/encryption.h"

#include "nlohmann/json.hpp"

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace snapllm::alerts {

constexpr size_t kMaxWebhooks = 10;
constexpr size_t kMaxRecent = 50;
constexpr size_t kMaxAddressBytes = 2000;
constexpr int64_t kSecondsOffline = 60;         ///< Shorter breaks are not reported
constexpr int64_t kErrorWindow = 600;
constexpr uint64_t kManyErrors = 10;            ///< Failed requests in this window
constexpr int64_t kErrorPause = 3600;           ///< Until the next alert about them
constexpr int64_t kWrongKeysPause = 600;
constexpr int64_t kSecondsNotForwarded = 300;   ///< Entries of the audit log
constexpr int64_t kDay = 86400;
constexpr size_t kMaxLimitAlerts = 20;          ///< At once. One more tells how many there are
constexpr size_t kMaxSecurityAlerts = 5;        ///< Kept, since anybody can cause them

/// The clock on the wall can be changed, so pauses are measured with the other one.
struct Moment {
    int64_t wall = 0;                           ///< Unix time
    int64_t steady = 0;                         ///< Seconds
};

/// What a webhook can be about.
inline constexpr std::string_view kTopics[] = {"limits", "servers", "errors", "security"};

struct Alert {
    std::string id;
    std::string type;                           ///< For example "limit.warning"
    std::string topic;                          ///< One of kTopics, or "test"
    int64_t time = 0;                           ///< Unix time
    std::string message;                        ///< One sentence in English
    nlohmann::json data = nlohmann::json::object();
};

// ----------------------------------------------------------------------------
// When to alert
// ----------------------------------------------------------------------------

/// How much of a limit is used.
struct Level {
    std::string scope;                          ///< "api_key", "team", "person" or "provider"
    std::string id;
    std::string name;
    bool money = false;                         ///< US dollars, otherwise tokens
    std::string since;                          ///< First day of the period
    bool month = true;                          ///< Otherwise a day
    double used = 0.0;
    double limit = 0.0;
    bool refused = false;                       ///< A chat did not fit into the rest of the budget
};

/// An API key that will not work any more at some time.
struct KeyEnd {
    std::string id;
    std::string name;
    int64_t since = 0;                          ///< When this end was chosen
    int64_t expires_at = 0;
};

struct ServerState {
    std::string name;
    std::optional<bool> online;                 ///< Nothing until it was asked for the first time
};

struct Situation {
    std::vector<Level> levels;
    std::vector<ServerState> servers;           ///< Without those that are switched off
    uint64_t failed_requests = 0;               ///< Since the start
    std::vector<KeyEnd> keys{};                 ///< Those that expire
    /// Seconds since the audit log could not be sent, or 0 if it can.
    std::optional<int64_t> audit_failing{};     ///< Nothing until it was tried
    bool audit_forwarded = false;               ///< Whether it is sent at all
    std::optional<int64_t> certificate_ends{};  ///< Unix time, if the server has one
    int64_t certificate_lasts = 0;              ///< Seconds from its beginning to its end
};

/// Compares the situation with the one before, so that each problem is reported once.
class Watch {
public:
    std::vector<Alert> look(const Situation& now, int warn_at_percent, Moment time);
    /// An address sent many wrong API keys. Returns nothing if there was an alert a moment ago.
    std::optional<Alert> wrong_keys(const std::string& address, Moment time);
    /// A key was used from an address where it is not allowed, so somebody else may have it.
    static Alert wrong_place(const std::string& id, const std::string& name, const std::string& address, int64_t time);

    /// What was reported and still lasts. Stored, so that a restart does not report it again.
    const std::set<std::string>& lasting() const { return lasting_; }
    void set_lasting(std::set<std::string> lasting) { lasting_ = std::move(lasting); }

private:
    std::vector<Alert> look_at_limits(const std::vector<Level>& levels, int warn_at_percent, int64_t time,
                                      std::set<std::string>& lasting) const;
    void look_at_keys(const std::vector<KeyEnd>& keys, int64_t time, std::set<std::string>& lasting,
                      std::vector<Alert>& alerts) const;

    std::set<std::string> lasting_;
    std::map<std::string, int64_t> offline_since_;
    std::deque<std::pair<int64_t, uint64_t>> failed_;
    std::optional<int64_t> errors_reported_;
    std::optional<int64_t> wrong_keys_reported_;
};

Alert test_alert(int64_t time);
/// Drops the oldest alerts about security if there are too many, so that they do not push out others.
/// `oldest_first` is the order of the list.
void limit_security(std::deque<Alert>& alerts, bool oldest_first);

// ----------------------------------------------------------------------------
// Where alerts go
// ----------------------------------------------------------------------------

struct Webhook {
    std::string id;
    std::string name;
    bool enabled = true;
    std::string format = "json";                ///< "json", "slack", "discord" or "microsoft_teams"
    std::vector<std::string> topics;
    std::string url;                            ///< Often contains a secret, so it is not shown
    std::string secret;                         ///< Signs messages of the format "json"
    std::string unreadable_url;                 ///< The stored ones, if they could not be decrypted
    std::string unreadable_secret;

    bool wants(const std::string& topic) const;
};

/// An address that is not changed, unlike with parse_server_url.
struct Address {
    std::string origin;                         ///< "https://hooks.example.com:443"
    std::string path;                           ///< With what follows a "?"
};
std::optional<Address> split_address(const std::string& url, std::string& error, size_t longest = 0);
/// Scheme and host, to recognise the address.
std::string shown_address(const std::string& url);

/// Explains what is wrong with a webhook, or returns an empty text.
std::string check(const Webhook& webhook);

std::string new_signing_secret();
/// As in the Standard Webhooks specification: "v1,<base64 of HMAC-SHA256>".
std::string signature(const std::string& secret, const std::string& id, int64_t time, const std::string& body);
std::string hmac_sha256(std::string key, std::string_view text);
/// What to send, in the format of the webhook.
std::string body_of(const Webhook& webhook, const Alert& alert);
std::string iso_time(int64_t time);

// ----------------------------------------------------------------------------
// Files
// ----------------------------------------------------------------------------

struct Settings {
    int warn_at_percent = 80;
    std::vector<Webhook> webhooks;
};
constexpr int kVersion = 1;                     ///< Of the file, see saved_file.h

/// Throws if the text is not valid. The error does not quote it.
Settings read(const std::string& text, encryption::SecretBox& secrets);
/// Addresses and signing secrets are encrypted for this computer.
std::optional<std::string> write(const Settings& settings, encryption::SecretBox& secrets, std::string& error);
/// With readable secrets. Only for the inside of an encrypted backup.
std::string write_plain(const Settings& settings);

nlohmann::json to_json(const Alert& alert);
/// Throws if it is not valid.
Alert alert_from(const nlohmann::json& json);

}  // namespace snapllm::alerts
