/**
 * @file servers_file.h
 * @brief How the settings of other servers are stored
 */

#pragma once

#include "snapllm/encryption.h"

#include <optional>
#include <string>
#include <vector>

namespace snapllm {

struct RemoteServer {
    std::string name;
    std::string url;
    std::string api_key;                ///< Never sent to clients or logged
    bool enabled = true;
    int parallel = 8;                   ///< Chats it can answer at the same time
    std::string unreadable_key;         ///< The stored key, if it could not be decrypted

    bool has_api_key() const { return !api_key.empty() || !unreadable_key.empty(); }
};

namespace servers_file {

constexpr size_t kMaxServers = 50;
constexpr int kMaxParallel = 1000;

/// Explains what is wrong with the settings, or returns an empty text.
std::string check(const RemoteServer& server);

struct Content {
    std::vector<RemoteServer> servers;
    bool plain_keys = false;            ///< Written before keys were encrypted
};
/// Throws if the text is not valid. The error does not quote it.
Content read(const std::string& text, encryption::SecretBox& secrets);

/// API keys are encrypted for this computer and for the address of their server, so
/// that a changed file cannot send them elsewhere.
std::optional<std::string> write(const std::vector<RemoteServer>& servers, encryption::SecretBox& secrets,
                                 std::string& error);
/// With readable API keys. Only for the inside of an encrypted backup.
std::string write_plain(const std::vector<RemoteServer>& servers);

}  // namespace servers_file
}  // namespace snapllm
