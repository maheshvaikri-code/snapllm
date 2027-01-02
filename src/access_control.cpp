#include "snapllm/access_control.h"
#include "snapllm/client_address.h"
#include "snapllm/log_line.h"

#include "limits_json.h"

#include "snapllm/saved_file.h"
#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

extern "C" {
#include "sha256.h"
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>

namespace snapllm {
namespace {

using json = nlohmann::json;

constexpr int kFileVersion = 1;
/// For keys with other roles than "user". Earlier programs would let viewers use models.
constexpr int kKeysWithRoles = 2;
/// For keys with teams. Earlier programs would ignore the limits of the team.
constexpr int kKeysWithTeams = 3;
/// For keys that expire or are tied to networks. Earlier programs would accept them always.
constexpr int kKeysWithAccess = 4;
/// For keys of people. Earlier programs would not ask whether the person is blocked.
constexpr int kKeysOfPeople = 5;
/// For usage of teams. Earlier programs would write the file without the teams, which refills budgets.
constexpr int kUsageWithTeams = 2;
/// How many deleted teams keep their name for past usage.
constexpr size_t kDeletedTeams = 1000;
constexpr size_t kMaxNameBytes = 100;
constexpr size_t kHintLength = 4;
constexpr auto kWriteDelay = std::chrono::seconds(3);

std::string read_text(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

std::string hash_of(std::string_view secret) {
    unsigned char digest[SHA256_DIGEST_SIZE]{};
    sha256_hash(digest, reinterpret_cast<const unsigned char*>(secret.data()), secret.size());
    static constexpr char kHex[] = "0123456789abcdef";
    std::string text;
    for (const unsigned char byte : digest) {
        text += kHex[byte >> 4];
        text += kHex[byte & 15];
    }
    return text;
}

std::tm local_time(std::time_t time) {
    std::tm parts{};
#ifdef _WIN32
    localtime_s(&parts, &time);
#else
    localtime_r(&time, &parts);
#endif
    return parts;
}

std::string format_date(const std::tm& parts) {
    char text[16];
    std::strftime(text, sizeof(text), "%Y-%m-%d", &parts);
    return text;
}

/// Midnight `days` days from now, or on the first of a later month.
std::time_t local_midnight(std::time_t now, int days, int months = 0) {
    std::tm parts = local_time(now);
    parts.tm_hour = parts.tm_min = parts.tm_sec = 0;
    parts.tm_isdst = -1;
    if (months != 0) {
        parts.tm_mon += months;
        parts.tm_mday = 1;
    } else {
        parts.tm_mday += days;
    }
    return std::mktime(&parts);
}

void add_shared_limits(json& item, const ApiKeyLimits& limits) {
    item["allowed_models"] = limits.allowed_models;
    item["requests_per_minute"] = limits.requests_per_minute;
    item["tokens_per_day"] = limits.tokens_per_day;
    item["tokens_per_month"] = limits.tokens_per_month;
    item["allow_cloud"] = limits.allow_cloud;
    item["cost_per_month"] = limits.cost_per_month;
    item["tool_servers"] = limits.tool_servers;
}

json to_json(const ApiKey& key) {
    json item = {
        {"id", key.id}, {"name", key.name}, {"hint", key.hint}, {"hash", key.hash},
        {"created_at", key.created_at}, {"enabled", key.enabled}, {"deleted", key.deleted},
        {"role", role_name(key.limits.role)}
    };
    add_shared_limits(item, key.limits);
    if (!key.limits.team.empty()) item["team"] = key.limits.team;
    if (!key.owner.empty()) item["owner"] = key.owner;
    if (key.access.expires_at != 0) {
        item["expires_at"] = key.access.expires_at;
        item["end_chosen_at"] = key.end_chosen_at;
    }
    if (!key.access.networks.empty()) item["networks"] = key.access.networks;
    if (key.renewed_at != 0) item["renewed_at"] = key.renewed_at;
    if (!key.old_hash.empty()) {
        item["old"] = {{"hash", key.old_hash}, {"hint", key.old_hint}, {"until", key.access.old_until}};
    }
    return item;
}

json to_json(const Team& team) {
    json item = {{"id", team.id}, {"name", team.name}, {"created_at", team.created_at},
                 {"enabled", team.enabled}, {"deleted", team.deleted}};
    add_shared_limits(item, team.limits);
    return item;
}

Team team_from_json(const json& item) {
    Team team;
    team.id = item.at("id").get<std::string>();
    if (team.id.empty()) throw std::runtime_error("a team without id");
    team.name = item.at("name").get<std::string>();
    team.created_at = item.at("created_at").get<int64_t>();
    team.enabled = item.at("enabled").get<bool>();
    team.deleted = item.at("deleted").get<bool>();
    team.limits = limits_from_file(item);
    team.limits.team.clear();
    return team;
}

ApiKey key_from_json(const json& item) {
    ApiKey key;
    key.id = item.at("id").get<std::string>();
    key.name = item.at("name").get<std::string>();
    key.hint = item.at("hint").get<std::string>();
    key.hash = item.at("hash").get<std::string>();
    key.created_at = item.at("created_at").get<int64_t>();
    key.enabled = item.at("enabled").get<bool>();
    key.deleted = item.at("deleted").get<bool>();
    const auto role = parse_role(item.value("role", "user"));
    if (!role) throw std::runtime_error("unknown role");
    key.limits = limits_from_file(item);
    key.limits.role = *role;
    const auto time = [](const json& value) {
        if (!value.is_number_integer() || value.get<int64_t>() < 0) throw std::runtime_error("a wrong time");
        return value.get<int64_t>();
    };
    if (item.contains("owner")) {
        key.owner = item["owner"].get<std::string>();
        if (key.owner.empty()) throw std::runtime_error("a key without its owner");
    }
    if (item.contains("expires_at")) key.access.expires_at = time(item["expires_at"]);
    if (item.contains("end_chosen_at")) key.end_chosen_at = time(item["end_chosen_at"]);
    if (item.contains("renewed_at")) key.renewed_at = time(item["renewed_at"]);
    if (item.contains("networks")) {
        key.access.networks = item["networks"].get<std::vector<std::string>>();
        // An empty list would mean everywhere
        if (key.access.networks.empty() ||
            !std::all_of(key.access.networks.begin(), key.access.networks.end(),
                         [](const std::string& text) { return parse_network(text).has_value(); })) {
            throw std::runtime_error("a wrong network");
        }
    }
    if (item.contains("old")) {
        key.old_hash = item["old"].at("hash").get<std::string>();
        key.old_hint = item["old"].at("hint").get<std::string>();
        key.access.old_until = time(item["old"].at("until"));
    }
    return key;
}

constexpr const char* kRoleNames[] = {"rejected", "user", "viewer", "operator", "admin"};

bool starts_with(std::string_view text, std::string_view start) { return text.substr(0, start.size()) == start; }

bool ends_with(std::string_view text, std::string_view end) {
    return text.size() >= end.size() && text.substr(text.size() - end.size()) == end;
}

constexpr std::string_view kCollections = "/api/v1/collections/";

template <size_t N>
bool is_one_of(std::string_view path, const std::string_view (&paths)[N]) {
    return std::find(std::begin(paths), std::end(paths), path) != std::end(paths);
}

}  // namespace

ApiKeyLimits limits_from_file(const json& item) {
    const auto count = [&](const char* field) {
        const json& value = item.at(field);
        if (!value.is_number_unsigned()) throw std::runtime_error(std::string("a wrong limit: ") + field);
        return value.get<uint64_t>();
    };
    ApiKeyLimits limits;
    limits.allowed_models = item.at("allowed_models").get<std::vector<std::string>>();
    limits.requests_per_minute = count("requests_per_minute");
    limits.tokens_per_day = count("tokens_per_day");
    limits.tokens_per_month = count("tokens_per_month");
    limits.allow_cloud = item.value("allow_cloud", false);
    limits.cost_per_month = item.value("cost_per_month", 0.0);
    if (!std::isfinite(limits.cost_per_month) || limits.cost_per_month < 0.0) {
        throw std::runtime_error("a wrong limit: cost_per_month");
    }
    limits.tool_servers = item.value("tool_servers", std::vector<std::string>());
    if (item.contains("team") && !item["team"].is_null()) limits.team = item["team"].get<std::string>();
    return limits;
}

const char* role_name(Role role) { return kRoleNames[static_cast<size_t>(role)]; }

std::optional<Role> parse_role(std::string_view name) {
    for (const Role role : {Role::User, Role::Viewer, Role::Operator, Role::Admin}) {
        if (name == role_name(role)) return role;
    }
    return std::nullopt;
}

bool is_model_endpoint(std::string_view method, std::string_view path) {
    static constexpr std::string_view kPaths[] = {
        "/v1/chat/completions", "/v1/completions", "/v1/responses", "/v1/embeddings", "/v1/images/generations", "/v1/audio/transcriptions", "/v1/audio/speech", "/v1/messages", "/v1/rerank", "/v2/rerank", "/api/v1/generate", "/api/v1/generate/batch",
        "/api/v1/vision/generate", "/api/v1/diffusion/generate"};
    if (method != "POST") return false;
    // Adding a document and searching use an embedding model
    if (starts_with(path, kCollections)) return ends_with(path, "/documents") || ends_with(path, "/search");
    return is_one_of(path, kPaths);
}

bool role_allows(Role role, std::string_view method, std::string_view path) {
    static constexpr std::string_view kEveryone[] = {
        "/api", "/api/v1/me", "/v1/models", "/api/v1/models", "/api/v1/models/", "/api/v1/usage"};
    static constexpr std::string_view kViewers[] = {
        "/api/v1/audit", "/api/v1/audit/check", "/api/v1/config/recommendations", "/api/v1/contexts/stats", "/api/v1/metrics", "/api/v1/models/cache/stats",
        "/api/v1/routes", "/api/v1/saved-replies", "/api/v1/server/metrics", "/api/v1/servers"};
    static constexpr std::string_view kOperators[] = {
        "/api/v1/model-downloads", "/api/v1/models/load", "/api/v1/models/scan", "/api/v1/models/switch", "/api/v1/models/unload",
        "/api/v1/routes"};
    if (role == Role::Admin) return true;
    if (role == Role::Rejected) return false;
    const bool uses_models = role != Role::Viewer;
    // The server also checks whose collection it is
    if (uses_models && (path == "/api/v1/collections" || starts_with(path, kCollections))) {
        return method == "GET" || method == "HEAD" || method == "POST" || method == "DELETE";
    }
    // The server also checks whose files and batches they are
    if (uses_models && (path == "/v1/files" || starts_with(path, "/v1/files/") || path == "/v1/batches" || starts_with(path, "/v1/batches/"))) {
        return method == "GET" || method == "HEAD" || method == "POST" || method == "DELETE";
    }
    if (uses_models && ((method == "GET" && path == "/api/v1/tools") ||
                        (method == "POST" && (path == "/api/v1/tools/call" || path == "/mcp")))) return true;
    if (method == "GET" || method == "HEAD") {
        return is_one_of(path, kEveryone) || (uses_models && (starts_with(path, "/api/v1/images/") || path == "/api/v1/me/keys")) ||
               (role != Role::User && is_one_of(path, kViewers)) ||
               (role == Role::Operator && (path == "/api/v1/model-downloads" || starts_with(path, "/api/v1/model-downloads/"))) ||
               (role == Role::Operator && path == "/api/v1/config");  // Has no secrets
    }
    if (method == "POST" && path == "/api/v1/auth/logout") return true;
    // The server also checks that a person has signed in, and whose key it is
    if (uses_models && (path == "/api/v1/me/keys" || starts_with(path, "/api/v1/me/keys/"))) return method == "POST" || method == "DELETE";
    if (uses_models && is_model_endpoint(method, path)) return true;
    if (role != Role::Operator) return false;
    // Deleting a model only takes it out of memory
    if (method == "DELETE") return starts_with(path, "/api/v1/routes/") || starts_with(path, "/api/v1/models/") ||
                                       (starts_with(path, "/api/v1/model-downloads/") && path != "/api/v1/model-downloads/token");
    if (method != "POST") return false;
    static constexpr std::string_view kServer = "/api/v1/servers/";
    static constexpr std::string_view kCheck = "/check";
    return is_one_of(path, kOperators) ||
           (starts_with(path, kServer) && path.size() > kServer.size() + kCheck.size() &&
            path.substr(path.size() - kCheck.size()) == kCheck);
}

bool Caller::may_use(const std::string& model, const std::string& route) const {
    if (role == Role::Admin) return true;
    if (role == Role::Rejected || !team_problem().empty()) return false;
    const auto allows = [&](const std::vector<std::string>& allowed) {
        return allowed.empty() || std::find(allowed.begin(), allowed.end(), model) != allowed.end() ||
               (!route.empty() && std::find(allowed.begin(), allowed.end(), route) != allowed.end());
    };
    return allows(limits.allowed_models) && (!team || allows(team->limits.allowed_models));
}

bool Caller::may_use_cloud() const {
    if (role == Role::Admin) return true;
    return role != Role::Rejected && team_problem().empty() && limits.allow_cloud &&
           (!team || team->limits.allow_cloud);
}

bool Caller::may_use_tools_of(const std::string& server) const {
    if (role == Role::Admin) return true;
    if (role == Role::Rejected || role == Role::Viewer || !team_problem().empty()) return false;
    const auto allows = [&](const std::vector<std::string>& allowed) {
        return std::any_of(allowed.begin(), allowed.end(), [&](const std::string& one) { return one == "*" || one == server; });
    };
    return allows(limits.tool_servers) && (!team || allows(team->limits.tool_servers));
}

std::string Caller::team_problem() const {
    if (role == Role::Admin || limits.team.empty()) return {};
    // Without its team nobody knows the limits, so nothing is allowed
    if (!team || team->id != limits.team || team->deleted) {
        return "The team of this account does not exist any more. An admin has to choose another one";
    }
    return team->enabled ? "" : "The team '" + team->name + "' is paused";
}

// =============================================================================
// Keys
// =============================================================================

ApiKeyStore::ApiKeyStore(std::filesystem::path path, Clock clock)
    : path_(std::move(path)), clock_(clock ? std::move(clock) : [] { return std::time(nullptr); }) {
    std::error_code error;
    if (!std::filesystem::exists(path_, error) && !error) return;
    try {
        std::ifstream input(path_, std::ios::binary);
        const json content = json::parse(input);
        const int version = content.at("version").get<int>();
        if (version < kFileVersion || version > kKeysOfPeople) throw std::runtime_error("unknown version");
        for (const auto& item : content.at("keys")) keys_.push_back(key_from_json(item));
        if (version >= kKeysWithTeams || content.contains("teams")) {
            for (const auto& item : content.at("teams")) teams_.push_back(team_from_json(item));
        }
    } catch (const std::exception& e) {
        keys_.clear();
        teams_.clear();
        problem_ = saved_file::problem(path_, kKeysOfPeople);
        LogLine(std::cerr) << "[Keys] " << path_ << " could not be read, so named API keys do not work: "
                  << e.what() << ". " << problem_ << std::endl;
    }
}

bool ApiKeyStore::save(std::vector<ApiKey> keys, std::vector<Team> teams, std::string& error) {
    if (damaged()) {
        error = problem_;
        return false;
    }
    json items = json::array();
    for (const auto& key : keys) items.push_back(to_json(key));
    const bool roles = std::any_of(keys.begin(), keys.end(), [](const ApiKey& key) {
        return !key.deleted && key.limits.role != Role::User;
    });
    json content = {{"version", roles ? kKeysWithRoles : kFileVersion}, {"keys", std::move(items)}};
    // Names of deleted teams are no reason to keep earlier programs out
    if (std::any_of(teams.begin(), teams.end(), [](const Team& team) { return !team.deleted; }) ||
        std::any_of(keys.begin(), keys.end(), [](const ApiKey& key) { return !key.deleted && !key.limits.team.empty(); })) {
        content["version"] = kKeysWithTeams;
    }
    const bool with_access = std::any_of(keys.begin(), keys.end(), [](const ApiKey& key) {
        return !key.deleted && (key.access.expires_at != 0 || !key.access.networks.empty());
    });
    if (with_access) content["version"] = kKeysWithAccess;
    const bool personal = std::any_of(keys.begin(), keys.end(), [](const ApiKey& key) { return !key.deleted && !key.owner.empty(); });
    if (personal) content["version"] = kKeysOfPeople;
    if (!teams.empty() || with_access || personal) {
        content["teams"] = json::array();
        for (const auto& team : teams) content["teams"].push_back(to_json(team));
    }
    if (!security::write_private_file(path_, content.dump(2) + "\n")) {
        error = "The key file could not be written";
        return false;
    }
    keys_ = std::move(keys);
    teams_ = std::move(teams);
    return true;
}

static bool same_name(const std::string& a, const std::string& b) {
    const auto lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; };
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](unsigned char x, unsigned char y) {
        return lower(x) == lower(y);
    });
}

static bool is_name(const std::string& name) {
    return !name.empty() && name.size() <= kMaxNameBytes &&
           std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

bool ApiKeyStore::has_team(const std::string& id) const {
    return std::any_of(teams_.begin(), teams_.end(), [&](const Team& team) { return !team.deleted && team.id == id; });
}

std::string ApiKeyStore::check_name(const std::string& name, const std::string& own_id, const std::string& owner) const {
    if (!is_name(name)) return "The name must have 1 to 100 characters";
    for (const auto& key : keys_) {
        if (!key.deleted && key.id != own_id && key.owner == owner && same_name(key.name, name)) {
            return "Another key already has this name";
        }
    }
    return {};
}

std::string ApiKeyStore::check_access(ApiKeyAccess& access, int64_t before) const {
    if (access.expires_at != before && access.expires_at != 0 &&
        (access.expires_at <= now() || access.expires_at > kLatestExpiry)) {
        return "'expires_at' must be a time in the future";
    }
    if (access.networks.size() > kMaxNetworks) {
        return "A key can have up to " + std::to_string(kMaxNetworks) + " networks";
    }
    std::vector<std::string> networks;
    for (const auto& text : access.networks) {
        const auto network = parse_network(text);
        if (!network) return "'" + text.substr(0, 100) + "' is not an address such as 192.168.1.20 or 10.0.0.0/8";
        if (std::find(networks.begin(), networks.end(), network->text()) == networks.end()) networks.push_back(network->text());
    }
    access.networks = std::move(networks);
    return {};
}

std::pair<ApiKey, std::string> ApiKeyStore::create(
    const std::string& name, const ApiKeyLimits& limits, std::string& error, const ApiKeyAccess& access,
    const std::string& owner) {
    std::lock_guard<std::mutex> lock(mutex_);
    ApiKeyAccess checked{access.expires_at, access.networks, 0};
    error = check_name(name, {}, owner);
    if (error.empty()) error = check_access(checked, 0);
    if (error.empty() && !limits.team.empty() && !has_team(limits.team)) error = "There is no such team";
    const auto count = [&](const auto& counts) {
        return static_cast<size_t>(std::count_if(keys_.begin(), keys_.end(), [&](const ApiKey& key) { return !key.deleted && counts(key); }));
    };
    // Counted apart, so that people cannot take the place of the keys that admins make
    if (error.empty() && count([&](const ApiKey& key) { return key.owner.empty() == owner.empty(); }) >= (owner.empty() ? kMaxKeys : kMaxPersonal)) {
        error = "There are too many keys. Delete some first.";
    }
    if (error.empty() && !owner.empty() && count([&](const ApiKey& key) { return key.owner == owner; }) >= kMaxOfOnePerson) {
        error = "You can have up to " + std::to_string(kMaxOfOnePerson) + " keys. Delete one first.";
    }
    if (!error.empty()) return {};

    const std::string secret = std::string(kPrefix) + security::generate_api_key();
    ApiKey key;
    key.id = "key_" + security::generate_api_key().substr(0, 16);
    key.name = name;
    key.hint = secret.substr(secret.size() - kHintLength);
    key.hash = hash_of(secret);
    key.created_at = now();
    key.limits = limits;
    key.owner = owner;
    key.access = std::move(checked);
    key.end_chosen_at = key.created_at;

    auto keys = keys_;
    keys.push_back(key);
    if (!save(std::move(keys), teams_, error)) return {};
    return {key, secret};
}

bool ApiKeyStore::update(const std::string& id, const std::string& name, bool enabled,
                         const ApiKeyLimits& limits, std::string& error,
                         const std::optional<ApiKeyAccess>& access) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto keys = keys_;
    const auto key = std::find_if(keys.begin(), keys.end(), [&](const ApiKey& item) {
        return !item.deleted && item.id == id;
    });
    if (key == keys.end()) {
        error = "Key not found";
        return false;
    }
    error = check_name(name, id, key->owner);
    // A key whose team is missing can still be renamed or turned off
    if (error.empty() && !limits.team.empty() && limits.team != key->limits.team && !has_team(limits.team)) {
        error = "There is no such team";
    }
    ApiKeyAccess checked = access.value_or(key->access);
    if (error.empty()) error = check_access(checked, key->access.expires_at);
    if (!error.empty()) return false;
    checked.old_until = std::min(checked.old_until, key->access.old_until);
    // More time for the key must not revive an old secret that ended with it
    if (key->expired(now())) checked.old_until = 0;
    if (checked.expires_at != key->access.expires_at) key->end_chosen_at = now();
    key->name = name;
    key->enabled = enabled;
    key->limits = limits;
    key->access = std::move(checked);
    return save(std::move(keys), teams_, error);
}

std::pair<ApiKey, std::string> ApiKeyStore::renew(const std::string& id, int64_t keep_old_seconds,
                                                  std::optional<int64_t> expires_at, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto keys = keys_;
    const auto key = std::find_if(keys.begin(), keys.end(), [&](const ApiKey& item) {
        return !item.deleted && item.id == id;
    });
    if (key == keys.end()) {
        error = "Key not found";
        return {};
    }
    if (keep_old_seconds < 0 || keep_old_seconds > kMaxOldSeconds) {
        error = "The old key can work for up to 30 more days";
        return {};
    }
    const int64_t time = now();
    ApiKeyAccess access = key->access;
    // A secret that has expired must not work again because of a new one
    // 0 and not the present time, so that a clock that is set back does not revive it
    access.old_until = key->expired(time) || keep_old_seconds == 0 ? 0 : time + keep_old_seconds;
    if (access.expires_at != 0) access.old_until = std::min(access.old_until, access.expires_at);
    if (expires_at) access.expires_at = *expires_at;
    error = check_access(access, key->access.expires_at);
    if (error.empty() && access.expires_at != 0 && access.expires_at <= time) {
        error = "This key has expired. Choose a new 'expires_at', or null for none";
    }
    if (!error.empty()) return {};

    const std::string secret = std::string(kPrefix) + security::generate_api_key();
    key->old_hash = key->hash;
    key->old_hint = key->hint;
    key->hash = hash_of(secret);
    key->hint = secret.substr(secret.size() - kHintLength);
    key->renewed_at = time;
    if (access.expires_at != key->access.expires_at) key->end_chosen_at = time;
    key->access = std::move(access);
    const ApiKey renewed = *key;
    if (!save(std::move(keys), teams_, error)) return {};
    return {renewed, secret};
}

bool ApiKeyStore::remove(const std::string& id, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto keys = keys_;
    const auto key = std::find_if(keys.begin(), keys.end(), [&](const ApiKey& item) {
        return !item.deleted && item.id == id;
    });
    if (key == keys.end()) {
        error = "Key not found";
        return false;
    }
    if (!key->owner.empty()) {
        keys.erase(key);  // Its usage has the name of the person, so nothing needs to be kept
        return save(std::move(keys), teams_, error);
    }
    key->deleted = true;
    key->enabled = false;
    key->hash.clear();
    key->old_hash.clear();
    return save(std::move(keys), teams_, error);
}

std::optional<ApiKey> ApiKeyStore::get(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& key : keys_) {
        if (!key.deleted && key.id == id) return key;
    }
    return std::nullopt;
}

std::optional<ApiKey> ApiKeyStore::find(std::string_view secret) const {
    auto found = look_up(secret);
    if (found.state != FoundKey::State::Works) return std::nullopt;
    return std::move(found.key);
}

FoundKey ApiKeyStore::look_up(std::string_view secret) const {
    if (secret.substr(0, kPrefix.size()) != kPrefix ||
        secret.size() > security::kMaximumApiKeyBytes) {
        return {};
    }
    const std::string hash = hash_of(secret);
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& key : keys_) {
        if (!key.enabled || key.deleted) continue;
        const bool present = security::constant_time_equal(key.hash, hash);
        if (!present && (key.old_hash.empty() || !security::constant_time_equal(key.old_hash, hash))) continue;
        const int64_t time = now();
        // The old secret ended with the renewal, also if the new one has expired since
        if (!present && time >= key.access.old_until) return {FoundKey::State::Replaced, key};
        return {key.expired(time) ? FoundKey::State::Expired : FoundKey::State::Works, key};
    }
    return {};
}

std::vector<ApiKey> ApiKeyStore::list() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ApiKey> keys;
    std::copy_if(keys_.begin(), keys_.end(), std::back_inserter(keys),
                 [](const ApiKey& key) { return !key.deleted; });
    return keys;
}

std::string ApiKeyStore::name_of(const std::string& id) const {
    if (id == Caller::kAdminId) return "Admin";
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& key : keys_) {
        if (key.id == id) return key.deleted ? key.name + " (deleted)" : key.name;
    }
    return id;
}

std::string ApiKeyStore::check_team_name(const std::string& name, const std::string& own_id) const {
    if (!is_name(name)) return "The name must have 1 to 100 characters";
    for (const auto& team : teams_) {
        if (!team.deleted && team.id != own_id && same_name(team.name, name)) return "Another team already has this name";
    }
    return {};
}

std::optional<Team> ApiKeyStore::create_team(const std::string& name, bool enabled, const ApiKeyLimits& limits,
                                             std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    error = check_team_name(name, {});
    if (error.empty() && static_cast<size_t>(std::count_if(teams_.begin(), teams_.end(),
            [](const Team& team) { return !team.deleted; })) >= kMaxTeams) {
        error = "There are too many teams. Delete some first.";
    }
    if (!error.empty()) return std::nullopt;
    Team team;
    team.id = "team_" + security::generate_api_key().substr(0, 16);
    team.name = name;
    team.created_at = static_cast<int64_t>(std::time(nullptr));
    team.enabled = enabled;
    team.limits = limits;
    auto teams = teams_;
    teams.push_back(team);
    if (!save(keys_, std::move(teams), error)) return std::nullopt;
    return team;
}

bool ApiKeyStore::update_team(const std::string& id, const std::string& name, bool enabled,
                              const ApiKeyLimits& limits, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto teams = teams_;
    const auto team = std::find_if(teams.begin(), teams.end(), [&](const Team& item) {
        return !item.deleted && item.id == id;
    });
    error = team == teams.end() ? "Team not found" : check_team_name(name, id);
    if (!error.empty()) return false;
    team->name = name;
    team->enabled = enabled;
    team->limits = limits;
    return save(keys_, std::move(teams), error);
}

bool ApiKeyStore::remove_team(const std::string& id, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto teams = teams_;
    const auto team = std::find_if(teams.begin(), teams.end(), [&](const Team& item) {
        return !item.deleted && item.id == id;
    });
    if (team == teams.end()) {
        error = "Team not found";
        return false;
    }
    if (std::any_of(keys_.begin(), keys_.end(), [&](const ApiKey& key) { return !key.deleted && key.limits.team == id; })) {
        error = "This team still has API keys. Move or delete them first";
        return false;
    }
    team->deleted = true;
    team->enabled = false;
    if (static_cast<size_t>(std::count_if(teams.begin(), teams.end(), [](const Team& item) { return item.deleted; })) > kDeletedTeams) {
        teams.erase(std::find_if(teams.begin(), teams.end(), [](const Team& item) { return item.deleted; }));  // The oldest
    }
    return save(keys_, std::move(teams), error);
}

std::optional<Team> ApiKeyStore::team(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& team : teams_) {
        if (!team.deleted && team.id == id) return team;
    }
    return std::nullopt;
}

std::vector<Team> ApiKeyStore::teams() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Team> teams;
    std::copy_if(teams_.begin(), teams_.end(), std::back_inserter(teams), [](const Team& team) { return !team.deleted; });
    return teams;
}

std::string ApiKeyStore::team_name_of(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& team : teams_) {
        if (team.id == id) return team.deleted ? team.name + " (deleted)" : team.name;
    }
    return id;
}

// =============================================================================
// Usage
// =============================================================================

UsageAmount& UsageAmount::operator+=(const UsageAmount& other) {
    requests += other.requests;
    input_tokens += other.input_tokens;
    cached_tokens += other.cached_tokens;
    output_tokens += other.output_tokens;
    latency_ms += other.latency_ms;
    cost += other.cost;
    return *this;
}

UsageStore::UsageStore(std::filesystem::path path, Clock clock)
    : path_(std::move(path)),
      clock_(clock ? std::move(clock) : Clock([] { return std::time(nullptr); })) {
    load();
    writer_ = std::thread([this] { write_loop(); });
}

UsageStore::~UsageStore() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    writer_.join();
    flush();
}

UsageStore::Content UsageStore::parse(std::istream& input) {
    const json content = json::parse(input);
    const int version = content.at("version").get<int>();
    if (version < kFileVersion || version > kUsageWithTeams) throw std::runtime_error("unknown version");
    Content result;
    for (const auto& item : content.at("rows")) {
        UsageAmount amount;
        amount.requests = item.at("requests").get<uint64_t>();
        amount.input_tokens = item.at("input_tokens").get<uint64_t>();
        amount.cached_tokens = item.at("cached_tokens").get<uint64_t>();
        amount.output_tokens = item.at("output_tokens").get<uint64_t>();
        amount.latency_ms = item.at("latency_ms").get<double>();
        amount.cost = item.value("cost", 0.0);
        result.days[item.at("date").get<std::string>()]
                   [{item.at("key_id").get<std::string>(), item.at("model").get<std::string>(),
                     item.value("team", "")}] += amount;
    }
    result.last_used = content.at("last_used").get<std::unordered_map<std::string, int64_t>>();
    return result;
}

bool UsageStore::is_valid(const std::string& content) {
    try {
        std::istringstream input(content);
        parse(input);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

void UsageStore::load() {
    std::error_code error;
    if (!std::filesystem::exists(path_, error) && !error) return;
    try {
        std::ifstream input(path_, std::ios::binary);
        Content content = parse(input);
        days_ = std::move(content.days);
        last_used_ = std::move(content.last_used);
        for (const auto& [date, day] : days_) {
            for (const auto& [who, amount] : day) {
                if (!std::get<2>(who).empty()) team_days_[std::get<2>(who)][date] += amount;
            }
        }
    } catch (const std::exception& e) {
        days_.clear();
        last_used_.clear();
        const std::string text = read_text(path_);
        if (saved_file::is_newer(text, kUsageWithTeams)) {
            keep_file_ = true;
            LogLine(std::cerr) << "[Usage] " << saved_file::problem(path_, kUsageWithTeams)
                      << " Until then usage and limits are counted from zero and not saved." << std::endl;
            return;
        }
        auto aside = path_;
        aside += ".damaged-" + std::to_string(clock_());
        std::filesystem::rename(path_, aside, error);
        LogLine(std::cerr) << "[Usage] " << path_ << " could not be read and was moved to " << aside
                  << "; counting starts again: " << e.what() << std::endl;
    }
}

void UsageStore::record(const std::string& key_id, const std::string& model,
                        const UsageAmount& amount, const std::string& team) {
    {
        const std::string today = date();
        std::lock_guard<std::mutex> lock(mutex_);
        days_[today][{key_id, model, team}] += amount;
        if (!team.empty()) team_days_[team][today] += amount;
        last_used_[key_id] = static_cast<int64_t>(clock_());
        changed_ = true;
    }
    wake_.notify_all();
}

std::optional<UsageStore::Refusal> UsageStore::admit(const Caller& caller, bool is_new, size_t requests) {
    struct Quota {
        const std::string& id;
        const ApiKeyLimits& limits;
        bool team;
        const char* who;
    };
    std::vector<Quota> quotas{{caller.key_id, caller.limits, false, "This API key"}};
    if (caller.team) quotas.push_back({caller.team->id, caller.team->limits, true, "The team of this API key"});

    const std::time_t now = clock_();
    const std::string today = date();
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& quota : quotas) {
        const auto reached = [&](uint64_t limit, const std::string& from, const char* period,
                                 std::time_t until) -> std::optional<Refusal> {
            if (limit == 0) return std::nullopt;
            const auto used = quota.team ? team_total_locked(from, quota.id) : total_locked(from, quota.id);
            if (used.tokens() < limit) return std::nullopt;
            return Refusal{std::string(quota.who) + " has used its " + std::to_string(limit) + " tokens for " + period,
                           std::max<int64_t>(1, static_cast<int64_t>(until - now))};
        };
        if (auto refusal = reached(quota.limits.tokens_per_month, today.substr(0, 8) + "01", "this month",
                                   local_midnight(now, 0, 1))) {
            return refusal;
        }
        if (auto refusal = reached(quota.limits.tokens_per_day, today, "today", local_midnight(now, 1))) {
            return refusal;
        }
    }
    if (!is_new) return std::nullopt;
    for (const auto& quota : quotas) {
        if (quota.limits.requests_per_minute == 0) continue;
        auto& times = recent_[quota.id];
        while (!times.empty() && times.front() <= now - 60) times.pop_front();
        if (times.size() + requests > quota.limits.requests_per_minute) {
            return Refusal{std::string(quota.who) + " may send " + std::to_string(quota.limits.requests_per_minute) +
                               " requests per minute",
                           times.empty() ? 60 : std::max<int64_t>(1, static_cast<int64_t>(times.front() + 60 - now))};
        }
    }
    // Only now, so that a request that the team refuses does not count for the key
    for (const auto& quota : quotas) {
        if (quota.limits.requests_per_minute > 0) recent_[quota.id].insert(recent_[quota.id].end(), requests, now);
    }
    return std::nullopt;
}

std::shared_ptr<void> UsageStore::reserve(const Payer& payer, const std::string& server, double server_limit,
                                          double cost, std::string& error) {
    const std::string month = date().substr(0, 8) + "01";
    std::lock_guard<std::mutex> lock(mutex_);
    if (payer.key_limit > 0.0 &&
        total_locked(month, payer.key_id).cost + reserved_by_key_[payer.key_id] + cost > payer.key_limit) {
        refused_[{Budget::Key, payer.key_id}] = {month, payer.key_limit};
        error = "The budget of this API key for this month does not cover another chat with a cloud model";
        return nullptr;
    }
    if (payer.team_limit > 0.0 && !payer.team.empty() &&
        team_total_locked(month, payer.team).cost + reserved_by_team_[payer.team] + cost > payer.team_limit) {
        refused_[{Budget::Team, payer.team}] = {month, payer.team_limit};
        error = "The budget of the team for this month does not cover another chat with a cloud model";
        return nullptr;
    }
    if (server_limit > 0.0 && server_cost_locked(month, server) + reserved_by_server_[server] + cost > server_limit) {
        refused_[{Budget::Server, server}] = {month, server_limit};
        error = "The budget of '" + server + "' for this month does not cover this chat";
        return nullptr;
    }
    const auto release = [this, key_id = payer.key_id, team = payer.team, server, cost](void*) {
        std::lock_guard<std::mutex> release_lock(mutex_);
        const auto subtract = [cost](std::map<std::string, double>& reserved, const std::string& id) {
            const auto found = reserved.find(id);
            if (found != reserved.end()) found->second = std::max(0.0, found->second - cost);
        };
        subtract(reserved_by_key_, key_id);
        if (!team.empty()) subtract(reserved_by_team_, team);
        subtract(reserved_by_server_, server);
    };
    reserved_by_key_[payer.key_id] += cost;
    if (!payer.team.empty()) reserved_by_team_[payer.team] += cost;
    reserved_by_server_[server] += cost;
    return std::shared_ptr<void>(static_cast<void*>(this), release);
}

bool UsageStore::budget_refused(Budget kind, const std::string& id, double limit) const {
    const std::string month = date().substr(0, 8) + "01";
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = refused_.find({kind, id});
    return found != refused_.end() && found->second == std::pair(month, limit);
}

double UsageStore::server_cost(const std::string& server) const {
    const std::string month = date().substr(0, 8) + "01";
    std::lock_guard<std::mutex> lock(mutex_);
    return server_cost_locked(month, server);
}

double UsageStore::server_cost_locked(const std::string& from, const std::string& server) const {
    const std::string prefix = server + "/";
    double cost = 0.0;
    for (auto day = days_.lower_bound(from); day != days_.end(); ++day) {
        for (const auto& [who, amount] : day->second) {
            if (std::get<1>(who).compare(0, prefix.size(), prefix) == 0) cost += amount.cost;
        }
    }
    return cost;
}

std::vector<UsageRow> UsageStore::rows(const std::string& from, const std::string& to,
                                       const std::string& key_id, const std::string& team) const {
    std::vector<UsageRow> result;
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto day = days_.lower_bound(from); day != days_.end() && day->first <= to; ++day) {
        for (const auto& [who, amount] : day->second) {
            const auto& [row_key, model, row_team] = who;
            if ((key_id.empty() || key_id == row_key) && (team.empty() || team == row_team)) {
                result.push_back({day->first, row_key, model, amount, row_team});
            }
        }
    }
    return result;
}

UsageAmount UsageStore::total_locked(const std::string& from, const std::string& key_id) const {
    UsageAmount total;
    for (auto day = days_.lower_bound(from); day != days_.end(); ++day) {
        for (auto row = day->second.lower_bound({key_id, "", ""});
             row != day->second.end() && std::get<0>(row->first) == key_id; ++row) {
            total += row->second;
        }
    }
    return total;
}

UsageAmount UsageStore::team_total_locked(const std::string& from, const std::string& team) const {
    UsageAmount total;
    const auto days = team_days_.find(team);
    if (days == team_days_.end()) return total;
    for (auto day = days->second.lower_bound(from); day != days->second.end(); ++day) total += day->second;
    return total;
}

UsageAmount UsageStore::team_today(const std::string& team) const {
    const std::string from = date();
    std::lock_guard<std::mutex> lock(mutex_);
    return team_total_locked(from, team);
}

UsageAmount UsageStore::team_this_month(const std::string& team) const {
    const std::string from = date().substr(0, 8) + "01";
    std::lock_guard<std::mutex> lock(mutex_);
    return team_total_locked(from, team);
}

UsageAmount UsageStore::today(const std::string& key_id) const {
    const std::string from = date();
    std::lock_guard<std::mutex> lock(mutex_);
    return total_locked(from, key_id);
}

UsageAmount UsageStore::this_month(const std::string& key_id) const {
    const std::string from = date().substr(0, 8) + "01";
    std::lock_guard<std::mutex> lock(mutex_);
    return total_locked(from, key_id);
}

void UsageStore::mark_used(const std::string& key_id) {
    const int64_t now = static_cast<int64_t>(clock_());
    {
        std::lock_guard<std::mutex> lock(mutex_);
        int64_t& last = last_used_[key_id];
        if (now >= last && now - last < 60) return;
        last = now;
        changed_ = true;
    }
    wake_.notify_all();
}

void UsageStore::forget(const std::string& key_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (last_used_.erase(key_id) > 0) changed_ = true;
}

int64_t UsageStore::last_used(const std::string& key_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = last_used_.find(key_id);
    return found == last_used_.end() ? 0 : found->second;
}

std::string UsageStore::date(int days) const {
    return format_date(local_time(days == 0 ? clock_() : local_midnight(clock_(), days)));
}

bool UsageStore::is_date(const std::string& text) {
    int year = 0, month = 0, day = 0;
    char end = 0;
    return text.size() == 10 && text[4] == '-' && text[7] == '-' &&
           std::all_of(text.begin(), text.end(), [](char c) { return c == '-' || (c >= '0' && c <= '9'); }) &&
           std::sscanf(text.c_str(), "%4d-%2d-%2d%c", &year, &month, &day, &end) == 3 &&
           month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

bool UsageStore::flush() {
    std::lock_guard<std::mutex> file_lock(file_mutex_);  // One writer; newest last
    const std::string oldest = date(-kKeepDays);
    json content;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!changed_ || keep_file_) return true;
        days_.erase(days_.begin(), days_.lower_bound(oldest));
        for (auto& [team, days] : team_days_) days.erase(days.begin(), days.lower_bound(oldest));
        json rows = json::array();
        bool teams = false;
        for (const auto& [day, amounts] : days_) {
            for (const auto& [who, amount] : amounts) {
                rows.push_back({
                    {"date", day}, {"key_id", std::get<0>(who)}, {"model", std::get<1>(who)},
                    {"requests", amount.requests}, {"input_tokens", amount.input_tokens},
                    {"cached_tokens", amount.cached_tokens}, {"output_tokens", amount.output_tokens},
                    {"latency_ms", amount.latency_ms}
                });
                if (amount.cost > 0.0) rows.back()["cost"] = amount.cost;
                if (std::get<2>(who).empty()) continue;
                rows.back()["team"] = std::get<2>(who);
                teams = true;
            }
        }
        content = {{"version", teams ? kUsageWithTeams : kFileVersion}, {"rows", std::move(rows)}, {"last_used", last_used_}};
        changed_ = false;
    }
    if (security::write_private_file(
            path_, content.dump(-1, ' ', false, json::error_handler_t::replace) + "\n")) {
        return true;
    }
    LogLine(std::cerr) << "[Usage] " << path_ << " could not be written; trying again later" << std::endl;
    std::lock_guard<std::mutex> lock(mutex_);
    changed_ = true;
    return false;
}

void UsageStore::write_loop() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_) {
        wake_.wait(lock, [this] { return stopping_ || changed_; });
        // Collect what follows shortly, and wait before retrying a failed write
        if (wake_.wait_for(lock, kWriteDelay, [this] { return stopping_; })) return;
        lock.unlock();
        flush();
        lock.lock();
    }
}

std::string csv_field(std::string text) {
    if (!text.empty() && std::string("=+-@\t\r").find(text.front()) != std::string::npos) {
        text.insert(text.begin(), '\'');
    }
    if (text.find_first_of(",\"\r\n") == std::string::npos) return text;
    std::string quoted = "\"";
    for (const char character : text) {
        if (character == '"') quoted += '"';
        quoted += character;
    }
    return quoted + '"';
}

std::string usage_csv(const std::vector<UsageRow>& rows,
                      const std::function<std::string(const std::string&)>& key_name,
                      const std::function<std::string(const std::string&)>& team_name) {
    std::string text = "date,key,key_id,model,requests,input_tokens,cached_tokens,output_tokens,total_tokens,cost_usd,"
                       "team,team_id\r\n";
    for (const auto& row : rows) {
        text += row.date + "," + csv_field(key_name(row.key_id)) + "," + csv_field(row.key_id) + "," +
                csv_field(row.model) + "," + std::to_string(row.amount.requests) + "," +
                std::to_string(row.amount.input_tokens) + "," +
                std::to_string(row.amount.cached_tokens) + "," +
                std::to_string(row.amount.output_tokens) + "," +
                std::to_string(row.amount.tokens()) + "," + std::to_string(row.amount.cost) + "," +
                csv_field(row.team.empty() ? "" : team_name(row.team)) + "," + csv_field(row.team) + "\r\n";
    }
    return text;
}

}  // namespace snapllm
