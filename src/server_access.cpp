/**
 * @file server_access.cpp
 * @brief Endpoints for named API keys, token usage, routes and other servers
 */

#include "http_library.h"

#include "snapllm/version.h"
#include "snapllm/server.h"
#include "snapllm/backup.h"

#include "limits_json.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <mutex>
#include <string_view>
#include <unordered_map>

namespace snapllm {
namespace {
using json = nlohmann::json;

constexpr size_t kMaximumAllowedModels = 200;
constexpr size_t kMaximumModelNameBytes = 4096;
constexpr uint64_t kMaximumRequestsPerMinute = 100000;
constexpr uint64_t kMaximumTokens = 1000000000000ULL;

std::string dump(const json& payload) {
    return payload.dump(-1, ' ', false, json::error_handler_t::replace);
}

/// Reads a limit if the request has it. Null and 0 both mean "no limit".
bool read_limit(const json& body, const char* field, uint64_t maximum, uint64_t& value,
                std::string& error) {
    if (!body.contains(field)) return true;
    const json& input = body[field];
    if (input.is_null()) {
        value = 0;
        return true;
    }
    if (!input.is_number_unsigned() || input.get<uint64_t>() > maximum) {
        error = "'" + std::string(field) + "' must be a whole number from 0 to " +
                std::to_string(maximum);
        return false;
    }
    value = input.get<uint64_t>();
    return true;
}

/// Reads an amount of money if the request has it. Null means 0.
bool read_amount(const json& body, const char* field, double maximum, double& value, std::string& error) {
    if (!body.contains(field)) return true;
    const json& input = body[field];
    if (!input.is_null() && (!input.is_number() || !(input.get<double>() >= 0.0) || input.get<double>() > maximum)) {
        error = "'" + std::string(field) + "' must be an amount in US dollars";
        return false;
    }
    value = input.is_null() ? 0.0 : input.get<double>();
    return true;
}

}  // namespace

/// When and from where a key works. Fields that are left out stay as they are.
static bool read_key_access(const json& body, ApiKeyAccess& access, std::string& error) {
    // A misspelt limit would otherwise be a key without it. Fields of the reply may be sent back
    static constexpr std::string_view kKnown[] = {
        "name", "enabled", "role", "team", "allowed_models", "requests_per_minute", "tokens_per_day", "tokens_per_month",
        "allow_cloud", "cost_per_month", "tool_servers", "expires_at", "allowed_networks", "stop_old_key",
        "id", "hint", "created_at", "last_used_at", "today", "this_month", "expired", "renewed_at", "old_key", "owner", "owner_name"};
    for (const auto& item : body.items()) {
        if (std::find(std::begin(kKnown), std::end(kKnown), item.key()) != std::end(kKnown)) continue;
        error = "Unknown field '" + item.key().substr(0, 100) + "'";
        return false;
    }
    if (body.contains("expires_at")) {
        const json& end = body["expires_at"];
        const bool in_range = end.is_number_integer() && !(end.is_number_unsigned() &&
            end.get<uint64_t>() > static_cast<uint64_t>(ApiKeyStore::kLatestExpiry)) && end.get<int64_t>() > 0;
        if (!end.is_null() && !in_range) {
            error = "'expires_at' must be a Unix time in seconds, or null for no end";
            return false;
        }
        access.expires_at = end.is_null() ? 0 : end.get<int64_t>();
    }
    if (body.contains("allowed_networks")) {
        const json& networks = body["allowed_networks"];
        if (!networks.is_array() || networks.size() > ApiKeyStore::kMaxNetworks ||
            !std::all_of(networks.begin(), networks.end(), [](const json& item) { return item.is_string(); })) {
            error = "'allowed_networks' must be a list of up to " + std::to_string(ApiKeyStore::kMaxNetworks) +
                    " addresses such as 192.168.1.20 or 10.0.0.0/8";
            return false;
        }
        access.networks = networks.get<std::vector<std::string>>();
    }
    if (body.contains("stop_old_key")) {
        if (!body["stop_old_key"].is_boolean()) {
            error = "'stop_old_key' must be a boolean";
            return false;
        }
        if (body["stop_old_key"].get<bool>()) access.old_until = 0;
    }
    return true;
}

bool read_team(const json& body, std::string& team, std::string& error) {
    if (!body.contains("team")) return true;
    if (!body["team"].is_string() && !body["team"].is_null()) {
        error = "'team' must be the id of a team, or null";
        return false;
    }
    team = body["team"].is_null() ? "" : body["team"].get<std::string>();
    return true;
}

bool read_key_settings(const json& body, std::string& name, bool& enabled, ApiKeyLimits& limits,
                       std::string& error) {
    if (!body.is_object()) {
        error = "Request body must be a JSON object";
        return false;
    }
    if (body.contains("name")) {
        if (!body["name"].is_string()) {
            error = "'name' must be a string";
            return false;
        }
        name = body["name"].get<std::string>();
    }
    if (body.contains("enabled")) {
        if (!body["enabled"].is_boolean()) {
            error = "'enabled' must be a boolean";
            return false;
        }
        enabled = body["enabled"].get<bool>();
    }
    if (body.contains("allowed_models")) {
        const json& models = body["allowed_models"];
        std::vector<std::string> allowed;
        const bool valid = models.is_array() && models.size() <= kMaximumAllowedModels &&
            std::all_of(models.begin(), models.end(), [](const json& model) {
                return model.is_string() && !model.get_ref<const std::string&>().empty() &&
                       model.get_ref<const std::string&>().size() <= kMaximumModelNameBytes;
            });
        if (!valid) {
            error = "'allowed_models' must be a list of up to " +
                    std::to_string(kMaximumAllowedModels) + " model names";
            return false;
        }
        for (const auto& model : models) {
            const auto text = model.get<std::string>();
            if (std::find(allowed.begin(), allowed.end(), text) == allowed.end()) {
                allowed.push_back(text);
            }
        }
        limits.allowed_models = std::move(allowed);
    }
    if (body.contains("role")) {
        const auto role = body["role"].is_string() ? parse_role(body["role"].get<std::string>()) : std::nullopt;
        if (!role) {
            error = "'role' must be user, viewer, operator or admin";
            return false;
        }
        limits.role = *role;
    }
    if (body.contains("allow_cloud")) {
        if (!body["allow_cloud"].is_boolean()) {
            error = "'allow_cloud' must be a boolean";
            return false;
        }
        limits.allow_cloud = body["allow_cloud"].get<bool>();
    }
    if (body.contains("tool_servers")) {
        const json& servers = body["tool_servers"];
        const bool valid = servers.is_array() && servers.size() <= tool_servers_file::kMaxServers &&
            std::all_of(servers.begin(), servers.end(), [](const json& server) {
                return server.is_string() && !server.get_ref<const std::string&>().empty() && server.get_ref<const std::string&>().size() <= 64;
            });
        if (!valid) {
            error = "'tool_servers' must be a list of up to " + std::to_string(tool_servers_file::kMaxServers) + " names, or [\"*\"] for all";
            return false;
        }
        limits.tool_servers = servers.get<std::vector<std::string>>();
    }
    return read_team(body, limits.team, error) &&
           read_limit(body, "requests_per_minute", kMaximumRequestsPerMinute,
                      limits.requests_per_minute, error) &&
           read_limit(body, "tokens_per_day", kMaximumTokens, limits.tokens_per_day, error) &&
           read_limit(body, "tokens_per_month", kMaximumTokens, limits.tokens_per_month, error) &&
           read_amount(body, "cost_per_month", servers_file::kMaxBudget, limits.cost_per_month, error);
}

json limits_json(const ApiKeyLimits& limits) {
    return {{"role", role_name(limits.role)},
            {"team", limits.team.empty() ? json(nullptr) : json(limits.team)},
            {"allowed_models", limits.allowed_models},
            {"requests_per_minute", limits.requests_per_minute},
            {"tokens_per_day", limits.tokens_per_day},
            {"tokens_per_month", limits.tokens_per_month},
            {"allow_cloud", limits.allow_cloud},
            {"cost_per_month", limits.cost_per_month},
            {"tool_servers", limits.tool_servers}};
}

namespace {

json amount_json(const UsageAmount& amount) {
    return {{"requests", amount.requests},
            {"input_tokens", amount.input_tokens},
            {"cached_tokens", amount.cached_tokens},
            {"output_tokens", amount.output_tokens},
            {"total_tokens", amount.tokens()},
            {"latency_ms", amount.latency_ms},
            {"cost", amount.cost}};
}

json key_json(const ApiKey& key, const UsageStore& usage, int64_t now) {
    const int64_t last_used = usage.last_used(key.id);
    json result = {{"id", key.id},
                   {"name", key.name},
                   {"hint", key.hint},
                   {"created_at", key.created_at},
                   {"enabled", key.enabled},
                   {"last_used_at", last_used > 0 ? json(last_used) : json(nullptr)},
                   {"today", amount_json(usage.today(key.id))},
                   {"this_month", amount_json(usage.this_month(key.id))}};
    result.update(limits_json(key.limits));
    result["owner"] = key.owner.empty() ? json(nullptr) : json(key.owner);
    result["expires_at"] = key.access.expires_at != 0 ? json(key.access.expires_at) : json(nullptr);
    result["expired"] = key.expired(now);
    result["allowed_networks"] = key.access.networks;
    result["renewed_at"] = key.renewed_at != 0 ? json(key.renewed_at) : json(nullptr);
    // Until then both secrets work
    result["old_key"] = key.old_works(now) ? json{{"hint", key.old_hint}, {"works_until", key.access.old_until}} : json(nullptr);
    return result;
}

/// For its owner. Usage and limits are those of the person, and an admin can have turned it off.
json own_key_json(const ApiKey& key, const UsageStore& usage, int64_t now) {
    const json all = key_json(key, usage, now);
    json result;
    for (const char* field : {"id", "name", "hint", "created_at", "enabled", "last_used_at", "expires_at", "expired",
                              "allowed_networks", "renewed_at", "old_key"}) {
        result[field] = all[field];
    }
    return result;
}

/// The limits of a team, and what its members used together.
json team_limits_json(const Team& team, const UsageStore& usage) {
    json result = limits_json(team.limits);
    result.erase("role");
    result.erase("team");
    result["today"] = amount_json(usage.team_today(team.id));
    result["this_month"] = amount_json(usage.team_this_month(team.id));
    return result;
}

json team_json(const Team& team, const UsageStore& usage, size_t keys) {
    json result = {{"id", team.id}, {"name", team.name}, {"created_at", team.created_at},
                   {"enabled", team.enabled}, {"keys", keys}};
    result.update(team_limits_json(team, usage));
    return result;
}

/// Roles belong to keys and people, only keys have an end or addresses, and teams have no team. Ignoring that could surprise an admin.
bool read_team_settings(const json& body, Team& team, std::string& error) {
    for (const char* field : {"role", "team", "expires_at", "allowed_networks"}) {
        if (body.is_object() && body.contains(field)) {
            error = "A team has no '" + std::string(field) + "'";
            return false;
        }
    }
    return read_key_settings(body, team.name, team.enabled, team.limits, error);
}

json models_json(const std::vector<CloudModel>& models) {
    json list = json::array();
    for (const auto& model : models) {
        list.push_back({{"name", model.name}, {"input_price", model.input_price},
                        {"cached_price", model.cached_price}, {"output_price", model.output_price}});
    }
    return list;
}

/// Reads the cloud settings of a server. Without a price for cached input it costs the same.
bool read_cloud_settings(const json& body, RemoteServer& server, std::string& error) {
    if (body.contains("cloud") && !body["cloud"].is_null()) {
        if (!body["cloud"].is_boolean()) {
            error = "'cloud' must be a boolean";
            return false;
        }
        server.cloud = body["cloud"].get<bool>();
    }
    if (!server.cloud) return true;
    if (!read_amount(body, "monthly_budget", servers_file::kMaxBudget, server.monthly_budget, error)) return false;
    const json models = body.value("cloud_models", json::array());
    if (!models.is_array()) {
        error = "'cloud_models' must be a list";
        return false;
    }
    for (const auto& item : models) {
        CloudModel model;
        if (!item.is_object() || !item.contains("name") || !item["name"].is_string() ||
            !item.contains("input_price") || !item.contains("output_price")) {
            error = "Each of 'cloud_models' needs 'name', 'input_price' and 'output_price'";
            return false;
        }
        model.name = item["name"].get<std::string>();
        if (!read_amount(item, "input_price", servers_file::kMaxPrice, model.input_price, error)) return false;
        model.cached_price = model.input_price;
        if (!read_amount(item, "cached_price", servers_file::kMaxPrice, model.cached_price, error) ||
            !read_amount(item, "output_price", servers_file::kMaxPrice, model.output_price, error)) return false;
        server.cloud_models.push_back(std::move(model));
    }
    return true;
}

/// Everything except the API key.
json server_json(const RemoteServers::Entry& entry, const std::map<std::string, size_t>& chats,
                 const UsageStore& usage) {
    using State = RemoteServerStatus::State;
    const auto& [server, status] = entry;
    const char* state = !server.enabled ? "off" : status.state == State::Online ? "online"
        : status.state == State::Offline ? "offline" : "checking";
    const auto active = chats.find(server.name);
    json result = {{"name", server.name},
            {"url", server.url},
            {"enabled", server.enabled},
            {"parallel", server.parallel},
            {"active_chats", active == chats.end() ? size_t{0} : active->second},
            {"paused_seconds", status.paused_seconds},
            {"pause_reason", status.paused_seconds > 0 ? json(status.pause_reason) : json(nullptr)},
            {"has_api_key", server.has_api_key()},
            {"state", state},
            {"error", status.error.empty() ? json(nullptr) : json(status.error)},
            {"models", status.models},
            {"latency_ms", status.latency_ms},
            {"checked_at", status.checked_at > 0 ? json(status.checked_at) : json(nullptr)},
            {"cloud", server.cloud}};
    if (!server.cloud) return result;
    result["cloud_models"] = models_json(server.cloud_models);
    result["offered_models"] = models_json(status.offered);
    result["monthly_budget"] = server.monthly_budget;
    result["spent_this_month"] = usage.server_cost(server.name);
    return result;
}

}  // namespace

void SnapLLMServer::handle_keys_list(const httplib::Request& req, httplib::Response& res) {
    const ClientAddress client = client_of(req);
    json keys = json::array();
    std::unordered_map<std::string, std::string> names;
    for (const auto& person : sign_on_->people()) names.emplace(person.id, person.label());
    for (const auto& key : api_keys_->list()) {
        keys.push_back(key_json(key, *usage_, api_keys_->now()));
        if (key.owner.empty()) continue;
        const auto name = names.find(key.owner);
        keys.back()["owner_name"] = name == names.end() ? key.owner : name->second;
    }
    send_json(res, dump({
        {"status", "success"},
        {"keys", keys},
        // Without an admin key, local programs can leave out their key
        {"key_required", !current_api_key().empty()},
        // To suggest it for a key. Unknown if a proxy that is not trusted hides it
        {"your_address", client.known ? json(client.text) : json(nullptr)},
        {"server_date", usage_->date()}}));
}

void SnapLLMServer::handle_key_create(const httplib::Request& req, httplib::Response& res) {
    const json body = json::parse(req.body, nullptr, false);
    std::string name;
    std::string error;
    bool enabled = true;
    ApiKeyLimits limits;
    ApiKeyAccess access;
    if (!read_key_settings(body, name, enabled, limits, error) || !read_key_access(body, access, error)) {
        send_error(res, error);
        return;
    }
    const auto [key, secret] = api_keys_->create(name, limits, error, access);
    if (secret.empty()) {
        send_error(res, error);
        return;
    }
    res.set_header("Cache-Control", "no-store");
    send_json(res, dump({{"status", "success"},
                         {"api_key", secret},
                         {"key", key_json(key, *usage_, api_keys_->now())}}), 201);
}

void SnapLLMServer::handle_key_update(const httplib::Request& req, httplib::Response& res,
                                      const std::string& id) {
    std::lock_guard<std::mutex> lock(access_changes_);
    auto key = api_keys_->get(id);
    if (!key) {
        send_error(res, "API key not found", "not_found", 404);
        return;
    }
    const json body = json::parse(req.body, nullptr, false);
    if (!key->owner.empty() && !(body.is_object() && body.size() == 1 && body.contains("enabled"))) {
        send_error(res, "A personal key can only be turned on or off. Its limits are those of its owner");
        return;
    }
    std::string error;
    if (!read_key_settings(body, key->name, key->enabled, key->limits, error) ||
        !read_key_access(body, key->access, error) ||
        !api_keys_->update(id, key->name, key->enabled, key->limits, error, key->access)) {
        send_error(res, error);
        return;
    }
    const auto updated = api_keys_->get(id);
    send_json(res, dump({{"status", "success"},
                         {"key", key_json(updated ? *updated : *key, *usage_, api_keys_->now())}}));
}

void SnapLLMServer::handle_key_renew(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    std::lock_guard<std::mutex> lock(access_changes_);
    const auto key = api_keys_->get(id);
    if (!key) return send_error(res, "API key not found", "not_found", 404);
    // Otherwise an admin could act in the name of somebody else
    if (!key->owner.empty()) return send_error(res, "Only its owner can renew a personal key", "permission_error", 403);
    renew_key(req, res, id);
}

/// Expects that `access_changes_` is locked and the key exists.
void SnapLLMServer::renew_key(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    const json body = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
    if (!body.is_object()) return send_error(res, "Request body must be a JSON object");
    for (const auto& [field, value] : body.items()) {
        // A misspelt one could end the old key at once
        if (field != "keep_old_seconds" && field != "expires_at") return send_error(res, "Unknown field '" + field.substr(0, 100) + "'");
    }
    std::string error;
    uint64_t keep_old = 0;
    if (!read_limit(body, "keep_old_seconds", ApiKeyStore::kMaxOldSeconds, keep_old, error)) return send_error(res, error);
    json limits = body;
    limits.erase("keep_old_seconds");
    ApiKeyAccess access;
    if (!read_key_access(limits, access, error)) return send_error(res, error);
    const auto [key, secret] = api_keys_->renew(id, static_cast<int64_t>(keep_old),
        body.contains("expires_at") ? std::optional<int64_t>(access.expires_at) : std::nullopt, error);
    if (secret.empty()) return send_error(res, error);
    res.set_header("Cache-Control", "no-store");
    send_json(res, dump({{"status", "success"}, {"api_key", secret}, {"key", key.owner.empty() ? key_json(key, *usage_, api_keys_->now()) : own_key_json(key, *usage_, api_keys_->now())}}));
}

std::optional<sign_on::Person> SnapLLMServer::key_owner(const httplib::Request& req, httplib::Response& res, bool changes) {
    const Caller caller = identify(req);
    auto person = sign_on_->person(caller.key_id);
    // With a personal key, a stolen one could make others that last longer
    if (!person || !caller.personal_key.empty()) {
        send_error(res, "Personal keys are for people who have signed in to the web UI", "permission_error", 403);
        return std::nullopt;
    }
    if (changes) {
        if (const auto count = own_key_changes_.add(person->id); count.retry_after > 0) {
            res.set_header("Retry-After", std::to_string(count.retry_after));
            send_error(res, "Too many changes of your keys", "rate_limit_error", 429);
            return std::nullopt;
        }
    }
    return person;
}

void SnapLLMServer::handle_own_keys(const httplib::Request& req, httplib::Response& res) {
    const auto person = key_owner(req, res, false);
    if (!person) return;
    json keys = json::array();
    for (const auto& key : api_keys_->list()) {
        if (key.owner == person->id) keys.push_back(own_key_json(key, *usage_, api_keys_->now()));
    }
    const ClientAddress client = client_of(req);
    const int days = sign_on_->settings().personal_key_days;
    send_json(res, dump({{"status", "success"}, {"keys", keys},
                         {"days", days},
                         // Without signing in again, all of them stop then
                         {"sign_in_before", days == 0 ? json(nullptr) : json(person->last_sign_in + int64_t{86400} * days)},
                         {"your_address", client.known ? json(client.text) : json(nullptr)}}));
}

void SnapLLMServer::handle_own_key_create(const httplib::Request& req, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(access_changes_);
    const auto person = key_owner(req, res, true);
    if (!person) return;
    if (sign_on_->settings().personal_key_days == 0) return send_error(res, "Personal keys are switched off", "permission_error", 403);
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object() || !body.contains("name") || !body["name"].is_string()) return send_error(res, "'name' must be a string");
    for (const auto& item : body.items()) {
        // Its rights are those of the person
        if (item.key() != "name" && item.key() != "expires_at" && item.key() != "allowed_networks") {
            return send_error(res, "A personal key has no '" + item.key().substr(0, 100) + "'");
        }
    }
    std::string error;
    ApiKeyAccess access;
    if (!read_key_access(body, access, error)) return send_error(res, error);
    const auto [key, secret] = api_keys_->create(body["name"].get<std::string>(), {}, error, access, person->id);
    if (secret.empty()) return send_error(res, error);
    res.set_header("Cache-Control", "no-store");
    send_json(res, dump({{"status", "success"}, {"api_key", secret}, {"key", own_key_json(key, *usage_, api_keys_->now())}}), 201);
}

void SnapLLMServer::handle_own_key_renew(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    std::lock_guard<std::mutex> lock(access_changes_);
    const auto person = key_owner(req, res, true);
    if (!person) return;
    const auto key = api_keys_->get(id);
    if (!key || key->owner != person->id) return send_error(res, "API key not found", "not_found", 404);
    renew_key(req, res, id);
}

void SnapLLMServer::handle_own_key_delete(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    std::lock_guard<std::mutex> lock(access_changes_);
    const auto person = key_owner(req, res, true);
    if (!person) return;
    const auto key = api_keys_->get(id);
    if (!key || key->owner != person->id) return send_error(res, "API key not found", "not_found", 404);
    std::string error;
    if (!api_keys_->remove(id, error)) return send_error(res, error, "server_error", 500);
    usage_->forget(id);
    send_json(res, dump({{"status", "success"}, {"id", id}, {"name", key->name}}));
}

void SnapLLMServer::handle_key_delete(const httplib::Request&, httplib::Response& res,
                                      const std::string& id) {
    std::lock_guard<std::mutex> lock(access_changes_);
    const auto key = api_keys_->get(id);
    if (!key) {
        send_error(res, "API key not found", "not_found", 404);
        return;
    }
    std::string error;
    if (!api_keys_->remove(id, error)) {
        send_error(res, error, "server_error", 500);
        return;
    }
    if (!key->owner.empty()) usage_->forget(id);
    send_json(res, dump({{"status", "success"}, {"id", id}, {"name", key->name}}));
}

std::map<std::string, size_t> SnapLLMServer::keys_per_team() const {
    std::map<std::string, size_t> count;
    for (const auto& key : api_keys_->list()) ++count[key.limits.team];
    return count;
}

void SnapLLMServer::handle_teams_list(const httplib::Request&, httplib::Response& res) {
    json teams = json::array();
    auto keys = keys_per_team();
    for (const auto& team : api_keys_->teams()) teams.push_back(team_json(team, *usage_, keys[team.id]));
    send_json(res, dump({{"status", "success"}, {"teams", teams}, {"server_date", usage_->date()}}));
}

void SnapLLMServer::handle_team_create(const httplib::Request& req, httplib::Response& res) {
    const json body = json::parse(req.body, nullptr, false);
    Team team;
    std::string error;
    if (!read_team_settings(body, team, error)) return send_error(res, error);
    const auto created = api_keys_->create_team(team.name, team.enabled, team.limits, error);
    if (!created) return send_error(res, error);
    send_json(res, dump({{"status", "success"}, {"team", team_json(*created, *usage_, 0)}}), 201);
}

void SnapLLMServer::handle_team_update(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    std::lock_guard<std::mutex> lock(access_changes_);
    auto team = api_keys_->team(id);
    if (!team) return send_error(res, "Team not found", "not_found", 404);
    const json body = json::parse(req.body, nullptr, false);
    std::string error;
    if (!read_team_settings(body, *team, error) ||
        !api_keys_->update_team(id, team->name, team->enabled, team->limits, error)) {
        return send_error(res, error);
    }
    send_json(res, dump({{"status", "success"}, {"team", team_json(*team, *usage_, keys_per_team()[id])}}));
}

void SnapLLMServer::handle_team_delete(const httplib::Request&, httplib::Response& res, const std::string& id) {
    std::lock_guard<std::mutex> lock(access_changes_);
    if (!api_keys_->team(id)) return send_error(res, "Team not found", "not_found", 404);
    const auto settings = sign_on_->settings();
    if (settings.limits.team == id || std::any_of(settings.rules.begin(), settings.rules.end(),
                                                  [&](const auto& rule) { return rule.team == id; })) {
        return send_error(res, "People who sign in get this team. Change that under Single Sign-On first",
                          "conflict", 409);
    }
    std::string error;
    if (!api_keys_->remove_team(id, error)) return send_error(res, error, "conflict", 409);
    send_json(res, dump({{"status", "success"}, {"id", id}}));
}

void SnapLLMServer::handle_me(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    const auto key = api_keys_->get(caller.personal_key.empty() ? caller.key_id : caller.personal_key);
    const bool signed_in = caller.personal_key.empty() && sign_on_->person(caller.key_id).has_value();
    send_json(res, dump({{"status", "success"},
                         {"id", caller.key_id},
                         {"expires_at", key && key->access.expires_at != 0 ? json(key->access.expires_at) : json(nullptr)},
                         {"name", caller_name(caller.key_id)},
                         {"signed_in", signed_in},
                         {"personal_keys", signed_in && caller.role != Role::Viewer && sign_on_->settings().personal_key_days > 0},
                         {"team", caller.limits.team.empty() ? json(nullptr) : json(api_keys_->team_name_of(caller.limits.team))},
                         {"role", role_name(caller.role)}}));
}

void SnapLLMServer::handle_saved_replies(const httplib::Request&, httplib::Response& res) {
    const auto saved = replies_.numbers();
    send_json(res, dump({{"status", "success"}, {"enabled", replies_.on()}, {"replies", saved.replies}, {"bytes", saved.bytes},
                         {"hits", saved.hits}, {"misses", saved.misses}, {"saved_tokens", saved.saved_tokens},
                         {"saved_cost", saved.saved_cost}}));
}

void SnapLLMServer::handle_saved_replies_clear(const httplib::Request&, httplib::Response& res) {
    replies_.clear();
    send_json(res, dump({{"status", "success"}}));
}

void SnapLLMServer::handle_prometheus(const httplib::Request&, httplib::Response& res) {
    metrics::Text text;
    const auto count = [](auto value) { return static_cast<double>(value); };
    text.family("snapllm_build_info", "gauge", "The version that runs; always 1");
    text.sample(1, {{"version", SNAPLLM_VERSION}});
    text.family("snapllm_uptime_seconds", "gauge", "Seconds since the server started");
    text.sample(std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time_).count());
    text.family("snapllm_errors_total", "counter", "Requests to models that failed, also after a reply began");
    text.sample(count(model_failures_.load()));

    text.family("snapllm_guardrail_findings_total", "counter", "Values that were masked, and requests that were refused");
    for (size_t i = 0; i < guardrails::kRuleCount; ++i) {
        const std::string rule(guardrails::kRuleNames[i]);
        const auto& found = guardrails_->counts().rules[i];
        text.sample(count(found.masked.load()), {{"rule", rule}, {"action", "mask"}});
        text.sample(count(found.blocked.load()), {{"rule", rule}, {"action", "block"}});
    }

    if (audit_forwarder_->settings().enabled) {
        const auto forwarding = audit_forwarder_->status();
        text.family("snapllm_audit_entries_waiting", "gauge", "Entries of the audit log that have not been sent yet");
        text.sample(count(forwarding.waiting));
        text.family("snapllm_audit_entries_sent_total", "counter", "Entries of the audit log that arrived elsewhere");
        text.sample(count(forwarding.sent));
        text.family("snapllm_audit_entries_lost_total", "counter", "Entries that were refused, or gone before they could be sent");
        text.sample(count(forwarding.lost));
    }

    if (certificate_) {
        text.family("snapllm_certificate_ends_timestamp_seconds", "gauge", "When the certificate for https ends, in Unix time");
        text.sample(count(certificate_->state().ends_at));
    }

    const auto saved = replies_.numbers();
    text.family("snapllm_saved_reply_requests_total", "counter", "Chats that got a saved reply (hit) or a new one (miss)");
    text.sample(count(saved.hits), {{"result", "hit"}});
    text.sample(count(saved.misses), {{"result", "miss"}});
    text.family("snapllm_saved_reply_tokens_total", "counter", "Tokens that saved replies did not need again");
    text.sample(count(saved.saved_tokens));
    text.family("snapllm_saved_reply_cost_dollars_total", "counter", "Calculated cost that saved replies avoided, in US dollars");
    text.sample(saved.saved_cost);
    text.family("snapllm_saved_reply_bytes", "gauge", "Memory that saved replies use");
    text.sample(count(saved.bytes));

    const auto gpus = recent_gpu_memory().devices;
    const bool told = std::any_of(gpus.begin(), gpus.end(), [](const GpuDevice& gpu) { return gpu.free_mb.has_value(); });
    if (told) {
        text.family("snapllm_gpu_memory_bytes", "gauge", "Memory of each GPU that models can use, as its driver counts it");
        for (size_t i = 0; i < gpus.size(); ++i) {
            if (!gpus[i].free_mb) continue;
            const auto sample = [&](const char* state, size_t mb) {
                text.sample(count(mb) * 1024 * 1024, {{"gpu", std::to_string(i)}, {"name", gpus[i].name}, {"state", state}});
            };
            sample("free", *gpus[i].free_mb);
            sample("used", *gpus[i].total_mb - *gpus[i].free_mb);
        }
    }

    const auto gate = inference_gate_.state();
    text.family("snapllm_inferences_active", "gauge", "Requests that a local model works on");
    text.sample(count(gate.active));
    text.family("snapllm_inferences_waiting", "gauge", "Requests that wait for a local model");
    text.sample(count(gate.waiting));
    text.family("snapllm_inferences_limit", "gauge", "Requests that local models work on at most");
    text.sample(count(gate.limit));
    text.family("snapllm_model_loaded", "gauge", "Models in memory; always 1");
    for (const auto& name : manager_->get_loaded_models()) text.sample(1, {{"model", name}});
    for (const auto& name : speech_models()) text.sample(1, {{"model", name}});

    std::map<std::string, ModelRuntimeMetrics> models;
    {
        std::lock_guard<std::mutex> lock(model_metrics_mutex_);
        models.insert(model_metrics_.begin(), model_metrics_.end());
    }
    const auto per_model = [&](const char* name, const char* type, const char* help, auto value) {
        text.family(name, type, help);
        for (const auto& [model, metrics] : models) text.sample(count(value(metrics)), {{"model", model}});
    };
    per_model("snapllm_model_in_progress", "gauge", "Requests that a model works on or that wait for it",
              [](const auto& m) { return m.in_flight; });
    per_model("snapllm_model_requests_total", "counter", "Finished requests",
              [](const auto& m) { return m.requests; });
    per_model("snapllm_model_input_tokens_total", "counter", "Tokens read, including cached ones",
              [](const auto& m) { return m.input_tokens; });
    per_model("snapllm_model_cached_tokens_total", "counter", "Input tokens that were still in memory",
              [](const auto& m) { return m.cached_tokens; });
    per_model("snapllm_model_output_tokens_total", "counter", "Tokens written",
              [](const auto& m) { return m.tokens_generated; });
    per_model("snapllm_model_cost_dollars_total", "counter", "Calculated cost of cloud models in US dollars",
              [](const auto& m) { return m.cost; });

    const auto servers = remote_->list();
    const auto chats = chats_in_progress();
    const auto per_server = [&](const char* name, const char* help, auto value) {
        text.family(name, "gauge", help);
        for (const auto& entry : servers) {
            if (entry.server.enabled) text.sample(count(value(entry)), {{"server", entry.server.name}});
        }
    };
    per_server("snapllm_server_up", "1 if a connected server answers", [](const auto& entry) {
        return entry.status.state == RemoteServerStatus::State::Online ? 1 : 0;
    });
    per_server("snapllm_server_paused", "1 if routes avoid a server because it failed or is busy",
               [](const auto& entry) { return entry.status.paused_seconds > 0 ? 1 : 0; });
    per_server("snapllm_server_chats", "Chats that a connected server works on", [&](const auto& entry) {
        const auto active = chats.find(entry.server.name);
        return active == chats.end() ? size_t{0} : active->second;
    });
    text.family("snapllm_provider_month_cost_dollars", "gauge", "Calculated cost of a cloud provider this month");
    for (const auto& entry : servers) {
        if (entry.server.cloud) text.sample(usage_->server_cost(entry.server.name), {{"server", entry.server.name}});
    }
    text.family("snapllm_provider_month_budget_dollars", "gauge", "Monthly budget of a cloud provider, if it has one");
    for (const auto& entry : servers) {
        if (entry.server.cloud && entry.server.monthly_budget > 0) {
            text.sample(entry.server.monthly_budget, {{"server", entry.server.name}});
        }
    }
    const auto teams = api_keys_->teams();
    const auto per_team = [&](const char* name, const char* help, auto value, bool always) {
        text.family(name, "gauge", help);
        for (const auto& team : teams) {
            const double amount = count(value(team));
            if (always || amount > 0.0) text.sample(amount, {{"team", team.name}});
        }
    };
    per_team("snapllm_team_month_tokens", "Tokens that a team used this month",
             [&](const Team& team) { return usage_->team_this_month(team.id).tokens(); }, true);
    per_team("snapllm_team_month_token_limit", "Tokens that a team may use per month, if it has a limit",
             [](const Team& team) { return team.limits.tokens_per_month; }, false);
    per_team("snapllm_team_month_cost_dollars", "Calculated cost of the cloud models that a team used this month",
             [&](const Team& team) { return usage_->team_this_month(team.id).cost; }, true);
    per_team("snapllm_team_month_budget_dollars", "Monthly budget of a team for cloud models, if it has one",
             [](const Team& team) { return team.limits.cost_per_month; }, false);
    recorder_.write(text);
    res.set_content(text.take(), "text/plain; version=0.0.4; charset=utf-8");
}

/// A day, or a time in UTC such as 2026-01-31T08:00:00Z.
static bool is_day_or_time(const std::string& text) {
    if (!UsageStore::is_date(text.substr(0, 10))) return false;
    if (text.size() == 10) return true;
    static constexpr std::string_view kShape = "T00:00:00Z";
    if (text.size() != 10 + kShape.size()) return false;
    for (size_t i = 0; i < kShape.size(); ++i) {
        const char c = text[10 + i];
        if (kShape[i] == '0' ? c < '0' || c > '9' : c != kShape[i]) return false;
    }
    return true;
}

/// Searches read all files, so they must not take all threads while chats are waiting.
void SnapLLMServer::audit_busy(httplib::Response& res) {
    res.set_header("Retry-After", "2");
    send_error(res, "Another search of the audit log is still running. Try again shortly", "rate_limit_error", 429);
}
static constexpr auto kAuditWait = std::chrono::seconds(2);

static const char* audit_result(int status) {
    return status < 400 ? "done" : status == 401 || status == 403 || status == 429 ? "refused" : "failed";
}

static std::string lower_case(std::string text) {
    for (char& c : text) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}

void SnapLLMServer::handle_audit(const httplib::Request& req, httplib::Response& res) {
    size_t limit = 100;
    if (req.has_param("limit")) {
        const std::string text = req.get_param_value("limit");
        const bool digits = !text.empty() && text.size() <= 4 &&
            std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
        limit = digits ? std::stoul(text) : 0;
        if (limit < 1 || limit > 1000) {
            send_error(res, "'limit' must be a whole number from 1 to 1000");
            return;
        }
    }
    const std::string format = req.has_param("format") ? req.get_param_value("format") : "json";
    if (format != "json" && format != "csv") return send_error(res, "'format' must be json or csv");
    if (format == "csv" && !req.has_param("limit")) limit = (std::numeric_limits<size_t>::max)();

    const std::string from = req.get_param_value("from");
    const std::string to = req.get_param_value("to");
    if ((!from.empty() && !is_day_or_time(from)) || (!to.empty() && !is_day_or_time(to)) || (!from.empty() && !to.empty() && from > to)) {
        return send_error(res, "'from' and 'to' must be dates like 2026-01-31, or times like 2026-01-31T08:00:00Z, in that order");
    }
    const std::string result = req.get_param_value("result");
    if (!result.empty() && result != "done" && result != "refused" && result != "failed") {
        return send_error(res, "'result' must be done, refused or failed");
    }
    const std::string action = req.get_param_value("action");
    const std::string text = lower_case(req.get_param_value("text"));
    if (action.size() > 100 || text.size() > 200) return send_error(res, "'action' or 'text' is too long");

    std::unordered_map<std::string, std::string> names;  // A search can look at many entries of the same person
    const auto name_of = [&](const std::string& id) -> const std::string& {
        auto known = names.find(id);
        if (known == names.end()) known = names.emplace(id, id.empty() ? "" : caller_name(id)).first;
        return known->second;
    };
    const auto fits = [&](const AuditEntry& entry) {
        // Times sort like texts, and a day comes before all times in it
        if ((!from.empty() && entry.time < from) || (!to.empty() && entry.time.substr(0, to.size()) > to)) return false;
        // "key" stands for key.create, key.delete and so on
        if (!action.empty() && entry.action != action && entry.action.rfind(action + ".", 0) != 0) return false;
        if (!result.empty() && result != audit_result(entry.status)) return false;
        if (text.empty()) return true;
        for (const auto* field : {&entry.action, &entry.target, &entry.actor, &name_of(entry.actor), &entry.address, &entry.request_id}) {
            if (lower_case(*field).find(text) != std::string::npos) return true;
        }
        return false;
    };
    const bool filtered = !from.empty() || !to.empty() || !result.empty() || !action.empty() || !text.empty();
    std::unique_lock<std::timed_mutex> lock(audit_read_mutex_, std::defer_lock);
    if ((filtered || format == "csv") && !lock.try_lock_for(kAuditWait)) return audit_busy(res);
    const auto found = AuditLog::latest_of(*audit_log_, *tool_log_, limit, filtered ? AuditLog::Filter(fits) : AuditLog::Filter());

    if (format == "csv") {
        std::string csv = "time,actor,actor_name,action,target,status,address,request_id\r\n";
        for (const auto& entry : found) {
            csv += csv_field(entry.time) + "," + csv_field(entry.actor) + "," + csv_field(name_of(entry.actor)) + "," + csv_field(entry.action) +
                   "," + csv_field(entry.target) + "," + std::to_string(entry.status) + "," + csv_field(entry.address) + "," +
                   csv_field(entry.request_id) + "\r\n";
        }
        res.set_header("Content-Disposition", "attachment; filename=\"snapllm-audit-" + usage_->date() + ".csv\"");
        res.set_content(std::move(csv), "text/csv; charset=utf-8");
        return;
    }
    json entries = json::array();
    for (const auto& entry : found) {
        entries.push_back({{"time", entry.time}, {"action", entry.action}, {"target", entry.target},
                           {"actor", entry.actor}, {"actor_name", name_of(entry.actor)},
                           {"address", entry.address}, {"request_id", entry.request_id},
                           {"status", entry.status}});
    }
    send_json(res, dump({{"status", "success"}, {"entries", entries}}));
}

void SnapLLMServer::handle_audit_check(const httplib::Request&, httplib::Response& res) {
    const auto kind_name = [](AuditProblem::Kind kind) {
        switch (kind) {
            case AuditProblem::Kind::Changed: return "changed";
            case AuditProblem::Kind::Missing: return "missing";
            case AuditProblem::Kind::Order: return "order";
            case AuditProblem::Kind::Restarted: return "restarted";
            case AuditProblem::Kind::Start: return "start";
            case AuditProblem::Kind::Unprotected: break;
        }
        return "unprotected";
    };
    const std::unique_lock<std::timed_mutex> lock(audit_read_mutex_, kAuditWait);
    if (!lock) return audit_busy(res);
    json logs = json::array();
    json intact = true;
    for (const auto* log : {audit_log_.get(), tool_log_.get()}) {
        const auto check = log->check();
        json problems = json::array();
        for (const auto& problem : check.problems) {
            problems.push_back({{"kind", kind_name(problem.kind)}, {"entries", problem.count},
                                {"after", problem.after.empty() ? json(nullptr) : json(problem.after)}});
        }
        if (check.no_key) intact = nullptr;  // Nobody knows
        else if (check.problem_count > 0 && !intact.is_null()) intact = false;
        logs.push_back({{"log", log == audit_log_.get() ? "changes" : "tools"}, {"good", check.good}, {"earlier", check.earlier},
                        {"protected_since", check.since.empty() ? json(nullptr) : json(check.since)},
                        {"last_number", check.last_number}, {"last_time", check.last_time.empty() ? json(nullptr) : json(check.last_time)},
                        {"problems", std::move(problems)}, {"problem_count", check.problem_count}});
    }
    send_json(res, dump({{"status", "success"}, {"intact", intact}, {"logs", std::move(logs)}}));
}

void SnapLLMServer::handle_usage(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    std::string key_id = req.get_param_value("key_id");
    if (caller.role == Role::User || caller.role == Role::Rejected) {
        if (caller.role == Role::Rejected || (!key_id.empty() && key_id != caller.key_id)) {
            send_error(res, "This API key can only see its own usage", "permission_error", 403);
            return;
        }
        key_id = caller.key_id;
    }

    int days = 30;  // Including today
    if (req.has_param("days")) {
        const std::string text = req.get_param_value("days");
        const bool digits = !text.empty() && text.size() <= 3 &&
            std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
        days = digits ? std::stoi(text) : 0;
        if (days < 1 || days > UsageStore::kKeepDays) {
            send_error(res, "'days' must be a number from 1 to " + std::to_string(UsageStore::kKeepDays));
            return;
        }
    }
    const std::string from =
        req.has_param("from") ? req.get_param_value("from") : usage_->date(1 - days);
    const std::string to = req.has_param("to") ? req.get_param_value("to") : usage_->date();
    if (!UsageStore::is_date(from) || !UsageStore::is_date(to) || from > to) {
        send_error(res, "'from' and 'to' must be dates like 2026-01-31, in that order");
        return;
    }
    const std::string format = req.has_param("format") ? req.get_param_value("format") : "json";
    if (format != "json" && format != "csv") {
        send_error(res, "'format' must be json or csv");
        return;
    }

    const auto name_of = [this](const std::string& id) {
        return id == Caller::kAdminId ? std::string("Admin") : caller_name(id);
    };
    const auto team_name = [this](const std::string& id) { return api_keys_->team_name_of(id); };
    const auto rows = usage_->rows(from, to, key_id, req.get_param_value("team_id"));
    if (format == "csv") {
        res.set_header("Content-Disposition",
                       "attachment; filename=\"snapllm-usage-" + from + "-to-" + to + ".csv\"");
        res.set_content(usage_csv(rows, name_of, team_name), "text/csv; charset=utf-8");
        return;
    }

    UsageAmount total;
    json rows_json = json::array();
    for (const auto& row : rows) {
        total += row.amount;
        json entry = amount_json(row.amount);
        entry["date"] = row.date;
        entry["key_id"] = row.key_id;
        entry["key_name"] = name_of(row.key_id);
        entry["model"] = row.model;
        entry["team_id"] = row.team.empty() ? json(nullptr) : json(row.team);
        entry["team_name"] = row.team.empty() ? json(nullptr) : json(team_name(row.team));
        rows_json.push_back(std::move(entry));
    }
    json response = {{"status", "success"},
                     {"from", from},
                     {"to", to},
                     {"server_date", usage_->date()},
                     {"total", amount_json(total)},
                     {"rows", rows_json}};
    if (caller.key_id != Caller::kAdminId) {
        response["limits"] = limits_json(caller.limits);
        response["today"] = amount_json(usage_->today(caller.key_id));
        response["this_month"] = amount_json(usage_->this_month(caller.key_id));
        // Members see the shared budget, so that they know why a request is refused
        if (caller.team) {
            response["team"] = team_limits_json(*caller.team, *usage_);
            response["team"]["name"] = caller.team->name;
            response["team"]["enabled"] = caller.team->enabled;
        }
    }
    send_json(res, dump(response));
}

void SnapLLMServer::handle_routes_list(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    auto loaded = text_models();
    for (auto& name : speech_models()) loaded.push_back(std::move(name));
    if (auto name = vision_model(); !name.empty()) loaded.push_back(std::move(name));
    json routes = json::array();
    for (const auto& route : routes_->list()) {
        json models = json::array();
        for (size_t i = 0; i < route.models.size(); ++i) {
            const std::string& model = route.models[i];
            models.push_back({{"name", model},
                              {"loaded", std::find(loaded.begin(), loaded.end(), model) != loaded.end()},
                              {"usual_cost", nullptr},
                              {"usual_seconds", nullptr},
                              {"share", i < route.shares.size() ? json(route.shares[i]) : json(nullptr)}});
            if (const auto price = usual_price(model)) models.back()["usual_cost"] = *price;
            if (const auto speed = speeds_.find(model); speed && speed->exact) models.back()["usual_seconds"] = std::round(speed->seconds * 1000.0) / 1000.0;
        }
        auto choice = resolve_model(route.name, loaded, caller);
        if (choice.mode == RouteMode::Split) {  // The one with the largest share that works
            choice.mode = RouteMode::Order;
            std::stable_sort(choice.models.begin(), choice.models.end(), [&](const std::string& a, const std::string& b) {
                return choice.shares[a] > choice.shares[b];
            });
        }
        routes.push_back({{"name", route.name},
                          {"models", models},
                          {"mode", route_mode_name(route.mode)},
                          // The model that would answer a new chat now
                          {"active_model", choice.models.empty() ? json(nullptr) : json(arrange(choice).front())}});
    }
    send_json(res, dump({{"status", "success"}, {"routes", routes}}));
}

void SnapLLMServer::handle_route_save(const httplib::Request& req, httplib::Response& res) {
    const json body = json::parse(req.body, nullptr, false);
    const auto is_text = [&](const char* field) { return body.contains(field) && body[field].is_string(); };
    if (!body.is_object() || !is_text("name")) {
        send_error(res, "'name' must be a string");
        return;
    }
    if (!body.contains("models") || !body["models"].is_array() ||
        !std::all_of(body["models"].begin(), body["models"].end(),
                     [](const json& model) { return model.is_string(); })) {
        send_error(res, "'models' must be a list of model names");
        return;
    }
    const auto mode = !body.contains("mode") ? RouteMode::Order
        : is_text("mode") ? parse_route_mode(body["mode"].get<std::string>()) : std::nullopt;
    if (!mode) {
        send_error(res, "'mode' must be order, overflow, share, cheapest, fastest or split");
        return;
    }
    if (body.contains("previous_name") && !is_text("previous_name")) {
        send_error(res, "'previous_name' must be a string");
        return;
    }
    std::vector<int> shares;
    if (body.contains("shares") && !body["shares"].is_null()) {
        const bool numbers = body["shares"].is_array() &&
            std::all_of(body["shares"].begin(), body["shares"].end(), [](const json& share) {
                return share.is_number_integer() && share >= 0 && share <= 100;
            });
        if (!numbers) {
            send_error(res, "'shares' must be a list of whole numbers from 0 to 100");
            return;
        }
        shares = body["shares"].get<std::vector<int>>();
    }
    const ModelRoute route{body["name"].get<std::string>(),
                           body["models"].get<std::vector<std::string>>(),
                           *mode, std::move(shares)};
    // Lists of allowed models can name routes. Otherwise an operator could put any model behind such a name
    const Caller caller = identify(req);
    for (const auto& model : route.models) {
        if (caller.may_use(model)) continue;
        send_error(res, "You may not use the model '" + model + "', so you cannot put it into a route", "permission_error", 403);
        return;
    }
    std::string error;
    if (!routes_->save(route, body.value("previous_name", ""), error)) {
        send_error(res, error);
        return;
    }
    send_json(res, dump({{"status", "success"}, {"name", route.name}}));
}

void SnapLLMServer::handle_route_delete(const httplib::Request&, httplib::Response& res,
                                        const std::string& name) {
    std::string error;
    if (!routes_->remove(name, error)) {
        if (error.empty()) send_error(res, "Route not found", "not_found", 404);
        else send_error(res, error, "server_error", 500);
        return;
    }
    send_json(res, dump({{"status", "success"}, {"name", name}}));
}

void SnapLLMServer::handle_servers_list(const httplib::Request&, httplib::Response& res) {
    json servers = json::array();
    const auto chats = chats_in_progress();
    for (const auto& entry : remote_->list()) servers.push_back(server_json(entry, chats, *usage_));
    send_json(res, dump({{"status", "success"},
                         {"servers", servers},
                         {"https_supported", RemoteServers::https_supported()}}));
}

void SnapLLMServer::handle_server_save(const httplib::Request& req, httplib::Response& res) {
    const json body = json::parse(req.body, nullptr, false);
    const auto has = [&](const char* field) { return body.contains(field) && !body[field].is_null(); };
    if (!body.is_object()) {
        send_error(res, "Request body must be a JSON object");
        return;
    }
    for (const char* field : {"name", "url", "api_key", "previous_name"}) {
        const bool needed = field == std::string("name") || field == std::string("url");
        if (needed ? !has(field) || !body[field].is_string() : has(field) && !body[field].is_string()) {
            send_error(res, "'" + std::string(field) + "' must be a string");
            return;
        }
    }
    if (has("enabled") && !body["enabled"].is_boolean()) {
        send_error(res, "'enabled' must be a boolean");
        return;
    }
    int parallel = RemoteServer{}.parallel;
    if (has("parallel")) {
        const json& value = body["parallel"];
        if (!value.is_number_unsigned() || value.get<uint64_t>() > RemoteServers::kMaxParallel) {
            send_error(res, "'parallel' must be a whole number from 1 to " +
                                std::to_string(RemoteServers::kMaxParallel));
            return;
        }
        parallel = value.get<int>();
    }
    RemoteServer server;
    server.name = body["name"].get<std::string>();
    server.url = body["url"].get<std::string>();
    server.enabled = has("enabled") ? body["enabled"].get<bool>() : true;
    server.parallel = parallel;
    std::optional<std::string> api_key;
    if (has("api_key")) api_key = body["api_key"].get<std::string>();
    std::string error;
    if (!read_cloud_settings(body, server, error)) {
        send_error(res, error);
        return;
    }
    if (!remote_->save(server, api_key, has("previous_name") ? body["previous_name"].get<std::string>() : "",
                       error)) {
        send_error(res, error);
        return;
    }
    replies_.clear();              // The same names may stand for other models now
    handle_server_check(req, res, server.name);
}

void SnapLLMServer::handle_server_check(const httplib::Request&, httplib::Response& res,
                                        const std::string& name) {
    if (remote_->check(name)) {
        for (const auto& entry : remote_->list()) {
            if (entry.server.name != name) continue;
            send_json(res, dump({{"status", "success"}, {"server", server_json(entry, chats_in_progress(), *usage_)}}));
            return;
        }
    }
    send_error(res, "Server not found", "not_found", 404);
}

void SnapLLMServer::handle_server_delete(const httplib::Request&, httplib::Response& res,
                                         const std::string& name) {
    std::string error;
    if (!remote_->remove(name, error)) {
        if (error.empty()) send_error(res, "Server not found", "not_found", 404);
        else send_error(res, error, "server_error", 500);
        return;
    }
    replies_.clear();
    send_json(res, dump({{"status", "success"}, {"name", name}}));
}

namespace {
/// Reads the backup and passphrase of a request, or answers with what is wrong.
std::optional<backup::Backup> open_backup(const json& body, std::string& error) {
    for (const char* field : {"backup", "passphrase"}) {
        if (body.is_object() && body.contains(field) && body[field].is_string()) continue;
        error = "'" + std::string(field) + "' must be a string";
        return std::nullopt;
    }
    return backup::open(body["backup"].get<std::string>(), body["passphrase"].get<std::string>(), error);
}
}  // namespace

void SnapLLMServer::handle_backup_create(const httplib::Request& req, httplib::Response& res) {
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object() || !body.contains("passphrase") || !body["passphrase"].is_string()) {
        send_error(res, "'passphrase' must be a string");
        return;
    }
    std::lock_guard<std::mutex> lock(backup_mutex_);
    usage_->flush();  // It is written with a delay
    std::string error;
    const auto file = backup::create(config_.config_path, *secrets_, body["passphrase"].get<std::string>(), error);
    if (!file) {
        send_error(res, error);
        return;
    }
    res.set_header("Content-Disposition", "attachment; filename=\"snapllm-" + usage_->date() + ".snapbackup\"");
    send_json(res, *file);
}

void SnapLLMServer::handle_backup_check(const httplib::Request& req, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(backup_mutex_);
    std::string error;
    const auto opened = open_backup(json::parse(req.body, nullptr, false), error);
    if (!opened) {
        send_error(res, error);
        return;
    }
    json parts = json::array();
    for (const auto& name : backup::kParts) {
        const std::string part(name);
        if (!opened->parts.count(part)) continue;
        const auto count = opened->count(part);
        parts.push_back({{"name", part}, {"count", count ? json(*count) : json()}});
    }
    send_json(res, dump({{"status", "success"}, {"created_at", opened->created_at},
                         {"snapllm_version", opened->version}, {"parts", parts}}));
}

void SnapLLMServer::handle_backup_restore(const httplib::Request& req, httplib::Response& res) {
    const json body = json::parse(req.body, nullptr, false);
    std::lock_guard<std::mutex> lock(backup_mutex_);
    std::string error;
    const auto opened = open_backup(body, error);
    if (!opened) {
        send_error(res, error);
        return;
    }
    std::vector<std::string> parts;
    if (!body.contains("parts")) {
        for (const auto& [part, content] : opened->parts) parts.push_back(part);
    } else if (body["parts"].is_array() && std::all_of(body["parts"].begin(), body["parts"].end(),
                                                      [](const json& part) { return part.is_string(); })) {
        parts = body["parts"].get<std::vector<std::string>>();
    } else {
        send_error(res, "'parts' must be a list of names");
        return;
    }
    if (!backup::prepare_restore(*opened, parts, config_.config_path, *secrets_, error)) {
        send_error(res, error);
        return;
    }
    send_json(res, dump({{"status", "success"}, {"parts", parts}, {"restart_required", true}}));
}

}  // namespace snapllm
