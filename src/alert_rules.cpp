#include "snapllm/alert_rules.h"

#include "snapllm/remote_address.h"
#include "snapllm/server_security.h"

extern "C" {
#include "sha256.h"
}

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <iterator>
#include <stdexcept>

namespace snapllm::alerts {
namespace {

using json = nlohmann::json;

constexpr const char* kSecretPrefix = "whsec_";
constexpr const char* kFormats[] = {"json", "slack", "discord", "microsoft_teams"};

std::string dump(const json& value) { return value.dump(-1, ' ', false, json::error_handler_t::replace); }

std::string sha256(std::string_view data) {
    unsigned char digest[SHA256_DIGEST_SIZE]{};
    sha256_hash(digest, reinterpret_cast<const unsigned char*>(data.data()), data.size());
    return std::string(reinterpret_cast<const char*>(digest), sizeof(digest));
}

/// Names come from other people and programs. They must not add lines to a message.
std::string clean(const std::string& name) {
    std::string text;
    for (const char c : name) {
        const auto byte = static_cast<unsigned char>(c);
        if (text.size() >= 200 && (byte & 0xc0) != 0x80) break;  // Not inside a character
        text += byte < 0x20 || byte == 0x7f ? ' ' : c;
    }
    return text;
}

std::string amount(double value, bool money) {
    char text[64];
    std::snprintf(text, sizeof(text), money ? "$%.2f" : "%.0f", value);
    std::string digits = text;
    if (!money) {
        for (int at = static_cast<int>(digits.size()) - 3; at > 0; at -= 3) digits.insert(static_cast<size_t>(at), ",");
    }
    return digits;
}

Alert make(std::string type, std::string topic, int64_t time, std::string message, json data) {
    return {"alert_" + security::generate_api_key().substr(0, 24), std::move(type), std::move(topic), time,
            std::move(message), std::move(data)};
}

enum class Stage { Warning, Refused, Reached };

Alert limit_alert(const Level& level, Stage stage, int64_t time) {
    const std::string who = level.scope == "team" ? "The team '" : level.scope == "person" ? "The account '"
                          : level.scope == "provider" ? "The cloud provider '" : "The API key '";
    const std::string what = level.money ? "cloud budget" : "tokens";
    const int percent = static_cast<int>(std::floor(std::min(level.used / level.limit * 100.0, 1e9)));
    std::string message = who + clean(level.name) + "' used " + std::to_string(percent) + "% of its " + what + " for " +
                          (level.month ? "this month" : "today") + ": " + amount(level.used, level.money) + " of " +
                          amount(level.limit, level.money) + (level.money ? "." : " tokens.");
    if (stage == Stage::Reached) message += " Further requests are refused.";
    if (stage == Stage::Refused) message += " A chat did not fit into the rest and was refused.";
    return make(stage == Stage::Reached ? "limit.reached" : stage == Stage::Refused ? "limit.refused" : "limit.warning", "limits", time, std::move(message),
                {{"scope", level.scope}, {"id", level.id}, {"name", level.name},
                 {"unit", level.money ? "usd" : "tokens"}, {"period", level.month ? "month" : "day"},
                 {"period_start", level.since}, {"used", level.used}, {"limit", level.limit}, {"percent", percent}});
}

std::string escaped(const std::string& text, const std::string& format) {
    std::string result;
    for (const char c : text) {
        if (format == "slack") {  // Otherwise a name could mention a whole channel, or hide a link
            result += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : std::string(1, c);
        } else if (format == "discord") {
            if (std::string_view("\\*_~`|<>[]()#").find(c) != std::string_view::npos) result += '\\';
            result += c;
        } else {  // Adaptive cards know links, but have no way to escape them
            result += c == '[' ? '(' : c == ']' ? ')' : c;
        }
    }
    return result;
}

std::string context_of(const Webhook& webhook, const char* field) { return "webhook-" + std::string(field) + "\n" + webhook.id; }

json common_json(const Webhook& webhook) {
    return {{"id", webhook.id}, {"name", webhook.name}, {"enabled", webhook.enabled},
            {"format", webhook.format}, {"topics", webhook.topics}};
}

std::string file_of(const Settings& settings, json webhooks) {
    return json{{"version", kVersion}, {"warn_at_percent", settings.warn_at_percent}, {"webhooks", std::move(webhooks)}}
               .dump(2, ' ', false, json::error_handler_t::replace) + "\n";
}

}  // namespace

// ============================================================================
// When to alert
// ============================================================================

std::vector<Alert> Watch::look_at_limits(const std::vector<Level>& levels, int warn_at_percent, int64_t time,
                                         std::set<std::string>& lasting) const {
    std::vector<Alert> alerts;
    for (const auto& level : levels) {
        if (!(level.limit > 0.0)) continue;
        const bool reached = level.used >= level.limit;
        if (!reached && level.used * 100.0 < level.limit * warn_at_percent) continue;
        const std::string key = "|" + level.scope + "|" + level.id + "|" + (level.money ? "usd" : "tokens") + "|" +
                                (level.month ? "month" : "day") + "|" + level.since;
        // Each stage includes those before it, so that they are not reported after it
        std::vector<std::string> stages = {"warning" + key};
        // A budget is rarely used to the last cent, because longer chats do not fit any more
        if (reached || level.refused) stages.push_back("refused" + key);
        if (reached) stages.push_back("reached" + key);
        const bool known = lasting_.count(stages.back()) != 0;
        lasting.insert(stages.begin(), stages.end());
        if (!known) alerts.push_back(limit_alert(level, reached ? Stage::Reached : level.refused ? Stage::Refused : Stage::Warning, time));
    }
    if (alerts.size() <= kMaxLimitAlerts) return alerts;
    // For example after a new percentage. What concerns many people comes first, then what is already refused
    std::stable_sort(alerts.begin(), alerts.end(), [](const Alert& a, const Alert& b) {
        const auto rank = [](const Alert& alert) {
            const auto scope = alert.data.at("scope").get<std::string>();
            return (scope == "provider" ? 0 : scope == "team" ? 1 : 2) * 2 + (alert.type == "limit.reached" ? 0 : 1);
        };
        return rank(a) < rank(b);
    });
    const size_t more = alerts.size() - kMaxLimitAlerts;
    alerts.erase(alerts.begin() + static_cast<std::ptrdiff_t>(kMaxLimitAlerts), alerts.end());
    alerts.push_back(make("limit.more", "limits", time, std::to_string(more) + " more limits are nearly used or reached. "
                          "See API Keys, Teams and Usage.", {{"count", more}}));
    return alerts;
}

std::vector<Alert> Watch::look(const Situation& now, int warn_at_percent, Moment moment) {
    const int64_t time = moment.wall;
    std::set<std::string> lasting;  // What is not here again is over, also when a new month begins
    std::vector<Alert> alerts = look_at_limits(now.levels, warn_at_percent, time, lasting);
    look_at_keys(now.keys, time, lasting, alerts);

    std::map<std::string, int64_t> offline;
    for (const auto& server : now.servers) {
        const std::string key = "offline|" + server.name;
        const bool reported = lasting_.count(key) != 0;
        const json data = {{"server", server.name}};
        const std::string name = "The connected server '" + clean(server.name) + "'";
        if (!server.online) {
            if (reported) lasting.insert(key);
        } else if (*server.online) {
            if (reported) alerts.push_back(make("server.online", "servers", time, name + " answers again.", data));
        } else {
            const auto known = offline_since_.find(server.name);
            const int64_t since = known == offline_since_.end() ? moment.steady : known->second;
            offline[server.name] = since;
            if (reported || moment.steady - since >= kSecondsOffline) lasting.insert(key);
            if (!reported && moment.steady - since >= kSecondsOffline) {
                alerts.push_back(make("server.offline", "servers", time, name + " does not answer.", data));
            }
        }
    }
    offline_since_ = std::move(offline);

    if (now.certificate_ends) {
        const int64_t left = *now.certificate_ends - time;
        const std::string mark = "|" + std::to_string(*now.certificate_ends);
        std::vector<std::string> stages;  // Each includes those before it
        // Some only last for days, and are renewed when a third is left
        const int64_t soon = (std::min)(14 * kDay, now.certificate_lasts / 4);
        const int64_t very_soon = (std::min)(2 * kDay, now.certificate_lasts / 20);
        if (left <= soon) stages.push_back("certificate14" + mark);
        if (left <= very_soon) stages.push_back("certificate2" + mark);
        if (left <= 0) stages.push_back("certificate0" + mark);
        if (!stages.empty() && lasting_.count(stages.back()) == 0) {
            const int64_t days = (left + kDay - 1) / kDay;
            alerts.push_back(make(left <= 0 ? "certificate.expired" : "certificate.expiring", "servers", time,
                                  left <= 0 ? "The certificate of SnapLLM has expired. Browsers and programs refuse to connect."
                                            : "The certificate of SnapLLM expires in less than " + (days == 1 ? "a day" : std::to_string(days) + " days") +
                                                  ". Replace its files; no restart is needed.",
                                  {{"expires_at", *now.certificate_ends}}));
        }
        lasting.insert(stages.begin(), stages.end());
    }
    if (now.audit_forwarded) {
        const std::string key = "audit";
        const bool reported = lasting_.count(key) != 0;
        if (reported && now.audit_failing == 0) {
            alerts.push_back(make("audit.forwarded", "security", time, "The audit log is sent again.", json::object()));
        } else if (!reported && now.audit_failing >= kSecondsNotForwarded) {
            alerts.push_back(make("audit.not_forwarded", "security", time,
                                  "The audit log could not be sent for " + std::to_string(kSecondsNotForwarded / 60) + " minutes. See Audit Log.",
                                  json::object()));
            lasting.insert(key);
        } else if (reported) {
            lasting.insert(key);
        }
    }
    lasting_ = std::move(lasting);

    while (!failed_.empty() && moment.steady - failed_.front().first > kErrorWindow) failed_.pop_front();
    const uint64_t before = failed_.empty() ? now.failed_requests : failed_.front().second;
    failed_.emplace_back(moment.steady, now.failed_requests);
    const uint64_t more = now.failed_requests > before ? now.failed_requests - before : 0;
    if (more >= kManyErrors && (!errors_reported_ || moment.steady - *errors_reported_ >= kErrorPause)) {
        errors_reported_ = moment.steady;
        alerts.push_back(make("requests.failing", "errors", time,
                              std::to_string(more) + " requests to models failed in the last 10 minutes.",
                              {{"failed_requests", more}, {"seconds", kErrorWindow}}));
    }
    return alerts;
}

/// Warns a week and a day before a key ends, and tells when it has. Whoever makes a key for
/// a few hours knows that it ends soon, so keys with a short life are left out.
void Watch::look_at_keys(const std::vector<KeyEnd>& keys, int64_t time, std::set<std::string>& lasting,
                         std::vector<Alert>& alerts) const {
    std::vector<Alert> found;
    for (const auto& key : keys) {
        const int64_t life = key.expires_at - key.since;
        const int64_t left = key.expires_at - time;
        const std::string mark = "|" + key.id + "|" + std::to_string(key.expires_at);
        std::vector<std::string> stages;  // Each includes those before it
        if (left <= 7 * kDay && life > 14 * kDay) stages.push_back("expires7" + mark);
        if (left <= kDay && life > 2 * kDay) stages.push_back("expires1" + mark);
        if (left <= 0 && life > 2 * kDay) stages.push_back("expired" + mark);
        if (stages.empty()) continue;
        const bool known = lasting_.count(stages.back()) != 0;
        lasting.insert(stages.begin(), stages.end());
        if (known) continue;
        const int64_t days = (left + kDay - 1) / kDay;
        const std::string name = "The API key '" + clean(key.name) + "' ";
        found.push_back(make(left <= 0 ? "key.expired" : "key.expiring", "limits", time,
                             left <= 0 ? name + "has expired. Programs that use it are refused."
                                       : name + "expires in less than " + (days == 1 ? "a day" : std::to_string(days) + " days") + ". Give it more time, or renew it with a new end.",
                             {{"id", key.id}, {"name", key.name}, {"expires_at", key.expires_at}}));
    }
    if (found.size() > kMaxLimitAlerts) {
        const size_t more = found.size() - kMaxLimitAlerts;
        found.erase(found.begin() + static_cast<std::ptrdiff_t>(kMaxLimitAlerts), found.end());
        found.push_back(make("key.more", "limits", time, std::to_string(more) + " more API keys have expired or will soon. See API Keys.",
                             {{"count", more}}));
    }
    alerts.insert(alerts.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
}

std::optional<Alert> Watch::wrong_keys(const std::string& address, Moment time) {
    if (wrong_keys_reported_ && time.steady - *wrong_keys_reported_ < kWrongKeysPause) return std::nullopt;
    wrong_keys_reported_ = time.steady;
    return make("access.many_wrong_keys", "security", time.wall,
                "The address " + clean(address) + " sent many wrong API keys. See the audit log for others.",
                {{"address", address}});
}

Alert Watch::wrong_place(const std::string& id, const std::string& name, const std::string& address, int64_t time) {
    return make("access.key_from_wrong_address", "security", time,
                "The API key '" + clean(name) + "' was refused, because it may not be used from the address " + clean(address) +
                    ". If you do not know this address, renew the key and stop the old one.",
                {{"id", id}, {"name", name}, {"address", address}});
}

Alert test_alert(int64_t time) {
    return make("test", "test", time, "This is a test. Alerts of SnapLLM arrive here.", json::object());
}

void limit_security(std::deque<Alert>& alerts, bool oldest_first) {
    const auto is_one = [](const Alert& alert) { return alert.topic == "security"; };
    while (static_cast<size_t>(std::count_if(alerts.begin(), alerts.end(), is_one)) > kMaxSecurityAlerts) {
        if (oldest_first) alerts.erase(std::find_if(alerts.begin(), alerts.end(), is_one));
        else alerts.erase(std::next(std::find_if(alerts.rbegin(), alerts.rend(), is_one)).base());
    }
}

// ============================================================================
// Where alerts go
// ============================================================================

bool Webhook::wants(const std::string& topic) const {
    return enabled && std::find(topics.begin(), topics.end(), topic) != topics.end();
}

std::optional<Address> split_address(const std::string& url, std::string& error, size_t longest) {
    error = "The address must look like https://hooks.example.com/services/...";
    const size_t scheme = url.find("://");
    if (url.size() > (longest > 0 ? longest : kMaxAddressBytes) || scheme == std::string::npos ||
        std::any_of(url.begin(), url.end(), [](unsigned char c) { return c <= 0x20 || c >= 0x7f || c == '#' || c == '\\'; })) {
        return std::nullopt;
    }
    const size_t path = std::min(url.find_first_of("/?", scheme + 3), url.size());
    std::string problem;
    const auto server = parse_server_url(url.substr(0, path), problem);
    if (!server) return std::nullopt;
    error.clear();
    std::string rest = url.substr(path);
    if (rest.empty() || rest.front() != '/') rest.insert(0, "/");
    return Address{server->origin(), std::move(rest)};
}

std::string shown_address(const std::string& url) {
    std::string ignored;
    const auto address = split_address(url, ignored);
    return address ? address->origin : "";
}

std::string check(const Webhook& webhook) {
    if (webhook.name.empty() || webhook.name.size() > 100 ||
        std::any_of(webhook.name.begin(), webhook.name.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; })) {
        return "'name' must have 1 to 100 characters";
    }
    if (std::find(std::begin(kFormats), std::end(kFormats), webhook.format) == std::end(kFormats)) {
        return "'format' must be json, slack, discord or microsoft_teams";
    }
    if (webhook.topics.empty()) return "Choose at least one of 'topics'";
    for (const auto& topic : webhook.topics) {
        if (std::find(std::begin(kTopics), std::end(kTopics), topic) == std::end(kTopics) ||
            std::count(webhook.topics.begin(), webhook.topics.end(), topic) != 1) {
            return "'topics' can have limits, servers, errors and security, each once";
        }
    }
    if (webhook.url.empty() && !webhook.unreadable_url.empty()) return {};
    std::string error;
    split_address(webhook.url, error);
    return error;
}

std::string new_signing_secret() { return kSecretPrefix + encryption::to_base64(encryption::random_bytes(32)); }

std::string hmac_sha256(std::string key, std::string_view text) {
    constexpr size_t kBlock = 64;
    if (key.size() > kBlock) key = sha256(key);
    key.resize(kBlock, '\0');
    std::string inner = key;
    std::string outer = key;
    for (char& c : inner) c = static_cast<char>(c ^ 0x36);
    for (char& c : outer) c = static_cast<char>(c ^ 0x5c);
    return sha256(outer + sha256(inner.append(text)));
}

std::string signature(const std::string& secret, const std::string& id, int64_t time, const std::string& body) {
    const size_t prefix = secret.rfind(kSecretPrefix, 0) == 0 ? std::string_view(kSecretPrefix).size() : 0;
    const auto key = encryption::from_base64(std::string_view(secret).substr(prefix));
    if (!key || key->empty()) return {};
    return "v1," + encryption::to_base64(hmac_sha256(*key, id + "." + std::to_string(time) + "." + body));
}

std::string iso_time(int64_t time) {
    const auto seconds = static_cast<std::time_t>(time);
    std::tm parts{};
#ifdef _WIN32
    gmtime_s(&parts, &seconds);
#else
    gmtime_r(&seconds, &parts);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
    return text;
}

std::string body_of(const Webhook& webhook, const Alert& alert) {
    if (webhook.format == "json") {
        json data = alert.data;
        data["message"] = alert.message;
        return dump({{"type", alert.type}, {"timestamp", iso_time(alert.time)}, {"data", std::move(data)}});
    }
    const std::string text = "SnapLLM: " + escaped(alert.message, webhook.format);
    if (webhook.format == "slack") return dump({{"text", text}});
    if (webhook.format == "discord") return dump({{"content", text}, {"allowed_mentions", {{"parse", json::array()}}}});
    const json block = {{"type", "TextBlock"}, {"text", text}, {"wrap", true}};
    const json card = {{"type", "AdaptiveCard"}, {"$schema", "http://adaptivecards.io/schemas/adaptive-card.json"},
                       {"version", "1.4"}, {"body", json::array({block})}};
    const json attachment = {{"contentType", "application/vnd.microsoft.card.adaptive"}, {"content", card}};
    return dump({{"type", "message"}, {"attachments", json::array({attachment})}});
}

// ============================================================================
// Files
// ============================================================================

Settings read(const std::string& text, encryption::SecretBox& secrets) {
    const json file = json::parse(text, nullptr, false);
    try {
        if (!file.is_object() || file.at("version").get<int>() != kVersion) throw std::runtime_error("");
        Settings settings;
        settings.warn_at_percent = file.at("warn_at_percent").get<int>();
        if (settings.warn_at_percent < 1 || settings.warn_at_percent > 100) throw std::runtime_error("");
        std::set<std::string> ids;
        for (const auto& item : file.at("webhooks")) {
            Webhook webhook;
            webhook.id = item.at("id").get<std::string>();
            webhook.name = item.at("name").get<std::string>();
            webhook.enabled = item.at("enabled").get<bool>();
            webhook.format = item.at("format").get<std::string>();
            webhook.topics = item.at("topics").get<std::vector<std::string>>();
            const auto load = [&](const char* field, std::string& value, std::string& unreadable) {
                if (item.contains(field)) {
                    value = item[field].get<std::string>();
                    return;
                }
                const std::string sealed = item.value("encrypted_" + std::string(field), "");
                if (sealed.empty()) return;
                if (auto plain = secrets.open(sealed, context_of(webhook, field))) value = std::move(*plain);
                else unreadable = sealed;
            };
            load("url", webhook.url, webhook.unreadable_url);
            load("secret", webhook.secret, webhook.unreadable_secret);
            if (webhook.id.empty() || !ids.insert(webhook.id).second || !check(webhook).empty()) throw std::runtime_error("");
            settings.webhooks.push_back(std::move(webhook));
        }
        if (settings.webhooks.size() > kMaxWebhooks) throw std::runtime_error("");
        return settings;
    } catch (const std::exception&) {
        throw std::runtime_error("The file is not valid");  // The reason could quote a secret
    }
}

std::optional<std::string> write(const Settings& settings, encryption::SecretBox& secrets, std::string& error) {
    json webhooks = json::array();
    for (const auto& webhook : settings.webhooks) {
        json item = common_json(webhook);
        const auto store = [&](const char* field, const std::string& value, const std::string& unreadable) {
            const std::string name = "encrypted_" + std::string(field);
            if (value.empty()) {
                if (!unreadable.empty()) item[name] = unreadable;  // Its key may come back
                return true;
            }
            const auto sealed = secrets.seal(value, context_of(webhook, field), error);
            if (sealed) item[name] = *sealed;
            return sealed.has_value();
        };
        if (!store("url", webhook.url, webhook.unreadable_url) ||
            !store("secret", webhook.secret, webhook.unreadable_secret)) return std::nullopt;
        webhooks.push_back(std::move(item));
    }
    return file_of(settings, std::move(webhooks));
}

std::string write_plain(const Settings& settings) {
    json webhooks = json::array();
    for (const auto& webhook : settings.webhooks) {
        webhooks.push_back(common_json(webhook));
        webhooks.back()["url"] = webhook.url;
        if (!webhook.secret.empty()) webhooks.back()["secret"] = webhook.secret;
    }
    return file_of(settings, std::move(webhooks));
}

json to_json(const Alert& alert) {
    return {{"id", alert.id}, {"type", alert.type}, {"topic", alert.topic}, {"time", alert.time},
            {"message", alert.message}, {"data", alert.data}};
}

Alert alert_from(const json& value) {
    return {value.at("id").get<std::string>(), value.at("type").get<std::string>(), value.at("topic").get<std::string>(),
            value.at("time").get<int64_t>(), value.at("message").get<std::string>(), value.at("data")};
}

}  // namespace snapllm::alerts
