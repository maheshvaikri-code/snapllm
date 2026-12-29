/**
 * @file server_scim.cpp
 * @brief Endpoints with which a login provider reports its accounts (SCIM 2.0)
 *
 * They only take access away. The token for them works nowhere else, and API keys do not work here.
 */

#include "http_library.h"

#include "snapllm/json_input.h"
#include "snapllm/server.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <ctime>
#include <string_view>

namespace snapllm {
namespace {

using json = nlohmann::json;

constexpr size_t kMaxScimBytes = 1024 * 1024;
constexpr size_t kMaxResults = 200;

std::string dump(const json& payload) { return payload.dump(-1, ' ', false, json::error_handler_t::replace); }

/// A whole number from a query, or the usual one. Values below `least` count as `least`.
size_t number_of(const httplib::Request& req, const char* name, size_t usual, size_t least) {
    const std::string text = req.get_param_value(name);
    if (text.empty() || text.size() > 9) return usual;
    if (text.front() == '-') return least;
    if (!std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; })) return usual;
    return std::max<size_t>(std::stoul(text), least);
}

}  // namespace

bool SnapLLMServer::is_scim(const httplib::Request& req) { return req.path.rfind(std::string(kScimPath) + "/", 0) == 0; }

void SnapLLMServer::handle_scim(const httplib::Request& req, httplib::Response& res) {
    const auto reply = [&](int status, const json& content) {
        res.status = status;
        res.set_content(dump(content), scim::kContentType);
    };
    const auto fail = [&](int status, const std::string& detail, const std::string& type = {}) {
        reply(status, scim::error_json(status, detail, type));
    };
    if (!authorize_request(req, res, false)) return;    // Only the addresses
    res.set_header("Cache-Control", "no-store");
    const std::string address = client_of(req).text;
    const std::string authorization = req.get_header_value("Authorization");
    const size_t space = authorization.find(' ');
    const bool bearer = space == 6 && scim::same_name(authorization.substr(0, 6), "Bearer");
    if (!bearer || !sign_on_->is_scim_token(authorization.substr(space + 1))) {
        if (!authorization.empty() && count_wrong_key(address, req, res)) return fail(429, "Too many wrong tokens");
        res.set_header("WWW-Authenticate", "Bearer");
        return fail(401, "The token is missing or wrong. A new one can be made on the Single Sign-On page of SnapLLM");
    }
    scim_used_ = static_cast<int64_t>(std::time(nullptr));

    if (req.body.size() > kMaxScimBytes) return fail(413, "The request is too large");
    const std::string base = sign_on_->settings().public_url + kScimPath;
    const std::string path = req.path.substr(std::string(kScimPath).size());
    const std::string& method = req.method;
    const bool reads = method == "GET" || method == "HEAD";

    if (path == "/ServiceProviderConfig" || path == "/ResourceTypes" || path == "/Schemas") {
        if (!reads) return fail(405, "This can only be read");
        return reply(200, scim::about_json(std::string_view(path).substr(1), base));
    }
    if (path == "/ResourceTypes/User" || path.rfind("/Schemas/", 0) == 0) {
        if (!reads) return fail(405, "This can only be read");
        const json one = scim::about_json(path[1] == 'R' ? "ResourceTypes" : "Schemas", base)["Resources"][0];
        return path == "/ResourceTypes/User" || path.substr(9) == one["id"].get<std::string>() ? reply(200, one) : fail(404, "Not found");
    }
    if (path == "/Groups" || path.rfind("/Groups/", 0) == 0) {
        // Providers ask for them in their test, also if they do not send any
        if (reads && path == "/Groups") return reply(200, scim::list_json(json::array(), 0, 1));
        return fail(reads ? 404 : 501, "SnapLLM takes groups from the sign-in and not from here. Switch off sending groups");
    }

    constexpr std::string_view kUser = "/Users/";
    if (path == "/Users" && reads) {
        std::function<bool(const scim::User&)> fits = [](const scim::User&) { return true; };
        if (req.has_param("filter")) {
            const auto filter = scim::read_filter(req.get_param_value("filter"));
            if (!filter) return fail(400, "Filters can compare id, userName, externalId, displayName, emails and active with eq, joined with and", "invalidFilter");
            fits = *filter;
        }
        const size_t start = number_of(req, "startIndex", 1, 1);
        const size_t count = std::min(number_of(req, "count", 100, 0), kMaxResults);
        json users = json::array();
        size_t total = 0;
        for (const auto& account : sign_on_->accounts()) {  // In the order in which they were added
            if (!fits(account)) continue;
            if (++total >= start && users.size() < count) users.push_back(scim::user_json(account, base));
        }
        return reply(200, scim::list_json(std::move(users), total, start));
    }
    const std::string id = path.rfind(kUser, 0) == 0 ? path.substr(kUser.size()) : std::string();
    if (id.empty() && !(path == "/Users" && method == "POST")) return fail(404, "Not found");
    if (reads) {
        for (const auto& account : sign_on_->accounts()) {
            if (account.id == id) return reply(200, scim::user_json(account, base));
        }
        return fail(404, "User not found");
    }

    json body;
    if (method != "DELETE") {
        body = parse_json_input(req.body);
        if (!body.is_object()) return fail(400, "The request must be a JSON object", "invalidSyntax");
    }
    // Together with other changes of who has access
    std::lock_guard<std::mutex> lock(access_changes_);
    sign_on::SignOn::AccountChange change;
    if (method == "POST" && id.empty()) {
        scim::User account;
        if (const auto problem = scim::read_user(body, account); !problem.empty()) return fail(400, problem, "invalidValue");
        change = sign_on_->add_account(std::move(account));
    } else if (method == "PUT") {
        change = sign_on_->change_account(id, [&](scim::User& account) { return scim::read_user(body, account); });
    } else if (method == "PATCH") {
        change = sign_on_->change_account(id, [&](scim::User& account) { return scim::patch_user(body, account); });
    } else if (method == "DELETE") {
        change = sign_on_->remove_account(id);
    } else {
        return fail(405, "Not possible for users");
    }
    if (!change.error.empty()) return fail(change.status, change.error, change.error_type);

    const std::string request_id = res.get_header_value("X-Request-Id");
    for (const auto& person : change.stopped) audit_log_->add({{}, "scim.access_ended", person, kScimActor, address, request_id, change.status});
    for (const auto& person : change.restored) audit_log_->add({{}, "scim.access_restored", person, kScimActor, address, request_id, change.status});
    if (change.status == 204) {
        res.status = 204;
        return;
    }
    if (change.status == 201) res.set_header("Location", base + "/Users/" + change.account.id);
    reply(change.status, scim::user_json(change.account, base));
}

void SnapLLMServer::handle_scim_start(const httplib::Request&, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(access_changes_);
    std::string error;
    const std::string token = sign_on_->start_scim(error);
    if (token.empty()) return send_error(res, error);
    scim_used_ = 0;  // The provider does not have this one yet
    res.set_header("Cache-Control", "no-store");
    send_json(res, dump({{"status", "success"}, {"token", token}, {"url", sign_on_->settings().public_url + kScimPath}}), 201);
}

void SnapLLMServer::handle_scim_stop(const httplib::Request&, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(access_changes_);
    std::string error;
    if (!sign_on_->stop_scim(error)) return send_error(res, error, "server_error", 500);
    scim_used_ = 0;
    send_json(res, dump({{"status", "success"}}));
}

}  // namespace snapllm
