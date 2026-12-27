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

/// A model that may be used although it costs money. Prices are US dollars per million tokens.
struct CloudModel {
    std::string name;
    double input_price = 0.0;
    double cached_price = 0.0;          ///< Input that the provider still had in memory
    double output_price = 0.0;

    double cost(size_t input, size_t cached, size_t output) const;
};

struct RemoteServer {
    std::string name;
    std::string url;
    std::string api_key;                ///< Never sent to clients or logged
    bool enabled = true;
    int parallel = 8;                   ///< Chats it can answer at the same time
    std::string unreadable_key;         ///< The stored key, if it could not be decrypted

    /// Outside this network. Then only `cloud_models` can be used, and only while cloud
    /// providers are allowed.
    bool cloud = false;
    std::vector<CloudModel> cloud_models;
    double monthly_budget = 0.0;        ///< US dollars, 0 for no limit

    bool has_api_key() const { return !api_key.empty() || !unreadable_key.empty(); }
};

namespace servers_file {

constexpr size_t kMaxServers = 50;
constexpr int kMaxParallel = 1000;
constexpr size_t kMaxCloudModels = 200;
constexpr double kMaxPrice = 100000.0;
constexpr double kMaxBudget = 1e9;

/// Explains what is wrong with the settings, or returns an empty text.
std::string check(const RemoteServer& server);

struct Content {
    std::vector<RemoteServer> servers;
    bool plain_keys = false;            ///< Written before keys were encrypted
};
/// Throws if the text is not valid. The error does not quote it.
Content read(const std::string& text, encryption::SecretBox& secrets);
constexpr int kVersion = 2;                 ///< Of the file, see saved_file.h

/// API keys are encrypted for this computer and for the address of their server, so
/// that a changed file cannot send them elsewhere.
std::optional<std::string> write(const std::vector<RemoteServer>& servers, encryption::SecretBox& secrets,
                                 std::string& error);
/// With readable API keys. Only for the inside of an encrypted backup.
std::string write_plain(const std::vector<RemoteServer>& servers);

}  // namespace servers_file
}  // namespace snapllm
