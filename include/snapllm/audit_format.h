/**
 * @file audit_format.h
 * @brief What entries of the audit log look like for other programs, and the settings for sending them
 *
 * Nothing here uses the network. See audit_forwarder.h for what does.
 */

#pragma once

#include "snapllm/audit_log.h"
#include "snapllm/encryption.h"
#include "snapllm/trace_format.h"

#include "nlohmann/json.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace snapllm::audit_forward {

// ----------------------------------------------------------------------------
// What is sent
// ----------------------------------------------------------------------------

enum class Format {
    OpenTelemetry,                              ///< Logs with OTLP over HTTP and JSON. Grafana Loki reads it too
    Splunk,                                     ///< HTTP Event Collector
    Elasticsearch,                              ///< Bulk API, also of OpenSearch
    Json,                                       ///< A list, for example for Vector, Fluent Bit or Logstash
};
inline constexpr std::string_view kFormatNames[] = {"opentelemetry", "splunk", "elasticsearch", "json"};

struct Item {
    std::string log;                            ///< "changes" or "tools"
    AuditLog::Kept kept;
    std::string actor_name;
};

/// This server.
struct Source {
    std::string host;
    std::string version;
};

std::string body_of(Format format, const std::vector<Item>& items, const Source& source);

struct Verdict {
    bool delivered = false;                     ///< Otherwise all entries have to be sent again
    bool fewer = false;                         ///< It could be about one of the entries, or there are too many
    size_t refused = 0;                         ///< Of the delivered ones. Sending them again would not help
    std::string problem;                        ///< Without the name of the server at the beginning
};
/// What an answer to `count` entries means.
Verdict judge(Format format, int status, const std::string& body, size_t count);

// ----------------------------------------------------------------------------
// Settings
// ----------------------------------------------------------------------------

struct Settings {
    bool enabled = false;
    Format format = Format::OpenTelemetry;
    std::string url;                            ///< As it was entered
    traces::Headers headers;
    std::string unreadable_headers;             ///< The stored ones, if they could not be decrypted

    bool same_place(const Settings& other) const { return format == other.format && url == other.url; }
};
constexpr int kVersion = 1;                     ///< Of the file, see saved_file.h

std::optional<Format> parse_format(std::string_view name);
std::string format_name(Format format);
/// Explains what is wrong, or returns an empty text.
std::string check(const Settings& settings);
/// Where entries go: the usual path of the format is added if the address has none.
std::string endpoint(const Settings& settings);

/// Throws if the text is not valid. The error does not quote it.
Settings read(const std::string& text, encryption::SecretBox& secrets);
std::optional<std::string> write(const Settings& settings, encryption::SecretBox& secrets, std::string& error);
/// With readable headers. Only for the inside of an encrypted backup.
std::string write_plain(const Settings& settings);

// ----------------------------------------------------------------------------
// What the other side has
// ----------------------------------------------------------------------------

/// The last entry of each log that arrived.
using Positions = std::map<std::string, AuditLog::Position>;

struct State {
    Positions positions;
    std::string place;                          ///< See place_of
};
/// Whether and where entries are sent, to notice when somebody changes the file with the settings.
std::string place_of(const Settings& settings);

/// With a checksum, so that nobody can hold entries back by changing the file.
std::string write_state(const State& state, const encryption::Key& key);
std::optional<State> read_state(const std::string& text, const encryption::Key& key);

}  // namespace snapllm::audit_forward
