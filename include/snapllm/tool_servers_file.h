/**
 * @file tool_servers_file.h
 * @brief How the settings of tool servers are stored
 */

#pragma once

#include "snapllm/encryption.h"
#include "snapllm/mcp.h"

#include <optional>
#include <string>
#include <vector>

namespace snapllm {

struct ToolServer {
    std::string name;
    std::string url;
    std::string api_key;                ///< Never sent to clients or logged
    std::string unreadable_key;         ///< The stored key, if it could not be decrypted
    bool enabled = true;
    bool internet = false;              ///< Outside this network
    std::vector<mcp::Tool> allowed;     ///< As the admin saw them

    bool has_api_key() const { return !api_key.empty() || !unreadable_key.empty(); }
};

namespace tool_servers_file {
constexpr int kVersion = 1;             ///< Of the file, see saved_file.h
constexpr size_t kMaxServers = 50;

std::string check(const ToolServer& server);
/// Throws if the text is not valid. Also reads a list with readable keys, from a backup.
std::vector<ToolServer> read(const std::string& text, encryption::SecretBox& secrets);
/// Keys are encrypted for the address of their server.
std::optional<std::string> write(const std::vector<ToolServer>& servers, encryption::SecretBox& secrets, std::string& error);
/// With readable keys. Only for the inside of an encrypted backup.
std::string write_plain(const std::vector<ToolServer>& servers);
}  // namespace tool_servers_file

}  // namespace snapllm
