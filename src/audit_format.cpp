#include "snapllm/audit_format.h"

#include "snapllm/alert_rules.h"
#include "snapllm/json_input.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace snapllm::audit_forward {
namespace {

using json = nlohmann::json;

constexpr const char* kContext = "audit forwarding:headers";

std::string dump(const json& value) { return value.dump(-1, ' ', false, json::error_handler_t::replace); }

/// Seconds since 1970 for "2026-01-31T08:00:00Z", or 0.
int64_t unix_time(const std::string& time) {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (std::sscanf(time.c_str(), "%4d-%2d-%2dT%2d:%2d:%2dZ", &year, &month, &day, &hour, &minute, &second) != 6) return 0;
    // Counts from March, so that the day that some years have more is the last one
    const int64_t y = month > 2 ? year : year - 1;
    const int64_t era = y / 400;
    const int64_t year_of_era = y - era * 400;
    const int64_t day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    const int64_t days = era * 146097 + year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year - 719468;
    return days * 86400 + hour * 3600 + minute * 60 + second;
}

std::string message_of(const AuditEntry& entry) { return entry.action + (entry.target.empty() ? "" : " " + entry.target); }

json flat(const Item& item) {
    const AuditEntry& entry = item.kept.entry;
    return {{"log", item.log}, {"series", item.kept.series}, {"number", item.kept.number}, {"time", entry.time},
            {"action", entry.action}, {"target", entry.target}, {"actor", entry.actor}, {"actor_name", item.actor_name},
            {"address", entry.address}, {"request_id", entry.request_id}, {"status", entry.status}};
}

std::string opentelemetry(const std::vector<Item>& items, const Source& source) {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const std::string observed = std::to_string(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
    json records = json::array();
    for (const auto& item : items) {
        const AuditEntry& entry = item.kept.entry;
        json about = {{"snapllm.audit.log", item.log}, {"snapllm.audit.series", item.kept.series}, {"snapllm.audit.number", item.kept.number},
                      {"snapllm.audit.action", entry.action}, {"http.response.status_code", entry.status}};
        const auto add = [&about](const char* name, const std::string& value) { if (!value.empty()) about[name] = value; };
        add("snapllm.audit.target", entry.target);
        add("user.id", entry.actor);
        add("user.name", item.actor_name);
        add("client.address", entry.address);
        add("snapllm.request.id", entry.request_id);
        const bool failed = entry.status >= 400;
        records.push_back({{"timeUnixNano", std::to_string(unix_time(entry.time)) + "000000000"}, {"observedTimeUnixNano", observed},
                           {"severityNumber", failed ? 13 : 9}, {"severityText", failed ? "WARN" : "INFO"},
                           {"body", {{"stringValue", message_of(entry)}}}, {"attributes", traces::attributes_of(about)}});
    }
    const json resource = {{"service.name", "snapllm"}, {"service.version", source.version}, {"host.name", source.host}};
    return dump({{"resourceLogs", json::array({{
        {"resource", {{"attributes", traces::attributes_of(resource)}}},
        {"scopeLogs", json::array({{{"scope", {{"name", "snapllm.audit"}}}, {"logRecords", std::move(records)}}})}}})}});
}

std::string splunk(const std::vector<Item>& items, const Source& source) {
    std::string body;
    for (const auto& item : items) {
        // Splunk finds the fields of this type by itself
        body += dump({{"time", unix_time(item.kept.entry.time)}, {"host", source.host}, {"source", "snapllm"}, {"sourcetype", "_json"},
                      {"event", flat(item)}}) + "\n";
    }
    return body;
}

/// Names of the Elastic Common Schema.
std::string elasticsearch(const std::vector<Item>& items, const Source& source) {
    std::string body;
    for (const auto& item : items) {
        const AuditEntry& entry = item.kept.entry;
        // The same each time, so that an entry that is sent twice is stored once
        const std::string id = item.log + "-" + item.kept.series + "-" + std::to_string(item.kept.number) + "-" + entry.request_id;
        json document = {
            {"@timestamp", entry.time}, {"message", message_of(entry)},
            {"event", {{"kind", "event"}, {"action", entry.action}, {"outcome", entry.status >= 400 ? "failure" : "success"}}},
            {"service", {{"name", "snapllm"}, {"version", source.version}}}, {"host", {{"name", source.host}}},
            {"http", {{"response", {{"status_code", entry.status}}}}},
            {"snapllm", {{"audit", {{"log", item.log}, {"series", item.kept.series}, {"number", item.kept.number}, {"target", entry.target}}}}}};
        if (!entry.request_id.empty()) document["http"]["request"]["id"] = entry.request_id;
        if (!entry.address.empty()) document["client"]["address"] = entry.address;
        if (!entry.actor.empty()) document["user"] = {{"id", entry.actor}, {"name", item.actor_name}};
        body += dump({{"create", {{"_id", id}}}}) + "\n" + dump(document) + "\n";
    }
    return body;
}

std::string json_list(const std::vector<Item>& items, const Source& source) {
    json list = json::array();
    for (const auto& item : items) {
        json entry = flat(item);
        entry["message"] = message_of(item.kept.entry);
        entry["service"] = "snapllm";
        entry["host"] = source.host;
        list.push_back(std::move(entry));
    }
    return dump(list);
}

std::string entries(size_t count) { return std::to_string(count) + (count == 1 ? " entry" : " entries"); }

/// Only a name, since the rest of an answer can have anything.
std::string error_name(const json& error) {
    const json type = error.is_object() ? error.value("type", json()) : json();
    if (!type.is_string()) return {};
    const auto& name = type.get_ref<const std::string&>();
    const bool plain = std::all_of(name.begin(), name.end(), [](char c) { return (c >= 'a' && c <= 'z') || c == '_'; });
    return plain && !name.empty() && name.size() <= 60 ? " (" + name + ")" : "";
}

Verdict judge_bulk(const json& answer, size_t count) {
    Verdict verdict;
    if (!answer.is_object() || !answer.contains("errors") || !answer["errors"].is_boolean()) {
        verdict.problem = " did not answer like Elasticsearch";
        return verdict;
    }
    if (!answer["errors"].get<bool>()) {
        verdict.delivered = true;
        return verdict;
    }
    const json items = answer.value("items", json::array());
    size_t known = 0;
    size_t later = 0;
    std::string reason;
    for (const auto& item : items) {
        const json result = item.is_object() ? item.value("create", json::object()) : json::object();
        const json code = result.is_object() ? result.value("status", json(0)) : json(0);
        const int status = code.is_number_integer() ? code.get<int>() : 0;
        if ((status >= 200 && status < 300) || status == 409) {  // 409: it has this one
            ++known;
            continue;
        }
        if (status == 0 || status == 401 || status == 403 || status == 429 || status >= 500) ++later;
        else ++verdict.refused;
        if (reason.empty() && result.is_object()) reason = error_name(result.value("error", json()));
    }
    // If it refuses all, the reason is probably not in the entries
    verdict.delivered = items.size() == count && later == 0 && known > 0;
    const size_t bad = verdict.delivered ? verdict.refused : count - (std::min)(known, count);
    verdict.fewer = !verdict.delivered && items.size() == count && later == 0;
    if (!verdict.delivered) verdict.refused = 0;
    if (bad > 0) verdict.problem = " did not accept " + entries(bad) + reason;
    return verdict;
}

json common_json(const Settings& settings) {
    return {{"version", kVersion}, {"enabled", settings.enabled}, {"format", format_name(settings.format)}, {"url", settings.url}};
}

}  // namespace

std::string body_of(Format format, const std::vector<Item>& items, const Source& source) {
    switch (format) {
        case Format::OpenTelemetry: return opentelemetry(items, source);
        case Format::Splunk: return splunk(items, source);
        case Format::Elasticsearch: return elasticsearch(items, source);
        case Format::Json: break;
    }
    return json_list(items, source);
}

Verdict judge(Format format, int status, const std::string& body, size_t count) {
    Verdict verdict;
    if (status < 200 || status >= 300) {
        verdict.fewer = status == 400 || status == 413 || status == 422;
        verdict.problem = " answered with status " + std::to_string(status);
        if (status == 401 || status == 403) verdict.problem += ". Check the key in the headers";
        if (status == 404) verdict.problem += ". Check the address";
        return verdict;
    }
    const json answer = parse_json_input(body);
    if (format == Format::Elasticsearch) return judge_bulk(answer, count);
    if (format == Format::Splunk) {
        verdict.delivered = answer.is_object() && answer.value("code", json()) == json(0);
        if (!verdict.delivered) verdict.problem = " did not answer like the HTTP Event Collector of Splunk";
        return verdict;
    }
    const size_t start = body.find_first_not_of(" \t\r\n");
    if (start != std::string::npos && body[start] == '<') {
        verdict.problem = " answered with a web page. Check the address";
        return verdict;
    }
    verdict.delivered = true;
    if (format != Format::OpenTelemetry || !answer.is_object() || !answer.contains("partialSuccess") ||
        !answer["partialSuccess"].is_object()) return verdict;
    const json rejected = answer["partialSuccess"].value("rejectedLogRecords", json(0));  // A number or a text
    const std::string number = rejected.is_string() ? rejected.get<std::string>() : rejected.dump();
    if (number.empty() || number.size() > 9 || number.find_first_not_of("0123456789") != std::string::npos) return verdict;
    // The protocol says that these must not be sent again
    verdict.refused = (std::min)(count, static_cast<size_t>(std::stoul(number)));
    if (verdict.refused > 0) verdict.problem = " did not accept " + entries(verdict.refused);
    return verdict;
}

// ============================================================================
// Settings
// ============================================================================

std::optional<Format> parse_format(std::string_view name) {
    const auto found = std::find(std::begin(kFormatNames), std::end(kFormatNames), name);
    if (found == std::end(kFormatNames)) return std::nullopt;
    return static_cast<Format>(found - std::begin(kFormatNames));
}

std::string format_name(Format format) { return std::string(kFormatNames[static_cast<size_t>(format)]); }

std::string endpoint(const Settings& settings) {
    std::string ignored;
    const auto address = alerts::split_address(settings.url, ignored);
    if (!address) return {};
    std::string path = address->path;
    switch (settings.format) {
        case Format::OpenTelemetry:
            if (path == "/") path = "/v1/logs";
            break;
        case Format::Splunk:
            if (path == "/") path = "/services/collector/event";
            break;
        case Format::Elasticsearch: {
            if (path == "/") path = "/logs-snapllm-default";  // Elasticsearch creates this one by itself
            while (path.back() == '/') path.pop_back();
            constexpr std::string_view kBulk = "/_bulk";
            if (path.size() < kBulk.size() || path.compare(path.size() - kBulk.size(), kBulk.size(), kBulk) != 0) path += kBulk;
            break;
        }
        case Format::Json: break;
    }
    return address->origin + path;
}

std::string check(const Settings& settings) {
    if (settings.enabled && settings.url.empty()) return "Enter the address where entries should go";
    return traces::check_destination(settings.url, settings.headers, "https://logs.example.com");
}

Settings read(const std::string& text, encryption::SecretBox& secrets) {
    const json file = json::parse(text, nullptr, false);
    try {
        if (!file.is_object() || file.at("version").get<int>() != kVersion) throw std::runtime_error("");
        Settings settings;
        settings.enabled = file.at("enabled").get<bool>();
        settings.format = parse_format(file.at("format").get<std::string>()).value();
        settings.url = file.at("url").get<std::string>();
        traces::read_headers(file, secrets, kContext, settings.headers, settings.unreadable_headers);
        if (!check(settings).empty()) throw std::runtime_error("");
        return settings;
    } catch (const std::exception&) {
        throw std::runtime_error("The file is not valid");  // The reason could quote a secret
    }
}

std::optional<std::string> write(const Settings& settings, encryption::SecretBox& secrets, std::string& error) {
    json file = common_json(settings);
    if (!traces::write_headers(file, secrets, kContext, settings.headers, settings.unreadable_headers, error)) return std::nullopt;
    return file.dump(2) + "\n";
}

std::string write_plain(const Settings& settings) {
    json file = common_json(settings);
    file["headers"] = settings.headers;
    return file.dump(2) + "\n";
}

// ============================================================================
// Positions
// ============================================================================

std::string place_of(const Settings& settings) {
    return settings.url.empty() ? "" : (settings.enabled ? "on, " : "off, ") + format_name(settings.format) + ", " + settings.url;
}

std::string write_state(const State& state, const encryption::Key& key) {
    json list = json::object();
    for (const auto& [log, position] : state.positions) list[log] = {{"series", position.series}, {"number", position.number}};
    const json content = {{"positions", std::move(list)}, {"place", state.place}};
    const std::string check = encryption::to_base64(encryption::checksum(key, dump(content)));
    return dump({{"state", content}, {"check", check}}) + "\n";
}

std::optional<State> read_state(const std::string& text, const encryption::Key& key) {
    const json file = json::parse(text, nullptr, false);
    try {
        const json& content = file.at("state");
        // Only the owner of the file sees how long this takes
        if (file.at("check").get<std::string>() != encryption::to_base64(encryption::checksum(key, dump(content)))) return std::nullopt;
        State state;
        state.place = content.at("place").get<std::string>();
        for (const auto& [log, position] : content.at("positions").items()) {
            state.positions[log] = {position.at("series").get<std::string>(), position.at("number").get<uint64_t>()};
        }
        return state;
    } catch (const json::exception&) {
        return std::nullopt;
    }
}

}  // namespace snapllm::audit_forward
