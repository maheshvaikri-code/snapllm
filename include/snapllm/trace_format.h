/**
 * @file trace_format.h
 * @brief What a trace is, how it is sent, and the settings for it
 *
 * Nothing here uses the network. Uses OTLP over HTTP with JSON, which OpenTelemetry collectors and most monitoring tools read.
 * Traces have names, amounts and times, never prompts, replies, keys or the text of errors.
 */

#pragma once

#include "snapllm/encryption.h"

#include "nlohmann/json.hpp"

#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace snapllm::traces {

using Clock = std::chrono::steady_clock;

// ----------------------------------------------------------------------------
// What is sent
// ----------------------------------------------------------------------------

/// The numbers are those of the protocol.
enum class Kind { Internal = 1, Server = 2, Client = 3 };

/// Something that took time.
struct Span {
    std::string id;                             ///< 16 hexadecimal digits
    std::string name;
    Kind kind = Kind::Internal;
    Clock::time_point start{};
    Clock::time_point end{};
    bool failed = false;
    nlohmann::json attributes = nlohmann::json::object();  ///< Texts, numbers, true or false, or lists of texts
};

struct Trace {
    std::string id;                             ///< 32 hexadecimal digits
    std::string parent;                         ///< The span of the caller, or empty
    Span request;
    std::vector<Span> models;                   ///< One for each that was tried
};

/// What a caller says about its own trace, in the header "traceparent" (W3C Trace Context).
struct Parent {
    std::string trace;
    std::string span;
    bool sampled = false;
};
std::optional<Parent> parse_parent(std::string_view header);

std::string new_trace_id();
std::string new_span_id();

/// The body of a request to `/v1/traces`. `resource` describes this server.
std::string body_of(const std::deque<Trace>& traces, const nlohmann::json& resource);

/// "openai" for "api.openai.com", with the names that OpenTelemetry has. Otherwise "other".
std::string provider_of(std::string_view host);

/// Names and values as the protocol has them.
nlohmann::json attributes_of(const nlohmann::json& attributes);

// ----------------------------------------------------------------------------
// Settings
// ----------------------------------------------------------------------------

/// Often with an API key, so the values are not shown.
using Headers = std::map<std::string, std::string>;
/// Explains what is wrong, or returns an empty text. `example` is a good address.
std::string check_destination(const std::string& url, const Headers& headers, const std::string& example);
/// "headers" in a request to change them. Returns what is wrong, or an empty text.
std::string change_headers(const nlohmann::json& value, Headers& headers, std::string& unreadable);
/// Readable or encrypted, from a file with their "url". Encrypted ones only open with the same server, so that nobody
/// can send them elsewhere by changing the file. Keeps the encrypted text in `unreadable` if it cannot be decrypted.
void read_headers(const nlohmann::json& file, encryption::SecretBox& secrets, const char* context, Headers& headers, std::string& unreadable);
bool write_headers(nlohmann::json& file, encryption::SecretBox& secrets, const char* context, const Headers& headers,
                   const std::string& unreadable, std::string& error);

struct Settings {
    bool enabled = false;
    std::string url;                            ///< As it was entered
    Headers headers;
    std::string unreadable_headers;             ///< The stored ones, if they could not be decrypted
    int percent = 100;                          ///< Of the requests
};
constexpr int kVersion = 1;                     ///< Of the file, see saved_file.h

/// Explains what is wrong, or returns an empty text.
std::string check(const Settings& settings);
/// Where traces go: "/v1/traces" is added if the address has no path.
std::string endpoint(const std::string& url);

/// Throws if the text is not valid. The error does not quote it.
Settings read(const std::string& text, encryption::SecretBox& secrets);
std::optional<std::string> write(const Settings& settings, encryption::SecretBox& secrets, std::string& error);
/// With readable headers. Only for the inside of an encrypted backup.
std::string write_plain(const Settings& settings);

}  // namespace snapllm::traces
