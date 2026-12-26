/**
 * @file server_access.cpp
 * @brief Endpoints for named API keys and token usage
 */

#include "snapllm/server.h"

#include "cpp-httplib/httplib.h"
#include "nlohmann/json.hpp"

#include <algorithm>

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

/// Changes only the settings that the request has.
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
    return read_limit(body, "requests_per_minute", kMaximumRequestsPerMinute,
                      limits.requests_per_minute, error) &&
           read_limit(body, "tokens_per_day", kMaximumTokens, limits.tokens_per_day, error) &&
           read_limit(body, "tokens_per_month", kMaximumTokens, limits.tokens_per_month, error);
}

json limits_json(const ApiKeyLimits& limits) {
    return {{"allowed_models", limits.allowed_models},
            {"requests_per_minute", limits.requests_per_minute},
            {"tokens_per_day", limits.tokens_per_day},
            {"tokens_per_month", limits.tokens_per_month}};
}

json amount_json(const UsageAmount& amount) {
    return {{"requests", amount.requests},
            {"input_tokens", amount.input_tokens},
            {"cached_tokens", amount.cached_tokens},
            {"output_tokens", amount.output_tokens},
            {"total_tokens", amount.tokens()},
            {"latency_ms", amount.latency_ms}};
}

json key_json(const ApiKey& key, const UsageStore& usage) {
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
    return result;
}

}  // namespace

void SnapLLMServer::handle_keys_list(const httplib::Request&, httplib::Response& res) {
    json keys = json::array();
    for (const auto& key : api_keys_->list()) keys.push_back(key_json(key, *usage_));
    send_json(res, dump({
        {"status", "success"},
        {"keys", keys},
        // Without an admin key, local programs can leave out their key
        {"key_required", !current_api_key().empty()},
        {"server_date", usage_->date()}}));
}

void SnapLLMServer::handle_key_create(const httplib::Request& req, httplib::Response& res) {
    const json body = json::parse(req.body, nullptr, false);
    std::string name;
    std::string error;
    bool enabled = true;
    ApiKeyLimits limits;
    if (!read_key_settings(body, name, enabled, limits, error)) {
        send_error(res, error);
        return;
    }
    const auto [key, secret] = api_keys_->create(name, limits, error);
    if (secret.empty()) {
        send_error(res, error);
        return;
    }
    res.set_header("Cache-Control", "no-store");
    send_json(res, dump({{"status", "success"},
                         {"api_key", secret},
                         {"key", key_json(key, *usage_)}}), 201);
}

void SnapLLMServer::handle_key_update(const httplib::Request& req, httplib::Response& res,
                                      const std::string& id) {
    auto key = api_keys_->get(id);
    if (!key) {
        send_error(res, "API key not found", "not_found", 404);
        return;
    }
    const json body = json::parse(req.body, nullptr, false);
    std::string error;
    if (!read_key_settings(body, key->name, key->enabled, key->limits, error) ||
        !api_keys_->update(id, key->name, key->enabled, key->limits, error)) {
        send_error(res, error);
        return;
    }
    const auto updated = api_keys_->get(id);
    send_json(res, dump({{"status", "success"},
                         {"key", key_json(updated ? *updated : *key, *usage_)}}));
}

void SnapLLMServer::handle_key_delete(const httplib::Request&, httplib::Response& res,
                                      const std::string& id) {
    if (!api_keys_->get(id)) {
        send_error(res, "API key not found", "not_found", 404);
        return;
    }
    std::string error;
    if (!api_keys_->remove(id, error)) {
        send_error(res, error, "server_error", 500);
        return;
    }
    send_json(res, dump({{"status", "success"}, {"id", id}}));
}

void SnapLLMServer::handle_usage(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    std::string key_id = req.get_param_value("key_id");
    if (caller.role != Caller::Role::Admin) {
        if (caller.role != Caller::Role::User || (!key_id.empty() && key_id != caller.key_id)) {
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
        return id == Caller::kAdminId ? std::string("Admin") : api_keys_->name_of(id);
    };
    const auto rows = usage_->rows(from, to, key_id);
    if (format == "csv") {
        res.set_header("Content-Disposition",
                       "attachment; filename=\"snapllm-usage-" + from + "-to-" + to + ".csv\"");
        res.set_content(usage_csv(rows, name_of), "text/csv; charset=utf-8");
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
        rows_json.push_back(std::move(entry));
    }
    json response = {{"status", "success"},
                     {"from", from},
                     {"to", to},
                     {"server_date", usage_->date()},
                     {"total", amount_json(total)},
                     {"rows", rows_json}};
    if (caller.role == Caller::Role::User) {
        response["limits"] = limits_json(caller.limits);
        response["today"] = amount_json(usage_->today(caller.key_id));
        response["this_month"] = amount_json(usage_->this_month(caller.key_id));
    }
    send_json(res, dump(response));
}

}  // namespace snapllm
