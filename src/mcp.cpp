#include "snapllm/mcp.h"

#include "snapllm/json_input.h"
#include "snapllm/version.h"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace snapllm::mcp {
namespace {

using json = nlohmann::json;

constexpr const char* kVersionField = "io.modelcontextprotocol/protocolVersion";
constexpr size_t kMaxContentParts = 100;

bool is_text(const json& object, const char* field) {
    return object.is_object() && object.contains(field) && object[field].is_string();
}

json about_us() { return {{"name", "SnapLLM"}, {"version", SNAPLLM_VERSION}}; }

bool is_visible_ascii(std::string_view text) {
    return std::all_of(text.begin(), text.end(), [](char c) { return c > 0x20 && c < 0x7f; });
}

/// Whether a schema asks for one of its values in an HTTP header, which SnapLLM does not do.
bool wants_header(const json& schema) {
    if (schema.is_object() && schema.contains("x-mcp-header")) return true;
    return schema.is_structured() && std::any_of(schema.begin(), schema.end(), wants_header);
}

}  // namespace

bool is_old_version(std::string_view version) {
    return std::find(std::begin(kOldVersions), std::end(kOldVersions), version) != std::end(kOldVersions);
}

json served_versions() {
    json versions = {kNewVersion};
    for (const char* old : kOldVersions) if (std::string_view(old) != "2025-03-26") versions.push_back(old);
    return versions;
}

size_t size_of(const Tool& tool) {
    return tool.description.size() + tool.parameters.dump(-1, ' ', false, json::error_handler_t::replace).size();
}

json tool_json(const Tool& tool) {
    return {{"name", tool.name}, {"description", tool.description}, {"parameters", tool.parameters}};
}

Tool tool_from_json(const json& item) {
    Tool tool{item.at("name").get<std::string>(), item.at("description").get<std::string>(), item.at("parameters")};
    if (tool.name.empty() || !tool.parameters.is_object()) throw std::runtime_error("not a tool");
    return tool;
}

std::string shown_name(const std::string& server, const std::string& tool) {
    std::string name = server + "__" + tool;
    if (name.size() > 64) return {};
    for (char& c : name) {
        const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!allowed) c = '_';
    }
    return name;
}

json request(int id, const std::string& method, json params, const std::string& version) {
    if (version == kNewVersion) {
        params["_meta"] = {{kVersionField, version}, {"io.modelcontextprotocol/clientInfo", about_us()},
                           {"io.modelcontextprotocol/clientCapabilities", json::object()}};
    } else if (method == "initialize") {
        params = {{"protocolVersion", kOldVersions[0]}, {"capabilities", json::object()}, {"clientInfo", about_us()}};
    }
    json message = {{"jsonrpc", "2.0"}, {"method", method}};
    if (method.rfind("notifications/", 0) != 0) message["id"] = id;
    if (!params.empty()) message["params"] = std::move(params);
    return message;
}

std::vector<std::pair<std::string, std::string>> headers(const json& request, const std::string& version,
                                                         const std::string& session) {
    std::vector<std::pair<std::string, std::string>> result = {{"Accept", "application/json, text/event-stream"}};
    if (!version.empty()) result.emplace_back("MCP-Protocol-Version", version);
    if (!session.empty()) result.emplace_back("Mcp-Session-Id", session);
    if (version != kNewVersion) return result;
    result.emplace_back("Mcp-Method", request["method"].get<std::string>());
    // Names that do not fit into a header are refused when the tools are read
    if (request["method"] == "tools/call") result.emplace_back("Mcp-Name", request["params"]["name"].get<std::string>());
    return result;
}

bool ReplyReader::take(const std::string& text) {
    json message = parse_json_input(text);
    const auto is_reply = [&](const json& one) {  // And not a question of the server
        return one.is_object() && one.value("id", json()) == json(id_) && (one.contains("result") || one.contains("error"));
    };
    if (message.is_array()) {                   // Version 2025-03-26 allows this
        const auto found = std::find_if(message.begin(), message.end(), is_reply);
        if (found == message.end()) return false;
        json one = std::move(*found);
        message = std::move(one);
    }
    if (!is_reply(message)) return false;
    reply_ = std::move(message);
    return true;
}

bool ReplyReader::read(const std::string& body, bool complete) {
    if (reply_) return true;
    // A body can arrive in millions of pieces, so nothing is searched twice
    start_ = std::min(body.find_first_not_of(" \t\r\n", start_), body.size());
    if (start_ == body.size()) return false;
    if (body[start_] == '{' || body[start_] == '[') return complete && take(body);
    while (true) {
        const size_t end = body.find('\n', searched_);
        if (end == std::string::npos) {
            searched_ = body.size();
            break;
        }
        std::string line = body.substr(at_, end - at_);
        at_ = searched_ = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) {
            if (!data_.empty() && take(data_)) return true;
            data_.clear();
        } else if (line.compare(0, 5, "data:") == 0) {
            data_ += (data_.empty() ? "" : "\n") + line.substr(line.size() > 5 && line[5] == ' ' ? 6 : 5);
        }
    }
    return complete && !data_.empty() && take(data_);
}

bool read_tools(const json& result, const std::string& server, std::vector<OfferedTool>& tools) {
    if (!result.is_object() || !result.contains("tools") || !result["tools"].is_array()) return false;
    std::set<std::string> names;
    size_t bytes = 0;
    for (const auto& known : tools) {
        names.insert(shown_name(server, known.tool.name));
        bytes += size_of(known.tool);
    }
    for (const auto& item : result["tools"]) {
        if (!is_text(item, "name") || tools.size() >= kMaxTools) continue;
        OfferedTool offered;
        Tool& tool = offered.tool;
        tool.name = item["name"].get<std::string>();
        if (is_text(item, "description")) tool.description = item["description"].get<std::string>();
        const json schema = item.value("inputSchema", json());
        const std::string shown = shown_name(server, tool.name);
        size_t size = 0;
        if (tool.name.empty() || tool.name.size() > 128 || !is_visible_ascii(tool.name)) {
            tool.name = tool.name.substr(0, 128);
            offered.problem = "Its name has signs that are not allowed";
        } else if (shown.empty()) {
            offered.problem = "Its name is too long. A shorter name for the server can help";
        } else if (!names.insert(shown).second) {
            offered.problem = "Another tool has the same name";
        } else if (!schema.is_object()) {
            offered.problem = "It does not say what it needs";
        } else if (tool.description.size() > kMaxDescriptionBytes ||
                   (size = size_of({tool.name, "", schema})) > kMaxSchemaBytes) {
            offered.problem = "Its description is too long";
        } else if (wants_header(schema)) {
            offered.problem = "It needs values in HTTP headers, which SnapLLM does not support";
        } else if (bytes + size + tool.description.size() > kMaxToolsBytes) {
            offered.problem = "The descriptions of all tools of this server are too long together";
        } else {
            bytes += size + tool.description.size();
        }
        if (offered.problem.empty()) tool.parameters = schema;
        else tool.description.clear();
        tools.push_back(std::move(offered));
    }
    return true;
}

json clean_result(const json& result) {
    if (!result.is_object()) return failed_result("The tool returned nothing that can be read");
    if (result.value("resultType", json("complete")) != "complete") {
        return failed_result("The tool asks for more information, which SnapLLM does not support");
    }
    json clean = {{"content", json::array()}, {"isError", result.value("isError", json(false)) == json(true)}};
    const json content = result.value("content", json::array());
    for (const auto& part : content.is_array() ? content : json::array()) {
        if (!is_text(part, "type") || clean["content"].size() >= kMaxContentParts) continue;
        json kept = part;
        kept.erase("_meta");
        clean["content"].push_back(std::move(kept));
    }
    if (result.contains("structuredContent")) clean["structuredContent"] = result["structuredContent"];
    return clean;
}

json failed_result(const std::string& reason) {
    return {{"content", {{{"type", "text"}, {"text", reason}}}}, {"isError", true}};
}

std::optional<Incoming> read_request(const std::string& body, const std::function<std::string(const char*)>& header,
                                     json& id, Problem& problem) {
    id = nullptr;
    const json message = json::parse(body, nullptr, false);
    if (message.is_discarded()) {
        problem = {400, -32700, "The request is not valid JSON"};
        return std::nullopt;
    }
    if (!message.is_object() || message.value("jsonrpc", json()) != "2.0" || !is_text(message, "method")) {
        problem = {400, -32600, message.is_array() ? "Send one request at a time, not a list" : "This is not a JSON-RPC 2.0 request"};
        return std::nullopt;
    }
    Incoming incoming;
    if (message.contains("id")) {
        if (!message["id"].is_string() && !message["id"].is_number_integer()) {
            problem = {400, -32600, "'id' must be a string or a whole number"};
            return std::nullopt;
        }
        id = incoming.id = message["id"];
    }
    incoming.method = message["method"].get<std::string>();
    incoming.params = message.value("params", json::object());
    if (!incoming.params.is_object()) {
        problem = {400, -32602, "'params' must be an object"};
        return std::nullopt;
    }
    const json meta = incoming.params.value("_meta", json::object());
    const std::string named = is_text(meta, kVersionField) ? meta[kVersionField].get<std::string>() : "";
    const std::string sent = header("MCP-Protocol-Version");
    const std::string version = named.empty() ? sent : named;
    // The greeting is how a program finds out which version to use
    if (!version.empty() && incoming.method != "initialize" && version != kNewVersion && !is_old_version(version)) {
        problem = {400, -32022, "This version of the protocol is not supported", {{"supported", served_versions()}, {"requested", version.substr(0, 100)}}};
        return std::nullopt;
    }
    incoming.new_version = version == kNewVersion && incoming.method != "initialize";
    if (incoming.new_version) {
        // What a proxy reads in the headers has to be what happens
        const auto differs = [&](const char* name, const std::string& value) { return header(name) != value; };
        if (named.empty() || differs("MCP-Protocol-Version", version) || differs("Mcp-Method", incoming.method) ||
            (incoming.method == "tools/call" && is_text(incoming.params, "name") &&
             differs("Mcp-Name", incoming.params["name"].get<std::string>()))) {
            problem = {400, -32020, "The headers MCP-Protocol-Version, Mcp-Method and Mcp-Name must fit the request"};
            return std::nullopt;
        }
    }
    return incoming;
}

json reply(const json& id, json result) { return {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}}; }

json error_reply(const json& id, const Problem& problem) {
    json error = {{"code", problem.code}, {"message", problem.message}};
    if (!problem.data.is_null()) error["data"] = problem.data;
    return {{"jsonrpc", "2.0"}, {"id", id}, {"error", std::move(error)}};
}

json greeting(const json& params) {
    const std::string wanted = is_text(params, "protocolVersion") ? params["protocolVersion"].get<std::string>() : "";
    const json served = served_versions();
    const bool is_served = wanted != kNewVersion && std::find(served.begin(), served.end(), json(wanted)) != served.end();
    return {{"protocolVersion", is_served ? wanted : kOldVersions[0]},
            {"capabilities", {{"tools", json::object()}}}, {"serverInfo", about_us()}};
}

json discovery() {
    return {{"resultType", "complete"}, {"supportedVersions", served_versions()}, {"capabilities", {{"tools", json::object()}}},
            {"_meta", {{"io.modelcontextprotocol/serverInfo", about_us()}}}, {"ttlMs", 3600000}, {"cacheScope", "private"}};
}

}  // namespace snapllm::mcp
