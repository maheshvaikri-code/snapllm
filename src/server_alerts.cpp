#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/server.h"

#include "nlohmann/json.hpp"

namespace snapllm {
namespace {

using json = nlohmann::json;

std::string dump(const json& payload) {
    return payload.dump(-1, ' ', false, json::error_handler_t::replace);
}

json time_or_null(int64_t time) { return time > 0 ? json(time) : json(nullptr); }

/// Without the address, which often contains a secret.
json webhook_json(const alerts::Webhook& webhook, const alerts::Alerts::Delivery& delivery) {
    return {{"id", webhook.id},
            {"name", webhook.name},
            {"enabled", webhook.enabled},
            {"format", webhook.format},
            {"topics", webhook.topics},
            {"address", webhook.url.empty() ? json(nullptr) : json(alerts::shown_address(webhook.url))},
            {"last_success", time_or_null(delivery.last_success)},
            {"problem", delivery.problem.empty() ? json(nullptr) : json(delivery.problem)},
            {"waiting", delivery.waiting}};
}

/// Changes only what the request has.
bool read_webhook(const json& body, alerts::Webhook& webhook, bool& new_secret, std::string& error) {
    if (!body.is_object()) {
        error = "Request body must be a JSON object";
        return false;
    }
    for (const auto& [field, value] : body.items()) {
        if (field == "name" || field == "url" || field == "format") {
            if (!value.is_string()) {
                error = "'" + field + "' must be a string";
                return false;
            }
            (field == "name" ? webhook.name : field == "url" ? webhook.url : webhook.format) = value.get<std::string>();
        } else if (field == "enabled" || field == "new_signing_secret") {
            if (!value.is_boolean()) {
                error = "'" + field + "' must be a boolean";
                return false;
            }
            (field == "enabled" ? webhook.enabled : new_secret) = value.get<bool>();
        } else if (field == "topics") {
            webhook.topics.clear();
            for (const auto& topic : value.is_array() ? value : json::array({nullptr})) {
                if (!topic.is_string()) {
                    error = "'topics' must be a list of texts";
                    return false;
                }
                webhook.topics.push_back(topic.get<std::string>());
            }
        } else {
            error = "Unknown field '" + field.substr(0, 100) + "'";
            return false;
        }
    }
    if (body.contains("url") && webhook.url.empty()) {
        error = "'url' must not be empty";
        return false;
    }
    return true;
}

}  // namespace

alerts::Situation SnapLLMServer::alert_situation() const {
    alerts::Situation now;
    const std::string today = usage_->date();
    const std::string month = today.substr(0, 8) + "01";
    const auto add = [&](const std::string& scope, const std::string& id, const std::string& name,
                         const ApiKeyLimits& limits, const auto& used_today, const auto& used_this_month) {
        const auto tokens = [&](bool whole_month, uint64_t limit, const auto& used) {
            if (limit == 0) return;
            now.levels.push_back({scope, id, name, false, whole_month ? month : today, whole_month,
                                  static_cast<double>(used().tokens()), static_cast<double>(limit), false});
        };
        tokens(false, limits.tokens_per_day, used_today);
        tokens(true, limits.tokens_per_month, used_this_month);
        if (limits.allow_cloud && limits.cost_per_month > 0.0) {
            const auto kind = scope == "team" ? UsageStore::Budget::Team : UsageStore::Budget::Key;
            now.levels.push_back({scope, id, name, true, month, true, used_this_month().cost, limits.cost_per_month,
                                  usage_->budget_refused(kind, id, limits.cost_per_month)});
        }
    };
    const auto add_key = [&](const std::string& scope, const std::string& id, const std::string& name, const ApiKeyLimits& limits) {
        add(scope, id, name, limits, [&] { return usage_->today(id); }, [&] { return usage_->this_month(id); });
    };
    for (const auto& key : api_keys_->list()) {
        if (key.enabled && key.access.expires_at != 0 && key.owner.empty()) {  // People see it themselves
            now.keys.push_back({key.id, key.name, key.end_chosen_at, key.access.expires_at});
        }
        if (key.enabled && key.limits.role != Role::Admin) add_key("api_key", key.id, key.name, key.limits);
    }
    for (const auto& team : api_keys_->teams()) {
        if (!team.enabled) continue;
        add("team", team.id, team.name, team.limits, [&] { return usage_->team_today(team.id); },
            [&] { return usage_->team_this_month(team.id); });
    }
    if (const auto settings = sign_on_->settings(); settings.enabled) {
        for (const auto& person : sign_on_->people()) {
            if (!person.blocked && !person.deactivated && person.role != Role::Admin) add_key("person", person.id, person.label(), settings.limits);
        }
    }
    for (const auto& [server, status] : remote_->list()) {
        if (!server.enabled) continue;
        using State = RemoteServerStatus::State;
        now.servers.push_back({server.name, status.state == State::Unknown ? std::nullopt
                                                                          : std::optional<bool>(status.state == State::Online)});
        if (server.cloud && server.monthly_budget > 0.0) {
            now.levels.push_back({"provider", server.name, server.name, true, month, true, usage_->server_cost(server.name),
                                  server.monthly_budget, usage_->budget_refused(UsageStore::Budget::Server, server.name, server.monthly_budget)});
        }
    }
    now.failed_requests = model_failures_.load();
    if (certificate_) {
        const auto certificate = certificate_->state();
        now.certificate_ends = certificate.ends_at;
        now.certificate_lasts = certificate.ends_at - certificate.starts_at;
    }
    if (audit_forwarder_ && audit_forwarder_->settings().enabled) {
        const auto status = audit_forwarder_->status();
        now.audit_forwarded = true;
        if (status.failing_since) {
            const auto lasted = std::chrono::steady_clock::now() - *status.failing_since;
            now.audit_failing = std::max<int64_t>(1, std::chrono::duration_cast<std::chrono::seconds>(lasted).count());
        } else if (status.last_success > 0) {
            now.audit_failing = 0;
        }
    }
    return now;
}

void SnapLLMServer::handle_alerts_get(const httplib::Request&, httplib::Response& res) {
    json webhooks = json::array();
    for (const auto& [webhook, delivery] : alerts_->list()) webhooks.push_back(webhook_json(webhook, delivery));
    json recent = json::array();
    for (const auto& alert : alerts_->recent()) {
        recent.push_back({{"id", alert.id}, {"type", alert.type}, {"time", alert.time}, {"message", alert.message}});
    }
    send_json(res, dump({{"status", "success"},
                         {"warn_at_percent", alerts_->warn_at_percent()},
                         {"webhooks", webhooks},
                         {"recent", recent},
                         {"problem", alerts_->problem().empty() ? json(nullptr) : json(alerts_->problem())},
                         {"https_supported", RemoteServers::https_supported()}}));
}

void SnapLLMServer::handle_alerts_save(const httplib::Request& req, httplib::Response& res) {
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object() || !body.contains("warn_at_percent") || !body["warn_at_percent"].is_number_unsigned() ||
        body["warn_at_percent"].get<uint64_t>() > 100) {
        return send_error(res, "'warn_at_percent' must be a whole number from 1 to 100");
    }
    std::string error;
    if (!alerts_->set_warn_at_percent(body["warn_at_percent"].get<int>(), error)) return send_error(res, error);
    send_json(res, dump({{"status", "success"}, {"warn_at_percent", alerts_->warn_at_percent()}}));
}

void SnapLLMServer::handle_webhook_save(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    std::lock_guard<std::mutex> lock(access_changes_);
    alerts::Webhook webhook;
    webhook.topics.assign(std::begin(alerts::kTopics), std::end(alerts::kTopics));
    if (!id.empty()) {
        const auto known = alerts_->get(id);
        if (!known) return send_error(res, "Webhook not found", "not_found", 404);
        webhook = *known;
    }
    const std::string secret = webhook.secret;
    bool new_secret = false;
    std::string error;
    if (!read_webhook(json::parse(req.body, nullptr, false), webhook, new_secret, error)) return send_error(res, error);
    const auto saved = alerts_->save(webhook, new_secret, error);
    if (!saved) return send_error(res, error);
    json reply = {{"status", "success"}, {"webhook", webhook_json(*saved, {})}};
    if (saved->secret != secret && !saved->secret.empty()) reply["signing_secret"] = saved->secret;  // Only now
    send_json(res, dump(reply), id.empty() ? 201 : 200);
}

void SnapLLMServer::handle_webhook_test(const httplib::Request&, httplib::Response& res, const std::string& id) {
    const auto webhook = alerts_->get(id);
    if (!webhook) return send_error(res, "Webhook not found", "not_found", 404);
    const std::string problem = alerts_->test(*webhook);
    send_json(res, dump({{"status", "success"}, {"problem", problem.empty() ? json(nullptr) : json(problem)}}));
}

void SnapLLMServer::handle_webhook_delete(const httplib::Request&, httplib::Response& res, const std::string& id) {
    std::lock_guard<std::mutex> lock(access_changes_);
    std::string error;
    const auto webhook = alerts_->get(id);
    if (!alerts_->remove(id, error)) {
        return error.empty() ? send_error(res, "Webhook not found", "not_found", 404)
                             : send_error(res, error, "server_error", 500);
    }
    send_json(res, dump({{"status", "success"}, {"id", id}, {"name", webhook ? webhook->name : ""}}));
}

}  // namespace snapllm
