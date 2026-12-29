#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/server.h"

#include "snapllm/remote_address.h"

#include "nlohmann/json.hpp"

#include <algorithm>

namespace snapllm {
namespace {

using json = nlohmann::json;
using traces::Active;
using traces::Span;

std::string dump(const json& payload) {
    return payload.dump(-1, ' ', false, json::error_handler_t::replace);
}

json settings_json(const traces::Settings& settings) {
    json names = json::array();
    for (const auto& header : settings.headers) names.push_back(header.first);
    return {{"enabled", settings.enabled}, {"url", settings.url}, {"percent", settings.percent}, {"headers", std::move(names)},
            {"headers_unreadable", settings.headers.empty() && !settings.unreadable_headers.empty()}};
}

/// Changes only what the request has.
bool read_settings(const json& body, traces::Settings& settings, std::string& error) {
    if (!body.is_object()) {
        error = "Request body must be a JSON object";
        return false;
    }
    const std::string old_place = alerts::shown_address(settings.url);
    for (const auto& [field, value] : body.items()) {
        if (field == "enabled" && value.is_boolean()) {
            settings.enabled = value.get<bool>();
        } else if (field == "url" && value.is_string()) {
            settings.url = value.get<std::string>();
        } else if (field == "percent" && value.is_number_integer() && value >= 1 && value <= 100) {
            settings.percent = value.get<int>();
        } else if (field == "headers" && value.is_object()) {
            settings.headers.clear();
            settings.unreadable_headers.clear();
            for (const auto& [name, text] : value.items()) {
                if (!text.is_string()) {
                    error = "The values in 'headers' must be texts";
                    return false;
                }
                settings.headers[name] = text.get<std::string>();
            }
        } else if (field == "enabled" || field == "url" || field == "percent" || field == "headers") {
            error = "'" + field + "' must be " + (field == "enabled" ? "a boolean" : field == "url" ? "a string"
                : field == "percent" ? "a whole number from 1 to 100" : "an object");
            return false;
        } else {
            error = "Unknown field '" + field.substr(0, 100) + "'";
            return false;
        }
    }
    // Otherwise a key could be sent to a stranger by changing the address
    if ((!settings.headers.empty() || !settings.unreadable_headers.empty()) && !body.contains("headers") &&
        alerts::shown_address(settings.url) != old_place) {
        error = "Enter the headers again, because the address has changed";
        return false;
    }
    return true;
}

const char* operation_of(std::string_view path) {
    if (path == "/v1/images/generations" || path == "/api/v1/diffusion/generate") return "image_generation";
    if (path == "/v1/audio/transcriptions") return "transcription";
    if (path == "/v1/audio/speech") return "speech";
    if (path == "/api/v1/generate" || path == "/api/v1/generate/batch") return "text_completion";
    return "chat";
}

void add_usage(json& attributes, uint64_t input, uint64_t cached, uint64_t output, double cost) {
    if (input > 0) attributes["gen_ai.usage.input_tokens"] = input;
    if (cached > 0) attributes["gen_ai.usage.cache_read.input_tokens"] = cached;
    if (output > 0) attributes["gen_ai.usage.output_tokens"] = output;
    if (cost > 0.0) attributes["snapllm.cost"] = cost;
}
}  // namespace

// ============================================================================
// Recording
// ============================================================================

void SnapLLMServer::begin_trace(const httplib::Request& req, const httplib::Response& res, const Caller& caller) {
    // Only of known callers, so that nobody else can add to the traces of others
    auto& current = traces::active();
    current = traces_->begin(req.get_header_value("traceparent"));
    if (!current) return;
    current->operation = operation_of(req.path);
    std::string route = metrics::endpoint_label(req.path);
    if (route.back() == '}') route += req.path.substr(req.path.rfind('/'));  // Such as "/search". Access has checked it
    Span& span = current->trace.request;
    span.name = req.method + " " + route;
    span.kind = traces::Kind::Server;
    span.start = req.start_time_;
    span.attributes = {{"http.request.method", req.method}, {"http.route", route}, {"url.path", route}, {"url.scheme", "http"},
                       {"snapllm.request.id", res.get_header_value("X-Request-Id")}, {"snapllm.api_key.id", caller.key_id}};
    if (!caller.limits.team.empty()) span.attributes["snapllm.team.id"] = caller.limits.team;
}

void SnapLLMServer::end_trace(httplib::Response& res) {
    auto& current = traces::active();
    if (!current) return;
    Span& span = current->trace.request;
    span.attributes["http.response.status_code"] = res.status;
    if (res.status >= 500) {
        span.failed = true;
        span.attributes["error.type"] = std::to_string(res.status);
    }
    const auto finish = [this] {
        auto& active = traces::active();
        if (!active) return;
        Span& request = active->trace.request;
        request.end = std::chrono::steady_clock::now();
        if (active->streams && !active->trace.models.empty()) {
            // The client has the reply by then. The server may go on, for example to shorten the conversation
            const Span& last = active->trace.models.back();
            request.end = last.end;
            if (last.failed) {
                request.failed = true;
                request.attributes["error.type"] = last.attributes.value("error.type", "_OTHER");
            }
        }
        if (active->sampled) traces_->add(std::move(active->trace));
        active.reset();
    };
    if (!res.content_provider_) return finish();
    current->streams = true;
    // The reply is written later on this thread, and the library calls this when it is done with it
    res.content_provider_resource_releaser_ =
        [finish, before = std::move(res.content_provider_resource_releaser_)](bool success) {
            if (before) before(success);
            finish();
        };
}

std::string SnapLLMServer::trace_model_started() {
    auto& current = traces::active();
    if (!current) return {};
    current->tried_models = true;
    return current->current = traces::new_span_id();
}

void SnapLLMServer::trace_model_ended(const std::string& id, const Attempt& attempt, const std::string& model, bool remote,
                                      std::chrono::steady_clock::time_point start,
                                      std::optional<std::chrono::steady_clock::time_point> first_word,
                                      const ChatStats& stats) {
    auto& current = traces::active();
    if (!current || id.empty()) return;
    current->current.clear();
    if (!current->sampled || current->trace.models.size() >= Active::kMaxModels) return;
    Span span;
    span.id = id;
    span.name = std::string(attempt.operation) + " " + model;
    span.kind = remote ? traces::Kind::Client : traces::Kind::Internal;
    span.start = start;
    span.end = std::chrono::steady_clock::now();
    json& about = span.attributes;
    about["gen_ai.operation.name"] = attempt.operation;
    about["gen_ai.request.model"] = model;
    about["gen_ai.provider.name"] = "snapllm";
    if (const auto entry = remote ? remote_->server_of(model) : std::nullopt) {
        std::string ignored;
        about["snapllm.server.name"] = entry->server.name;
        if (const auto url = parse_server_url(entry->server.url, ignored)) {
            about["gen_ai.provider.name"] = traces::provider_of(url->host);
            about["server.address"] = url->host;
            about["server.port"] = url->port;
        }
    }
    if (stats.from_cache) about["gen_ai.response.cached"] = true;
    else add_usage(about, stats.prompt_tokens, stats.reused_tokens, stats.generated_tokens, stats.cost);
    if (current->streams) {
        about["gen_ai.request.stream"] = true;
        if (first_word) about["gen_ai.response.time_to_first_chunk"] = std::chrono::duration<double>(*first_word - start).count();
    }
    if (stats.error.empty()) {
        if (stats.hit_length_limit) about["gen_ai.response.finish_reasons"] = json::array({"length"});
    } else {
        // Not the message: the one of a provider can quote the prompt
        span.failed = true;
        about["error.type"] = stats.refused_by_rule ? "guardrail" : std::to_string(stats.error_status);
    }
    current->trace.models.push_back(std::move(span));
}

void SnapLLMServer::trace_usage(const std::string& model, const UsageAmount& amount) {
    auto& current = traces::active();
    if (!current || !current->sampled || current->tried_models || current->trace.models.size() >= Active::kMaxModels) return;
    Span span;
    span.id = traces::new_span_id();
    span.name = current->operation + " " + model;
    span.end = std::chrono::steady_clock::now();
    span.start = span.end - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                std::chrono::duration<double, std::milli>(std::max(0.0, amount.latency_ms)));
    span.attributes = {{"gen_ai.operation.name", current->operation}, {"gen_ai.request.model", model},
                       {"gen_ai.provider.name", "snapllm"}};
    add_usage(span.attributes, amount.input_tokens, amount.cached_tokens, amount.output_tokens, amount.cost);
    current->trace.models.push_back(std::move(span));
}

// ============================================================================
// Settings
// ============================================================================

void SnapLLMServer::handle_traces_get(const httplib::Request&, httplib::Response& res) {
    const auto settings = traces_->settings();
    const auto status = traces_->status();
    json reply = settings_json(settings);
    reply["status"] = "success";
    reply["sends_to"] = settings.url.empty() ? json(nullptr) : json(traces::endpoint(settings.url));
    reply["last_success"] = status.last_success > 0 ? json(status.last_success) : json(nullptr);
    std::string problem = traces_->problem();
    if (problem.empty() && !settings.unreadable_headers.empty()) problem = "The headers cannot be decrypted. Enter them again";
    if (problem.empty()) problem = status.problem;
    reply["problem"] = problem.empty() ? json(nullptr) : json(problem);
    reply["waiting"] = status.waiting;
    reply["sent"] = status.sent;
    reply["dropped"] = status.dropped;
    reply["https_supported"] = RemoteServers::https_supported();
    send_json(res, dump(reply));
}

void SnapLLMServer::handle_traces_save(const httplib::Request& req, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(access_changes_);
    auto settings = traces_->settings();
    std::string error;
    if (!read_settings(json::parse(req.body, nullptr, false), settings, error) ||
        !traces_->save(settings, error)) return send_error(res, error);
    json reply = settings_json(settings);
    reply["status"] = "success";
    send_json(res, dump(reply));
}

void SnapLLMServer::handle_traces_test(const httplib::Request&, httplib::Response& res) {
    const std::string problem = traces_->problem().empty() ? traces_->test() : traces_->problem();
    send_json(res, dump({{"status", "success"}, {"problem", problem.empty() ? json(nullptr) : json(problem)}}));
}

}  // namespace snapllm
