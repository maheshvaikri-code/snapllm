/**
 * @file mcp.h
 * @brief Messages of the Model Context Protocol, with which programs offer tools to models
 *
 * Version 2026-07-28 has no sessions and no greeting. Most servers still speak an older
 * version, which has both. Works without a network.
 */

#pragma once

#include "nlohmann/json.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace snapllm::mcp {

inline constexpr const char* kNewVersion = "2026-07-28";
/// The versions with a greeting that SnapLLM knows, newest first.
inline constexpr const char* kOldVersions[] = {"2025-11-25", "2025-06-18", "2025-03-26"};
bool is_old_version(std::string_view version);
/// The versions that programs can use with SnapLLM. The oldest one needs lists of requests, which it does not read.
nlohmann::json served_versions();

constexpr size_t kMaxTools = 500;               ///< Of one server
constexpr size_t kMaxDescriptionBytes = 8000;
constexpr size_t kMaxSchemaBytes = 64 * 1024;
constexpr size_t kMaxToolsBytes = 2 * 1024 * 1024;  ///< All descriptions and schemas of one server

/// What a model is told about a tool.
struct Tool {
    std::string name;
    std::string description;
    nlohmann::json parameters = nlohmann::json::object();  ///< JSON schema

    bool operator==(const Tool& other) const {
        return name == other.name && description == other.description && parameters == other.parameters;
    }
};
nlohmann::json tool_json(const Tool& tool);     ///< As in the file with settings
size_t size_of(const Tool& tool);               ///< Bytes of its description and schema
Tool tool_from_json(const nlohmann::json& item);  ///< Throws

/// The name for models: "<server>__<tool>", where only letters, digits, "_" and "-" are allowed.
/// Empty if that is longer than the 64 characters which model APIs accept.
std::string shown_name(const std::string& server, const std::string& tool);

/// A request of this program. `version` is empty before the greeting.
nlohmann::json request(int id, const std::string& method, nlohmann::json params, const std::string& version);
/// HTTP headers that belong to it.
std::vector<std::pair<std::string, std::string>> headers(const nlohmann::json& request, const std::string& version,
                                                         const std::string& session);

/// Finds the reply in a body that is still arriving: one JSON object, or a stream of events.
/// Other messages in the stream are left out.
class ReplyReader {
public:
    explicit ReplyReader(int id) : id_(id) {}
    /// Gets all of the body so far. Returns true once the reply is there.
    bool read(const std::string& body, bool complete = false);
    /// Has `result` or `error`.
    const std::optional<nlohmann::json>& reply() const { return reply_; }

private:
    bool take(const std::string& text);

    int id_;
    size_t start_ = 0;                          ///< Before it are only spaces
    size_t at_ = 0;                             ///< Of the line that is read
    size_t searched_ = 0;                       ///< Up to here it has no end
    std::string data_;
    std::optional<nlohmann::json> reply_;
};

struct OfferedTool {
    Tool tool;
    std::string problem;                        ///< Why it cannot be used, or empty
    std::string fingerprint{};                  ///< Of the tool. Set by ToolServers
};
/// Adds the tools of a page. Returns false if that is not a list of tools.
bool read_tools(const nlohmann::json& result, const std::string& server, std::vector<OfferedTool>& tools);

/// What a tool returned, without anything that is not for models: `content`, `isError` and
/// maybe `structuredContent`.
nlohmann::json clean_result(const nlohmann::json& result);
/// A result that says what went wrong, so that the model can react.
nlohmann::json failed_result(const std::string& reason);

// ----------------------------------------------------------------------------
// SnapLLM as a server for other programs
// ----------------------------------------------------------------------------

/// A request that arrived at /mcp.
struct Incoming {
    nlohmann::json id;                          ///< Null for a notification
    std::string method;
    nlohmann::json params = nlohmann::json::object();
    bool new_version = false;
};
struct Problem {
    int status = 400;                           ///< Of HTTP
    int code = -32600;
    std::string message;
    nlohmann::json data = nullptr;
};
/// `header` returns an HTTP header, or an empty text.
std::optional<Incoming> read_request(const std::string& body, const std::function<std::string(const char*)>& header,
                                     nlohmann::json& id, Problem& problem);
nlohmann::json reply(const nlohmann::json& id, nlohmann::json result);
nlohmann::json error_reply(const nlohmann::json& id, const Problem& problem);
/// The answers to `initialize` and `server/discover`.
nlohmann::json greeting(const nlohmann::json& params);
nlohmann::json discovery();

}  // namespace snapllm::mcp
