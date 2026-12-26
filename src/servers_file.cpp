#include "snapllm/servers_file.h"

#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <stdexcept>

namespace snapllm::servers_file {
namespace {

using json = nlohmann::json;

constexpr int kPlainVersion = 1;
constexpr int kVersion = 2;
constexpr size_t kMaxNameBytes = 64;

std::string key_context(const RemoteServer& server) { return "server-api-key\n" + server.url; }

json settings(const RemoteServer& server) {
    return {{"name", server.name}, {"url", server.url}, {"enabled", server.enabled},
            {"parallel", server.parallel}};
}

std::string text_of(int version, json servers) {
    const json content = {{"version", version}, {"servers", std::move(servers)}};
    return content.dump(2, ' ', false, json::error_handler_t::replace) + "\n";
}

}  // namespace

std::string check(const RemoteServer& server) {
    const bool valid_name = !server.name.empty() && server.name.size() <= kMaxNameBytes &&
        std::all_of(server.name.begin(), server.name.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == '-' || c == '_' || c == '.';
        });
    if (!valid_name) {
        return "The name must have 1 to 64 letters, digits, dots, dashes or underscores";
    }
    if (server.api_key.size() > security::kMaximumApiKeyBytes ||
        !std::all_of(server.api_key.begin(), server.api_key.end(),
                     [](char c) { return c > 0x20 && c < 0x7f; })) {
        return "The API key must not contain spaces or special characters";
    }
    if (server.parallel < 1 || server.parallel > kMaxParallel) {
        return "'parallel' must be a whole number from 1 to " + std::to_string(kMaxParallel);
    }
    return {};
}

Content read(const std::string& text, encryption::SecretBox& secrets) {
    const json content = json::parse(text, nullptr, false);
    if (!content.is_object()) throw std::runtime_error("The file is not valid");
    try {
        const int version = content.at("version").get<int>();
        if (version != kPlainVersion && version != kVersion) throw std::runtime_error("");
        Content result;
        for (const auto& item : content.at("servers")) {
            RemoteServer server;
            server.name = item.at("name").get<std::string>();
            server.url = item.at("url").get<std::string>();
            server.enabled = item.at("enabled").get<bool>();
            server.parallel = item.value("parallel", server.parallel);
            if (version == kPlainVersion) {
                server.api_key = item.at("api_key").get<std::string>();
                result.plain_keys = result.plain_keys || !server.api_key.empty();
            } else if (item.contains("encrypted_api_key")) {
                const std::string sealed = item["encrypted_api_key"].get<std::string>();
                if (auto key = secrets.open(sealed, key_context(server))) server.api_key = std::move(*key);
                else server.unreadable_key = sealed;
            }
            if (!check(server).empty()) throw std::runtime_error("");
            result.servers.push_back(std::move(server));
        }
        if (result.servers.size() > kMaxServers) throw std::runtime_error("");
        return result;
    } catch (const std::exception&) {
        throw std::runtime_error("The file is not valid");  // The reason could quote a key
    }
}

std::optional<std::string> write(const std::vector<RemoteServer>& servers, encryption::SecretBox& secrets,
                                 std::string& error) {
    json items = json::array();
    for (const auto& server : servers) {
        json item = settings(server);
        if (!server.api_key.empty()) {
            const auto sealed = secrets.seal(server.api_key, key_context(server), error);
            if (!sealed) return std::nullopt;
            item["encrypted_api_key"] = *sealed;
        } else if (!server.unreadable_key.empty()) {
            item["encrypted_api_key"] = server.unreadable_key;  // Its encryption key may come back
        }
        items.push_back(std::move(item));
    }
    return text_of(kVersion, std::move(items));
}

std::string write_plain(const std::vector<RemoteServer>& servers) {
    json items = json::array();
    for (const auto& server : servers) {
        json item = settings(server);
        item["api_key"] = server.api_key;
        items.push_back(std::move(item));
    }
    return text_of(kPlainVersion, std::move(items));
}

}  // namespace snapllm::servers_file
