/**
 * @file server_tools.cpp
 * @brief Endpoints for tools of other servers, and /mcp for programs that use them
 *
 * SnapLLM never uses a tool by itself. A program or a person decides about each call.
 */

#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/server.h"
#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

#include <algorithm>

namespace snapllm {
namespace {

using json = nlohmann::json;

/// Calls can take a minute, and each one keeps a thread busy.
constexpr size_t kMaxCallsPerKey = 8;
constexpr size_t kMaxCalls = 32;

std::string dump(const json& payload) { return payload.dump(-1, ' ', false, json::error_handler_t::replace); }

/// Everything except the API key.
json tool_server_json(const ToolServers::Entry& entry) {
    using State = ToolServers::State;
    using ToolState = ToolServers::Shown::State;
    static constexpr const char* kToolStates[] = {"new", "allowed", "changed", "missing", "unusable"};
    const auto described = [](const mcp::Tool& tool) { return json{{"description", tool.description}, {"parameters", tool.parameters}}; };
    json tools = json::array();
    for (const auto& shown : entry.tools) {
        const std::string name = mcp::shown_name(entry.server.name, shown.tool.name);
        tools.push_back({{"name", shown.tool.name},
                         {"shown_name", shown.state == ToolState::Unusable ? json() : json(name)},
                         {"description", shown.tool.description},
                         {"parameters", shown.tool.parameters},
                         {"state", kToolStates[static_cast<size_t>(shown.state)]},
                         {"problem", shown.problem.empty() ? json() : json(shown.problem)},
                         {"fingerprint", shown.fingerprint},
                         {"allowed_before", shown.allowed ? described(*shown.allowed) : json()}});
    }
    return {{"name", entry.server.name}, {"url", entry.server.url}, {"enabled", entry.server.enabled},
            {"internet", entry.server.internet}, {"has_api_key", entry.server.has_api_key()},
            {"state", !entry.server.enabled ? "off" : entry.state == State::Online ? "online" : entry.state == State::Offline ? "offline" : "unknown"},
            {"error", entry.error.empty() ? json() : json(entry.error)}, {"tools", std::move(tools)}};
}

guardrails::Place place_of_url(const std::string& url, bool internet) {
    if (internet) return guardrails::Place::Cloud;
    const size_t start = url.find("://") + 3;
    const std::string rest = url.substr(start, url.find('/', start) - start);
    const std::string host = rest.front() == '[' ? rest.substr(1, rest.find(']') - 1) : rest.substr(0, rest.find(':'));
    return security::is_loopback_host(host) ? guardrails::Place::Here : guardrails::Place::Server;
}

}  // namespace

std::vector<ToolServers::Usable> SnapLLMServer::tools_for(const Caller& caller) const {
    auto tools = tools_->usable();
    tools.erase(std::remove_if(tools.begin(), tools.end(), [&](const auto& tool) { return !caller.may_use_tools_of(tool.server); }),
                tools.end());
    return tools;
}

ToolServers::Outcome SnapLLMServer::use_tool(const Caller& caller, const std::string& name, const std::string& arguments,
                                             const httplib::Request& req, httplib::Response& res) {
    ToolServers::Outcome outcome;
    const auto finish = [&](int status, const std::string& error) {
        outcome.error = error;
        outcome.status = status;
        return outcome;
    };
    const auto tool = tools_->find(name);
    // Whoever may not use a tool does not learn that it exists
    if (!tool || !caller.may_use_tools_of(tool->server)) {
        const std::string problem = caller.team_problem();
        return problem.empty() ? finish(404, "There is no tool '" + name.substr(0, 100) + "' that this account may use") : finish(403, problem);
    }
    const auto record = [&](int status) {
        audit_log_->add({{}, "tool.call", name, caller.key_id, req.remote_addr, res.get_header_value("X-Request-Id"), status});
    };
    if (caller.role != Role::Admin) {
        if (const auto refusal = usage_->admit(caller)) {
            res.set_header("Retry-After", std::to_string(refusal->retry_after));
            record(429);
            return finish(429, refusal->message);
        }
    }
    std::string sent = arguments;
    const auto servers = tools_->list();
    const auto entry = std::find_if(servers.begin(), servers.end(), [&](const auto& one) { return one.server.name == tool->server; });
    if (entry == servers.end()) return finish(404, "The tool server was just removed");
    auto check = guardrails_->check({arguments});
    const auto allowed = check.look(place_of_url(entry->server.url, entry->server.internet));
    if (!allowed.refusal.empty()) {
        record(allowed.status);
        return finish(allowed.status, allowed.refusal);
    }
    if (allowed.texts) sent = allowed.texts->front();
    const json input = json::parse(sent, nullptr, false);
    if (!input.is_object()) {
        record(400);
        return finish(400, "The guardrails removed a part without which the tool cannot be used");
    }

    struct Place {                      // Also if something throws
        SnapLLMServer& server;
        const std::string& key;
        bool taken = false;
        ~Place() {
            if (!taken) return;
            std::lock_guard<std::mutex> lock(server.tool_calls_mutex_);
            if (--server.tool_calls_[key] == 0) server.tool_calls_.erase(key);
        }
    } place{*this, caller.key_id};
    {
        std::lock_guard<std::mutex> lock(tool_calls_mutex_);
        size_t all = 0;
        for (const auto& [key, count] : tool_calls_) all += count;
        const auto own = tool_calls_.find(caller.key_id);
        if (all < kMaxCalls && (own == tool_calls_.end() || own->second < kMaxCallsPerKey)) {
            ++tool_calls_[caller.key_id];
            place.taken = true;
        }
    }
    if (!place.taken) {
        res.set_header("Retry-After", "2");
        record(429);
        return finish(429, "Too many tools are running at the same time. Try again in a moment");
    }
    outcome = tools_->call(*tool, input, caller.key_id);
    record(outcome.error.empty() ? 200 : outcome.status);
    return outcome;
}

// =============================================================================
// For programs
// =============================================================================

void SnapLLMServer::handle_mcp(const httplib::Request& req, httplib::Response& res) {
    json id;
    mcp::Problem problem;
    const auto request = mcp::read_request(req.body, [&](const char* name) { return req.get_header_value(name); }, id, problem);
    const auto refuse = [&] { send_json(res, dump(mcp::error_reply(id, problem)), problem.status); };
    if (!request) return refuse();
    if (request->id.is_null()) {        // Nothing that it could say changes anything here
        res.status = 202;
        return;
    }
    const Caller caller = identify(req);
    const auto answer = [&](json result) {
        if (request->new_version) result["resultType"] = "complete";
        send_json(res, dump(mcp::reply(id, std::move(result))));
    };
    if (request->method == "initialize") return answer(mcp::greeting(request->params));
    if (request->method == "server/discover") return answer(mcp::discovery());
    if (request->method == "ping" && !request->new_version) return answer(json::object());
    if (request->method == "tools/list") {
        json tools = json::array();
        for (const auto& [name, server, tool] : tools_for(caller)) {
            tools.push_back({{"name", name}, {"description", tool.description}, {"inputSchema", tool.parameters}});
        }
        json result = {{"tools", std::move(tools)}};
        if (request->new_version) result.update({{"ttlMs", 60000}, {"cacheScope", "private"}});
        return answer(std::move(result));
    }
    if (request->method != "tools/call") {
        problem = {request->new_version ? 404 : 200, -32601, "There is no method '" + request->method.substr(0, 100) + "' here"};
        return refuse();
    }
    const json name = request->params.value("name", json());
    const json arguments = request->params.value("arguments", json::object());
    if (!name.is_string() || !arguments.is_object()) {
        problem = {request->new_version ? 400 : 200, -32602, "'name' must be a string and 'arguments' an object"};
        return refuse();
    }
    auto outcome = use_tool(caller, name.get<std::string>(), dump(arguments), req, res);
    if (outcome.error.empty()) return answer(std::move(outcome.result));
    if (outcome.status == 404 || outcome.status == 429) {
        problem = {outcome.status == 429 ? 429 : 200, outcome.status == 429 ? -32000 : -32602, outcome.error};
        return refuse();
    }
    answer(mcp::failed_result(outcome.error));  // The model can tell the user, or do something else
}

void SnapLLMServer::handle_tools_list(const httplib::Request& req, httplib::Response& res) {
    json tools = json::array();
    for (const auto& [name, server, tool] : tools_for(identify(req))) {
        tools.push_back({{"name", name}, {"server", server}, {"description", tool.description}, {"parameters", tool.parameters}});
    }
    send_json(res, dump({{"status", "success"}, {"tools", std::move(tools)}}));
}

void SnapLLMServer::handle_tool_call(const httplib::Request& req, httplib::Response& res) {
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object() || !body.contains("name") || !body["name"].is_string()) return send_error(res, "'name' must be a string");
    const json arguments = body.value("arguments", json::object());
    if (!arguments.is_object()) return send_error(res, "'arguments' must be an object");
    auto outcome = use_tool(identify(req), body["name"].get<std::string>(), dump(arguments), req, res);
    if (!outcome.error.empty()) {
        const int status = outcome.status;
        return send_error(res, outcome.error, status == 404 ? "not_found" : status == 429 ? "rate_limit_error" : status == 403 ? "permission_error"
                                            : status < 500 ? "invalid_request_error" : "tool_server_error", status);
    }
    json result = {{"status", "success"}, {"content", outcome.result["content"]}, {"is_error", outcome.result["isError"]}};
    if (outcome.result.contains("structuredContent")) result["structured_content"] = outcome.result["structuredContent"];
    send_json(res, dump(result));
}

// =============================================================================
// Settings
// =============================================================================

void SnapLLMServer::handle_tool_servers_list(const httplib::Request&, httplib::Response& res) {
    json servers = json::array();
    for (const auto& entry : tools_->list()) servers.push_back(tool_server_json(entry));
    send_json(res, dump({{"status", "success"}, {"tool_servers", std::move(servers)}, {"https_supported", RemoteServers::https_supported()}}));
}

void SnapLLMServer::handle_tool_server_save(const httplib::Request& req, httplib::Response& res) {
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object()) return send_error(res, "Request body must be a JSON object");
    const auto has = [&](const char* field) { return body.contains(field) && !body[field].is_null(); };
    for (const char* field : {"name", "url", "api_key", "previous_name"}) {
        const bool needed = field == std::string("name") || field == std::string("url");
        if (needed ? !has(field) || !body[field].is_string() : has(field) && !body[field].is_string()) {
            return send_error(res, "'" + std::string(field) + "' must be a string");
        }
    }
    for (const char* field : {"enabled", "internet"}) {
        if (has(field) && !body[field].is_boolean()) return send_error(res, "'" + std::string(field) + "' must be a boolean");
    }
    ToolServer server;
    server.name = body["name"].get<std::string>();
    server.url = body["url"].get<std::string>();
    server.enabled = !has("enabled") || body["enabled"].get<bool>();
    server.internet = has("internet") && body["internet"].get<bool>();
    std::optional<std::string> api_key;
    if (has("api_key")) api_key = body["api_key"].get<std::string>();
    std::string error;
    if (!tools_->save(server, api_key, has("previous_name") ? body["previous_name"].get<std::string>() : "", error)) {
        return send_error(res, error);
    }
    handle_tool_server_check(req, res, server.name);
}

void SnapLLMServer::handle_tool_server_check(const httplib::Request&, httplib::Response& res, const std::string& name) {
    if (tools_->check(name)) {
        for (const auto& entry : tools_->list()) {
            if (entry.server.name == name) return send_json(res, dump({{"status", "success"}, {"tool_server", tool_server_json(entry)}}));
        }
    }
    send_error(res, "Tool server not found", "not_found", 404);
}

void SnapLLMServer::handle_tool_server_choose(const httplib::Request& req, httplib::Response& res, const std::string& name) {
    const json body = json::parse(req.body, nullptr, false);
    const json allow = body.is_object() ? body.value("allow", json::object()) : json();
    const json forbid = body.is_object() ? body.value("forbid", json::array()) : json();
    const auto is_text = [](const json& value) { return value.is_string(); };
    if (!allow.is_object() || !std::all_of(allow.begin(), allow.end(), is_text) || !forbid.is_array() ||
        !std::all_of(forbid.begin(), forbid.end(), is_text)) {
        return send_error(res, "'allow' must have a fingerprint for each name of a tool, and 'forbid' must be a list of names");
    }
    std::string error;
    if (!tools_->choose(name, allow.get<std::map<std::string, std::string>>(), forbid.get<std::vector<std::string>>(), error)) {
        if (error.empty()) return send_error(res, "Tool server not found", "not_found", 404);
        return send_error(res, error, "invalid_request_error", 409);
    }
    for (const auto& entry : tools_->list()) {
        if (entry.server.name == name) return send_json(res, dump({{"status", "success"}, {"tool_server", tool_server_json(entry)}}));
    }
    send_error(res, "Tool server not found", "not_found", 404);
}

void SnapLLMServer::handle_tool_server_delete(const httplib::Request&, httplib::Response& res, const std::string& name) {
    std::string error;
    if (!tools_->remove(name, error)) {
        if (error.empty()) return send_error(res, "Tool server not found", "not_found", 404);
        return send_error(res, error, "server_error", 500);
    }
    send_json(res, dump({{"status", "success"}, {"name", name}}));
}

}  // namespace snapllm
