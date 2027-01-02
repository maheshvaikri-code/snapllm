#include "snapllm/metrics.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace snapllm::metrics {
namespace {

constexpr std::string_view kEndpoints[] = {
    "/", "/api", "/health", "/v1/health", "/v1/models", "/v1/chat/completions", "/v1/completions", "/v1/responses", "/v1/embeddings", "/v1/images/generations", "/v1/messages",
    "/v1/rerank", "/v2/rerank", "/v1/audio/transcriptions", "/v1/audio/speech", "/v1/files", "/v1/batches",
    "/api/v1/alerts", "/api/v1/traces", "/api/v1/traces/test", "/api/v1/alerts/webhooks", "/api/v1/guardrails", "/api/v1/guardrails/test", "/api/v1/saved-replies", "/api/v1/audit", "/api/v1/audit/check", "/api/v1/audit/forwarding", "/api/v1/audit/forwarding/test", "/api/v1/auth/bootstrap", "/api/v1/auth/callback", "/api/v1/auth/key",
    "/api/v1/auth/login", "/api/v1/auth/logout", "/api/v1/auth/methods", "/api/v1/backup", "/api/v1/backup/check",
    "/api/v1/backup/restore", "/api/v1/collections", "/api/v1/config", "/api/v1/config/recommendations", "/api/v1/contexts",
    "/api/v1/contexts/ingest", "/api/v1/contexts/stats", "/api/v1/diffusion/generate",
    "/api/v1/diffusion/video", "/api/v1/generate", "/api/v1/generate/batch", "/api/v1/keys", "/api/v1/me", "/api/v1/me/keys",
    "/api/v1/metrics", "/api/v1/model-downloads", "/api/v1/model-downloads/files", "/api/v1/model-downloads/search", "/api/v1/model-downloads/suggestions", "/api/v1/model-downloads/token", "/api/v1/models", "/api/v1/models/cache/clear", "/api/v1/models/cache/stats",
    "/api/v1/models/load", "/api/v1/models/scan", "/api/v1/models/switch", "/api/v1/models/unload",
    "/api/v1/openapi.json", "/api/v1/people", "/api/v1/tool-servers", "/api/v1/tools", "/api/v1/tools/call", "/mcp", "/api/v1/routes", "/api/v1/server/metrics",
    "/api/v1/server/restart", "/api/v1/servers", "/api/v1/sign-on", "/api/v1/sign-on/scim", "/api/v1/teams", "/api/v1/usage", "/api/v1/vision/generate"};

/// These are followed by a name.
constexpr std::string_view kNamed[] = {"/api/v1/alerts/webhooks/", "/api/v1/collections/", "/api/v1/contexts/", "/api/v1/images/", "/api/v1/keys/", "/api/v1/me/keys/", "/api/v1/model-downloads/", "/api/v1/models/",
                                       "/api/v1/people/",
                                       "/api/v1/routes/", "/api/v1/servers/", "/api/v1/teams/", "/api/v1/tool-servers/", "/api/v1/videos/", "/v1/files/", "/v1/batches/", "/scim/v2/"};

bool starts_with(std::string_view text, std::string_view start) { return text.substr(0, start.size()) == start; }

std::string number(double value) {
    if (!std::isfinite(value)) return "0";
    char text[40];
    // Exact for whole numbers up to 2^53
    const int length = std::snprintf(text, sizeof(text), "%.16g", value);
    std::replace(text, text + length, ',', '.');  // In case of a locale
    return text;
}

std::string escaped(const std::string& value) {
    std::string text;
    for (const char character : value) {
        if (character == '\n') text += "\\n";
        else if (character == '"' || character == '\\') (text += '\\') += character;
        else text += character;
    }
    return text;
}

}  // namespace

void Text::family(const std::string& name, const char* type, const char* help) {
    name_ = name;
    text_ += "# HELP " + name + " " + help + "\n# TYPE " + name + " " + type + "\n";
}

void Text::sample(double value, Labels labels, const char* suffix) {
    text_ += name_ + suffix;
    const char* before = "{";
    for (const auto& [name, content] : labels) {
        text_ += std::string(before) + name + "=\"" + escaped(content) + '"';
        before = ",";
    }
    if (labels.size() > 0) text_ += '}';
    text_ += " " + number(value) + "\n";
}

std::string endpoint_label(std::string_view path) {
    if (path == "/api/v1/models/") path.remove_suffix(1);
    for (const auto& known : kEndpoints) {
        if (path == known) return std::string(path);
    }
    for (const auto& start : kNamed) {
        if (starts_with(path, start)) return std::string(start) + "{name}";
    }
    return starts_with(path, "/api/") || starts_with(path, "/v1/") ? "other" : "web";
}

void Recorder::Histogram::add(double value) {
    ++count;
    sum += value;
    for (size_t i = 0; i < kBuckets.size(); ++i) {
        if (value <= kBuckets[i]) ++counts[i];
    }
}

void Recorder::request(const std::string& method, std::string_view path, int status) {
    static constexpr std::string_view kMethods[] = {"GET", "HEAD", "POST", "PUT", "PATCH", "DELETE", "OPTIONS"};
    const bool known = std::find(std::begin(kMethods), std::end(kMethods), method) != std::end(kMethods);
    std::lock_guard<std::mutex> lock(mutex_);
    ++requests_[{known ? method : "other", endpoint_label(path), status}];
}

void Recorder::chat(const std::string& model, double prompt_seconds, double seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    prompts_[model].add(prompt_seconds);
    chats_[model].add(seconds);
}

void Recorder::write(Text& text, const std::map<std::string, Histogram>& histograms) {
    for (const auto& [model, histogram] : histograms) {
        for (size_t i = 0; i < kBuckets.size(); ++i) {
            text.sample(static_cast<double>(histogram.counts[i]), {{"model", model}, {"le", number(kBuckets[i])}}, "_bucket");
        }
        text.sample(static_cast<double>(histogram.count), {{"model", model}, {"le", "+Inf"}}, "_bucket");
        text.sample(histogram.sum, {{"model", model}}, "_sum");
        text.sample(static_cast<double>(histogram.count), {{"model", model}}, "_count");
    }
}

void Recorder::write(Text& text) const {
    std::lock_guard<std::mutex> lock(mutex_);
    text.family("snapllm_http_requests_total", "counter", "Requests by endpoint and status");
    for (const auto& [what, count] : requests_) {
        const auto& [method, endpoint, status] = what;
        text.sample(static_cast<double>(count),
                    {{"method", method}, {"endpoint", endpoint}, {"status", std::to_string(status)}});
    }
    text.family("snapllm_first_token_seconds", "histogram", "Time from the start of a chat to its first token");
    write(text, prompts_);
    text.family("snapllm_chat_seconds", "histogram", "Time from the start of a chat to the end of its reply");
    write(text, chats_);
}

}  // namespace snapllm::metrics
