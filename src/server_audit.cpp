#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/server.h"

#include "snapllm/version.h"

#include "nlohmann/json.hpp"

#include <algorithm>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace snapllm {
namespace {

using json = nlohmann::json;
using audit_forward::Settings;

constexpr auto kLongestFlush = std::chrono::seconds(5);

std::string dump(const json& payload) { return payload.dump(-1, ' ', false, json::error_handler_t::replace); }

std::string computer_name() {
    char name[256] = {};
    return gethostname(name, sizeof(name) - 1) == 0 && name[0] != '\0' ? name : "snapllm";
}

json settings_json(const Settings& settings) {
    json names = json::array();
    for (const auto& header : settings.headers) names.push_back(header.first);
    const std::string address = audit_forward::endpoint(settings);
    return {{"enabled", settings.enabled}, {"format", audit_forward::format_name(settings.format)}, {"url", settings.url},
            {"headers", std::move(names)}, {"headers_unreadable", settings.headers.empty() && !settings.unreadable_headers.empty()},
            {"sends_to", address.empty() ? json(nullptr) : json(address)}};
}

/// Changes only what the request has. Returns what is wrong, or an empty text.
std::string read_settings(const json& body, Settings& settings) {
    if (!body.is_object()) return "Request body must be a JSON object";
    const std::string old_place = alerts::shown_address(settings.url);
    for (const auto& [field, value] : body.items()) {
        if (field == "enabled") {
            if (!value.is_boolean()) return "'enabled' must be a boolean";
            settings.enabled = value.get<bool>();
        } else if (field == "url") {
            if (!value.is_string()) return "'url' must be a string";
            settings.url = value.get<std::string>();
        } else if (field == "format") {
            const auto format = value.is_string() ? audit_forward::parse_format(value.get<std::string>()) : std::nullopt;
            if (!format) return "'format' must be opentelemetry, splunk, elasticsearch or json";
            settings.format = *format;
        } else if (field == "headers") {
            const std::string error = traces::change_headers(value, settings.headers, settings.unreadable_headers);
            if (!error.empty()) return error;
        } else {
            return "Unknown field '" + field.substr(0, 100) + "'";
        }
    }
    // Otherwise a key could be sent to a stranger by changing the address
    if ((!settings.headers.empty() || !settings.unreadable_headers.empty()) && !body.contains("headers") &&
        alerts::shown_address(settings.url) != old_place) return "Enter the headers again, because the address has changed";
    return {};
}

}  // namespace

void SnapLLMServer::start_audit_forwarding(const std::filesystem::path& folder) {
    audit_forwarder_ = std::make_unique<audit_forward::Forwarder>(
        folder / "audit_forwarding.json", folder / "audit_forwarding.state", audit_forward::Source{computer_name(), SNAPLLM_VERSION}, *secrets_,
        std::vector<audit_forward::Forwarder::Log>{{"changes", audit_log_.get()}, {"tools", tool_log_.get()}},
        [this](const std::string& actor) { return caller_name(actor); });
    audit_forwarder_->start();
}

void SnapLLMServer::handle_audit_forwarding_get(const httplib::Request&, httplib::Response& res) {
    const auto settings = audit_forwarder_->settings();
    const auto status = audit_forwarder_->status();
    json reply = settings_json(settings);
    reply["status"] = "success";
    reply["last_success"] = status.last_success > 0 ? json(status.last_success) : json(nullptr);
    std::string problem = audit_forwarder_->problem();
    if (problem.empty() && !settings.unreadable_headers.empty()) problem = "The headers cannot be decrypted. Enter them again";
    if (problem.empty()) problem = status.problem;
    reply["problem"] = problem.empty() ? json(nullptr) : json(problem);
    reply["waiting"] = status.waiting;
    reply["sent"] = status.sent;
    reply["lost"] = status.lost;
    reply["https_supported"] = RemoteServers::https_supported();
    send_json(res, dump(reply));
}

void SnapLLMServer::handle_audit_forwarding_save(const httplib::Request& req, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(audit_forwarding_changes_);
    const auto before = audit_forwarder_->settings();
    auto settings = before;
    std::string error = read_settings(json::parse(req.body, nullptr, false), settings);
    if (error.empty()) error = audit_forwarder_->problem().empty() ? audit_forward::check(settings) : audit_forwarder_->problem();
    if (!error.empty()) return send_error(res, error);
    // Other headers can be another tenant, or a token that does not work
    const bool same_headers = settings.headers == before.headers && settings.unreadable_headers == before.unreadable_headers;
    if (before.enabled && (!settings.enabled || !settings.same_place(before) || !same_headers)) {
        // The old place must get to know that nothing more comes, also from somebody who wants to hide something
        audit_log_->add({{}, "audit_forwarding.end", !settings.enabled ? "turned off" : same_headers || !settings.same_place(before) ? "now to " + alerts::shown_address(settings.url) : "headers changed",
                         caller_id(), client_of(req).text, res.get_header_value("X-Request-Id"), 200});
        audit_forwarder_->flush(kLongestFlush);
    }
    if (!audit_forwarder_->save(settings, error)) return send_error(res, error, "server_error", 500);
    json reply = settings_json(settings);
    reply["status"] = "success";
    send_json(res, dump(reply));
}

void SnapLLMServer::handle_audit_forwarding_test(const httplib::Request& req, httplib::Response& res) {
    const std::string problem = !audit_forwarder_->problem().empty() ? audit_forwarder_->problem()
        : audit_forwarder_->test({audit_time(), "audit_forwarding.test", "", caller_id(), client_of(req).text,
                                  res.get_header_value("X-Request-Id"), 200});
    send_json(res, dump({{"status", "success"}, {"problem", problem.empty() ? json(nullptr) : json(problem)}}));
}

}  // namespace snapllm
