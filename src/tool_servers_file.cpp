#include "snapllm/tool_servers_file.h"

#include "snapllm/server_security.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace snapllm::tool_servers_file {
namespace {

using json = nlohmann::json;

std::string key_context(const ToolServer& server) { return "tool-server-api-key\n" + server.url; }

json settings(const ToolServer& server) {
    json tools = json::array();
    for (const auto& tool : server.allowed) tools.push_back(mcp::tool_json(tool));
    return {{"name", server.name}, {"url", server.url}, {"enabled", server.enabled}, {"internet", server.internet},
            {"tools", std::move(tools)}};
}

std::string text_of(json servers) {
    return json{{"version", kVersion}, {"tool_servers", std::move(servers)}}
               .dump(2, ' ', false, json::error_handler_t::replace) + "\n";
}

}  // namespace

std::string check(const ToolServer& server) {
    // It becomes a part of the names of tools, for which models allow few signs
    if (server.name.empty() || server.name.size() > 32 || !std::all_of(server.name.begin(), server.name.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        })) {
        return "The name must have 1 to 32 letters, digits or dashes";
    }
    if (server.api_key.size() > security::kMaximumApiKeyBytes ||
        !std::all_of(server.api_key.begin(), server.api_key.end(), [](char c) { return c > 0x20 && c < 0x7f; })) {
        return "The API key must not contain spaces or special characters";
    }
    size_t bytes = 0;
    for (const auto& tool : server.allowed) bytes += mcp::size_of(tool);
    if (server.allowed.size() > mcp::kMaxTools || bytes > mcp::kMaxToolsBytes) {
        return "Too many tools of this server are allowed. Take back those that you do not need or that it no longer offers";
    }
    return {};
}

std::vector<ToolServer> read(const std::string& text, encryption::SecretBox& secrets) {
    const json content = json::parse(text, nullptr, false);
    try {
        if (!content.is_object() || content.at("version") != kVersion) throw std::runtime_error("");
        std::vector<ToolServer> servers;
        for (const auto& item : content.at("tool_servers")) {
            ToolServer server;
            server.name = item.at("name").get<std::string>();
            server.url = item.at("url").get<std::string>();
            server.enabled = item.at("enabled").get<bool>();
            server.internet = item.at("internet").get<bool>();
            for (const auto& tool : item.at("tools")) server.allowed.push_back(mcp::tool_from_json(tool));
            if (item.contains("api_key")) server.api_key = item["api_key"].get<std::string>();
            if (item.contains("encrypted_api_key")) {
                const std::string sealed = item["encrypted_api_key"].get<std::string>();
                if (auto key = secrets.open(sealed, key_context(server))) server.api_key = std::move(*key);
                else server.unreadable_key = sealed;
            }
            if (!check(server).empty()) throw std::runtime_error("");
            servers.push_back(std::move(server));
        }
        if (servers.size() > kMaxServers) throw std::runtime_error("");
        return servers;
    } catch (const std::exception&) {
        throw std::runtime_error("The file is not valid");  // The reason could quote a key
    }
}

std::optional<std::string> write(const std::vector<ToolServer>& servers, encryption::SecretBox& secrets, std::string& error) {
    json items = json::array();
    for (const auto& server : servers) {
        json item = settings(server);
        if (!server.api_key.empty()) {
            const auto sealed = secrets.seal(server.api_key, key_context(server), error);
            if (!sealed) return std::nullopt;
            item["encrypted_api_key"] = *sealed;
        } else if (!server.unreadable_key.empty()) {
            item["encrypted_api_key"] = server.unreadable_key;
        }
        items.push_back(std::move(item));
    }
    return text_of(std::move(items));
}

std::string write_plain(const std::vector<ToolServer>& servers) {
    json items = json::array();
    for (const auto& server : servers) {
        json item = settings(server);
        if (!server.api_key.empty()) item["api_key"] = server.api_key;
        items.push_back(std::move(item));
    }
    return text_of(std::move(items));
}

}  // namespace snapllm::tool_servers_file
