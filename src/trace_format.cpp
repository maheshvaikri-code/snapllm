#include "snapllm/trace_format.h"

#include "snapllm/alert_rules.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace snapllm::traces {
namespace {

using json = nlohmann::json;

constexpr size_t kMaxHeaders = 10;
constexpr size_t kMaxHeaderBytes = 4000;
constexpr const char* kContext = "traces:headers";

bool is_hex(std::string_view text) {  // The standard allows only small letters
    return std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool is_zero(std::string_view text) { return text.find_first_not_of('0') == std::string_view::npos; }

std::string new_id(size_t bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string id;
    do {
        id.clear();
        for (const char c : encryption::random_bytes(bytes)) {
            id += kDigits[static_cast<unsigned char>(c) >> 4];
            id += kDigits[static_cast<unsigned char>(c) & 15];
        }
    } while (is_zero(id));
    return id;
}

json value_of(const json& value) {
    if (value.is_boolean()) return {{"boolValue", value}};
    if (value.is_number_integer()) return {{"intValue", value.dump()}};  // 64 bits do not fit into a number of JavaScript
    if (value.is_number()) return {{"doubleValue", value}};
    if (value.is_array()) {
        json values = json::array();
        for (const auto& item : value) values.push_back(value_of(item));
        return {{"arrayValue", {{"values", std::move(values)}}}};
    }
    return {{"stringValue", value}};
}

/// Names that belong to the request itself could change where or how it goes.
bool is_usable_header(const std::string& name) {
    static constexpr std::string_view kReserved[] = {"host", "content-length", "content-type", "transfer-encoding",
                                                     "connection", "user-agent", "content-encoding", "expect", "trailer", "te", "upgrade"};
    static constexpr std::string_view kSigns = "!#$%&'*+-.^_`|~";
    std::string lower;
    for (const char c : name) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!letter && kSigns.find(c) == std::string_view::npos) return false;
        lower += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    }
    return !name.empty() && name.size() <= 100 && std::find(std::begin(kReserved), std::end(kReserved), lower) == std::end(kReserved);
}

json common_json(const Settings& settings) {
    return {{"version", kVersion}, {"enabled", settings.enabled}, {"url", settings.url}, {"percent", settings.percent}};
}

}  // namespace

json attributes_of(const json& attributes) {
    json list = json::array();
    for (const auto& [key, value] : attributes.items()) list.push_back({{"key", key}, {"value", value_of(value)}});
    return list;
}

std::optional<Parent> parse_parent(std::string_view header) {
    // 00-0af7651916cd43dd8448eb211c80319c-b7ad6b7169203331-01
    constexpr size_t kLength = 55;
    if (header.size() < kLength || header[2] != '-' || header[35] != '-' || header[52] != '-') return std::nullopt;
    const auto version = header.substr(0, 2);
    const auto trace = header.substr(3, 32);
    const auto span = header.substr(36, 16);
    const auto flags = header.substr(53, 2);
    if (!is_hex(version) || version == "ff" || !is_hex(trace) || is_zero(trace) || !is_hex(span) || is_zero(span) ||
        !is_hex(flags)) return std::nullopt;
    // Later versions can have more
    if (header.size() > kLength && (version == "00" || header[kLength] != '-')) return std::nullopt;
    const int last = flags[1] <= '9' ? flags[1] - '0' : flags[1] - 'a' + 10;
    return Parent{std::string(trace), std::string(span), (last & 1) != 0};
}

std::string new_trace_id() { return new_id(16); }
std::string new_span_id() { return new_id(8); }

std::string provider_of(std::string_view host) {
    static constexpr std::pair<std::string_view, std::string_view> kProviders[] = {
        {"api.openai.com", "openai"}, {"api.anthropic.com", "anthropic"}, {"generativelanguage.googleapis.com", "gcp.gemini"},
        {"api.groq.com", "groq"}, {"api.mistral.ai", "mistral"}, {"api.deepseek.com", "deepseek"}, {"api.x.ai", "x_ai"},
        {"api.perplexity.ai", "perplexity"}, {"api.cohere.com", "cohere"}, {"api.moonshot.ai", "moonshot_ai"}};
    for (const auto& [known, name] : kProviders) if (host == known) return std::string(name);
    return "other";
}

std::string body_of(const std::deque<Trace>& traces, const json& resource) {
    // Spans are measured with a clock that never jumps. The protocol needs the time of day
    const auto steady = Clock::now();
    const auto wall = std::chrono::system_clock::now().time_since_epoch();
    const auto time = [&](Clock::time_point point) {
        return std::to_string(std::chrono::duration_cast<std::chrono::nanoseconds>(wall + (point - steady)).count());
    };
    json spans = json::array();
    const auto add = [&](const Trace& trace, const std::string& parent, const Span& span) {
        json item = {{"traceId", trace.id}, {"spanId", span.id}, {"name", span.name}, {"kind", static_cast<int>(span.kind)},
                     {"startTimeUnixNano", time(span.start)}, {"endTimeUnixNano", time(std::max(span.start, span.end))},
                     {"attributes", attributes_of(span.attributes)}};
        if (!parent.empty()) item["parentSpanId"] = parent;
        if (span.failed) item["status"] = {{"code", 2}};
        spans.push_back(std::move(item));
    };
    for (const auto& trace : traces) {
        add(trace, trace.parent, trace.request);
        for (const auto& model : trace.models) add(trace, trace.request.id, model);
    }
    const json body = {{"resourceSpans", json::array({{
        {"resource", {{"attributes", attributes_of(resource)}}},
        {"scopeSpans", json::array({{{"scope", {{"name", "snapllm"}}}, {"spans", std::move(spans)}}})}}})}};
    return body.dump(-1, ' ', false, json::error_handler_t::replace);
}

// ============================================================================
// Settings
// ============================================================================

std::string endpoint(const std::string& url) {
    std::string ignored;
    const auto address = alerts::split_address(url, ignored);
    return !address ? "" : address->origin + (address->path == "/" ? "/v1/traces" : address->path);
}

std::string check(const Settings& settings) {
    if (settings.percent < 1 || settings.percent > 100) return "'percent' must be a whole number from 1 to 100";
    if (settings.enabled && settings.url.empty()) return "Enter the address of your monitoring tool";
    return check_destination(settings.url, settings.headers, "http://localhost:4318");
}

std::string check_destination(const std::string& url, const Headers& headers, const std::string& example) {
    // The address is shown and not encrypted
    if (url.find('?') != std::string::npos) return "The address cannot have a '?'. Enter keys as headers";
    std::string ignored;
    if (!url.empty() && !alerts::split_address(url, ignored)) return "The address must look like " + example;
    if (headers.size() > kMaxHeaders) return "There can be at most " + std::to_string(kMaxHeaders) + " headers";
    for (const auto& [name, value] : headers) {
        if (!is_usable_header(name)) return "One of the headers has a name that cannot be used";
        const bool plain = std::all_of(value.begin(), value.end(), [](unsigned char c) { return c >= 0x20 && c < 0x7f; });
        if (value.empty() || value.size() > kMaxHeaderBytes || !plain || value.front() == ' ' || value.back() == ' ') {
            return "The header '" + name + "' has a value that cannot be used";
        }
    }
    return {};
}

std::string change_headers(const json& value, Headers& headers, std::string& unreadable) {
    if (!value.is_object()) return "'headers' must be an object";
    headers.clear();
    unreadable.clear();
    for (const auto& [name, text] : value.items()) {
        if (!text.is_string()) return "The values in 'headers' must be texts";
        headers[name] = text.get<std::string>();
    }
    return {};
}

static std::string sealed_for(const char* context, const json& file) {
    return std::string(context) + ":" + alerts::shown_address(file.value("url", ""));
}

void read_headers(const json& file, encryption::SecretBox& secrets, const char* context, Headers& headers, std::string& unreadable) {
    if (file.contains("headers")) {
        headers = file["headers"].get<Headers>();
    } else if (const std::string sealed = file.value("encrypted_headers", ""); !sealed.empty()) {
        if (const auto plain = secrets.open(sealed, sealed_for(context, file))) headers = json::parse(*plain).get<Headers>();
        else unreadable = sealed;
    }
}

bool write_headers(json& file, encryption::SecretBox& secrets, const char* context, const Headers& headers,
                   const std::string& unreadable, std::string& error) {
    if (!headers.empty()) {
        const auto sealed = secrets.seal(json(headers).dump(), sealed_for(context, file), error);
        if (!sealed) return false;
        file["encrypted_headers"] = *sealed;
    } else if (!unreadable.empty()) {
        file["encrypted_headers"] = unreadable;  // Its key may come back
    }
    return true;
}

Settings read(const std::string& text, encryption::SecretBox& secrets) {
    const json file = json::parse(text, nullptr, false);
    try {
        if (!file.is_object() || file.at("version").get<int>() != kVersion) throw std::runtime_error("");
        Settings settings;
        settings.enabled = file.at("enabled").get<bool>();
        settings.url = file.at("url").get<std::string>();
        settings.percent = file.at("percent").get<int>();
        read_headers(file, secrets, kContext, settings.headers, settings.unreadable_headers);
        if (!check(settings).empty()) throw std::runtime_error("");
        return settings;
    } catch (const std::exception&) {
        throw std::runtime_error("The file is not valid");  // The reason could quote a secret
    }
}

std::optional<std::string> write(const Settings& settings, encryption::SecretBox& secrets, std::string& error) {
    json file = common_json(settings);
    if (!write_headers(file, secrets, kContext, settings.headers, settings.unreadable_headers, error)) return std::nullopt;
    return file.dump(2) + "\n";
}

std::string write_plain(const Settings& settings) {
    json file = common_json(settings);
    file["headers"] = settings.headers;
    return file.dump(2) + "\n";
}

}  // namespace snapllm::traces
