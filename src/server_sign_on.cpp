/**
 * @file server_sign_on.cpp
 * @brief Endpoints for signing in with a company account
 */

#include "http_library.h"

#include "snapllm/server.h"

#include "limits_json.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <iostream>

namespace snapllm {
namespace {

using json = nlohmann::json;

std::string dump(const json& payload) {
    return payload.dump(-1, ' ', false, json::error_handler_t::replace);
}

/// Browsers accept "__Host-" only over https, and then no other site can set the cookie.
std::string cookie_name(const sign_on::Settings& settings, const char* name) {
    return (settings.https() ? "__Host-" : "") + std::string(name);
}
constexpr const char* kSessionCookie = "snapllm_session";
constexpr const char* kStateCookie = "snapllm_sign_in";

/// `same_site` is Strict for the session: other sites cannot use it at all.
void set_cookie(httplib::Response& res, const sign_on::Settings& settings, const char* name,
                const std::string& value, int64_t seconds, const char* same_site) {
    res.set_header("Set-Cookie", cookie_name(settings, name) + "=" + value + "; Path=/; HttpOnly; SameSite=" +
                                     same_site + "; Max-Age=" + std::to_string(seconds) +
                                     (settings.https() ? "; Secure" : ""));
}

/// The web UI turns these words into an explanation. Details are only in the log.
const char* outcome_word(sign_on::SignOn::Outcome outcome) {
    using Outcome = sign_on::SignOn::Outcome;
    switch (outcome) {
        case Outcome::NotAllowed: return "not_allowed";
        case Outcome::Blocked: return "blocked";
        case Outcome::Expired: return "expired";
        default: return "failed";
    }
}

json person_json(const sign_on::Person& person, const UsageStore& usage, const ApiKeyStore& keys) {
    const auto month = usage.this_month(person.id);
    return {{"id", person.id},
            {"name", person.name},
            {"email", person.email},
            {"role", role_name(person.role)},
            {"last_sign_in", person.last_sign_in},
            {"blocked", person.blocked},
            {"deactivated", person.deactivated},
            {"reported", !person.account.empty()},
            {"team", person.team.empty() ? json(nullptr) : json(keys.team_name_of(person.team))},
            {"tokens_this_month", month.tokens()},
            {"cost_this_month", month.cost}};
}

bool read_text(const json& body, const char* field, std::string& value, std::string& error) {
    if (!body.contains(field)) return true;
    if (!body[field].is_string()) {
        error = "'" + std::string(field) + "' must be a string";
        return false;
    }
    value = body[field].get<std::string>();
    return true;
}

/// Changes only the settings that the request has.
bool read_settings(const json& body, sign_on::Settings& settings, std::string& error) {
    if (!read_key_settings(body, settings.name, settings.enabled, settings.limits, error) ||
        !read_text(body, "issuer", settings.issuer, error) ||
        !read_text(body, "client_id", settings.client_id, error) ||
        !read_text(body, "public_url", settings.public_url, error) ||
        !read_text(body, "scopes", settings.scopes, error) ||
        !read_text(body, "groups_claim", settings.groups_claim, error)) return false;
    if (body.contains("session_hours")) {
        const json& hours = body["session_hours"];
        if (!hours.is_number_unsigned() || hours.get<uint64_t>() > sign_on::kMaxSessionHours) {
            error = "'session_hours' must be a whole number from 1 to " + std::to_string(sign_on::kMaxSessionHours);
            return false;
        }
        settings.session_hours = hours.get<int>();
    }
    if (body.contains("personal_key_days")) {
        const json& days = body["personal_key_days"];
        if (!days.is_number_unsigned() || days.get<uint64_t>() > sign_on::kMaxPersonalKeyDays) {
            error = "'personal_key_days' must be a whole number from 0 to " + std::to_string(sign_on::kMaxPersonalKeyDays);
            return false;
        }
        settings.personal_key_days = days.get<int>();
    }
    if (body.contains("allowed")) {
        const json& allowed = body["allowed"];
        if (!allowed.is_array() ||
            !std::all_of(allowed.begin(), allowed.end(), [](const json& entry) { return entry.is_string(); })) {
            error = "'allowed' must be a list of email domains or addresses";
            return false;
        }
        settings.allowed = allowed.get<std::vector<std::string>>();
    }
    if (body.contains("rules")) {
        settings.rules.clear();
        const json& rules = body["rules"];
        for (const auto& rule : rules.is_array() ? rules : json::array({nullptr})) {
            std::string match;
            std::string role;
            std::string team;
            const bool complete = rule.is_object() && read_text(rule, "match", match, error) &&
                                  read_text(rule, "role", role, error) && read_team(rule, team, error);
            const auto parsed = complete ? parse_role(role) : std::nullopt;
            if (!parsed) {
                error = "Each of 'rules' needs 'match' and a 'role': user, viewer, operator or admin";
                return false;
            }
            settings.rules.push_back({match, *parsed, team});
        }
    }
    return true;
}

}  // namespace

std::optional<Caller> SnapLLMServer::signed_in(const httplib::Request& req) const {
    const auto cookies = req.get_header_value("Cookie");
    if (cookies.empty()) return std::nullopt;
    const auto settings = sign_on_->settings();
    if (!settings.enabled) return std::nullopt;
    // Browsers name the site that a change comes from, and only known sites get here
    const bool reads = req.method == "GET" || req.method == "HEAD";
    if (!reads && !req.has_header("Origin")) return std::nullopt;
    return sign_on_->find(sign_on::cookie(cookies, cookie_name(settings, kSessionCookie)));
}

std::string SnapLLMServer::caller_name(const std::string& id) const {
    if (id == kScimActor) return "Login provider (SCIM)";
    const auto person = sign_on_->person(id);
    return person ? person->label() : api_keys_->name_of(id);
}

void SnapLLMServer::handle_auth_methods(const httplib::Request&, httplib::Response& res) {
    const auto settings = sign_on_->settings();
    res.set_header("Cache-Control", "no-store");
    send_json(res, dump({{"status", "success"},
                         {"single_sign_on", settings.enabled ? json{{"name", settings.name}} : json(nullptr)}}));
}

void SnapLLMServer::handle_sign_in(const httplib::Request& req, httplib::Response& res) {
    res.set_header("Cache-Control", "no-store");
    const auto settings = sign_on_->settings();
    // The provider sends the browser back to the public address, and cookies count for
    // one address only. A proxy can hide the difference, so this is tried just once.
    const std::string here = settings.public_url.substr(settings.public_url.find("://") == std::string::npos
                                                            ? 0 : settings.public_url.find("://") + 3);
    if (settings.enabled && req.get_header_value("Host") != here && !req.has_param("moved")) {
        res.set_redirect(settings.public_url + "/api/v1/auth/login?moved=1");
        return;
    }
    const auto start = sign_on_->start();
    if (start.location.empty()) {
        std::cerr << "[Sign-on] " << start.error << std::endl;
        res.set_redirect("/?sign_in=failed");
        return;
    }
    set_cookie(res, settings, kStateCookie, start.state, 600, "Lax");
    res.set_redirect(start.location);
}

void SnapLLMServer::handle_sign_in_callback(const httplib::Request& req, httplib::Response& res) {
    using Outcome = sign_on::SignOn::Outcome;
    res.set_header("Cache-Control", "no-store");
    const auto settings = sign_on_->settings();
    const std::string saved = sign_on::cookie(req.get_header_value("Cookie"), cookie_name(settings, kStateCookie));
    set_cookie(res, settings, kStateCookie, "", 0, "Lax");
    const auto result = sign_on_->finish(req.get_param_value("code"), req.get_param_value("state"),
                                         req.get_param_value("iss"), saved);
    const std::string request_id = res.get_header_value("X-Request-Id");
    if (result.outcome == Outcome::SignedIn) {
        set_cookie(res, settings, kSessionCookie, result.session, int64_t{3600} * settings.session_hours, "Strict");
        audit_log_->add({{}, "sign_in", std::string("role ") + role_name(result.person.role), result.person.id,
                         client_of(req).text, request_id, 200});
        res.set_redirect("/");
        return;
    }
    std::cerr << "[Sign-on] " << request_id << ": " << result.error << std::endl;
    if (result.outcome == Outcome::NotAllowed || result.outcome == Outcome::Blocked) {
        audit_log_->add({{}, "sign_in", result.person.label(), {}, client_of(req).text, request_id, 403});
    }
    res.set_redirect(std::string("/?sign_in=") + outcome_word(result.outcome));
}

void SnapLLMServer::handle_sign_out(const httplib::Request& req, httplib::Response& res) {
    const auto settings = sign_on_->settings();
    sign_on_->sign_out(sign_on::cookie(req.get_header_value("Cookie"), cookie_name(settings, kSessionCookie)));
    set_cookie(res, settings, kSessionCookie, "", 0, "Strict");
    send_json(res, dump({{"status", "success"}}));
}

void SnapLLMServer::handle_sign_on_get(const httplib::Request&, httplib::Response& res) {
    const auto settings = sign_on_->settings();
    json rules = json::array();
    for (const auto& rule : settings.rules) {
        rules.push_back({{"match", rule.match}, {"role", role_name(rule.role)},
                         {"team", rule.team.empty() ? json(nullptr) : json(rule.team)}});
    }
    json result = {{"enabled", settings.enabled},
                   {"name", settings.name},
                   {"issuer", settings.issuer},
                   {"client_id", settings.client_id},
                   {"has_client_secret", settings.has_secret()},
                   {"public_url", settings.public_url},
                   {"scopes", settings.scopes},
                   {"groups_claim", settings.groups_claim},
                   {"allowed", settings.allowed},
                   {"rules", rules},
                   {"session_hours", settings.session_hours},
                   {"personal_key_days", settings.personal_key_days}};
    result.update(limits_json(settings.limits));
    send_json(res, dump({{"status", "success"},
                         {"settings", result},
                         {"configured", !settings.issuer.empty()},
                         {"scim", {{"enabled", sign_on_->scim_enabled()},
                                   {"url", settings.public_url + kScimPath},
                                   {"accounts", sign_on_->accounts().size()},
                                   {"last_request", scim_used_ > 0 ? json(scim_used_.load()) : json(nullptr)}}},
                         {"https_supported", RemoteServers::https_supported()},
                         // Without an admin key, everyone on this computer is an admin
                         {"key_required", !current_api_key().empty()}}));
}

void SnapLLMServer::handle_sign_on_save(const httplib::Request& req, httplib::Response& res) {
    const json body = json::parse(req.body, nullptr, false);
    std::unique_lock<std::mutex> lock(access_changes_);
    auto settings = sign_on_->settings();
    std::string error;
    std::string secret;
    const auto teams_of = [](const sign_on::Settings& from) {
        std::vector<std::string> teams{"", from.limits.team};
        for (const auto& rule : from.rules) teams.push_back(rule.team);
        return teams;
    };
    // A team that is missing already lets nobody use a model. It must not stop an admin from switching sign-on off
    const auto teams_exist = [&, before = teams_of(settings)] {
        const auto teams = teams_of(settings);
        const bool exist = std::all_of(teams.begin(), teams.end(), [&](const std::string& team) {
            return std::find(before.begin(), before.end(), team) != before.end() || api_keys_->team(team);
        });
        if (!exist) error = "There is no such team";
        return exist;
    };
    if (!read_settings(body, settings, error) || !read_text(body, "client_secret", secret, error) || !teams_exist() ||
        !sign_on_->save(settings, body.contains("client_secret") ? std::optional(secret) : std::nullopt, error)) {
        send_error(res, error);
        return;
    }
    lock.unlock();  // The provider can take a while to answer
    const std::string problem = settings.enabled ? sign_on_->check_provider() : "";
    send_json(res, dump({{"status", "success"}, {"problem", problem.empty() ? json(nullptr) : json(problem)}}));
}

void SnapLLMServer::handle_people_list(const httplib::Request&, httplib::Response& res) {
    json people = json::array();
    for (const auto& person : sign_on_->people()) people.push_back(person_json(person, *usage_, *api_keys_));
    send_json(res, dump({{"status", "success"}, {"people", people}}));
}

void SnapLLMServer::handle_person_update(const httplib::Request& req, httplib::Response& res,
                                         const std::string& id) {
    if (!sign_on_->person(id)) {
        send_error(res, "Nobody with this id has signed in", "not_found", 404);
        return;
    }
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object() || !body.contains("blocked") || !body["blocked"].is_boolean()) {
        send_error(res, "'blocked' must be a boolean");
        return;
    }
    std::string error;
    if (!sign_on_->set_blocked(id, body["blocked"].get<bool>(), error)) {
        send_error(res, error, "server_error", 500);
        return;
    }
    send_json(res, dump({{"status", "success"}, {"person", person_json(*sign_on_->person(id), *usage_, *api_keys_)}}));
}

}  // namespace snapllm
