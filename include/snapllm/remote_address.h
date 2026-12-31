/**
 * @file remote_address.h
 * @brief Which addresses SnapLLM may connect to
 */

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace snapllm {

/// The parts of a server address such as "http://192.168.1.20:8000".
struct ServerUrl {
    bool https = false;
    std::string host;          ///< Name or IP address, without brackets
    int port = 0;
    std::string path;          ///< Empty, or like "/openai"

    std::string origin() const;
    std::string text() const { return origin() + path; }
};

/// Reads an address. A "/v1" at the end is dropped, since clients add it themselves.
std::optional<ServerUrl> parse_server_url(const std::string& text, std::string& error);

enum class AddressKind {
    ThisComputer,
    PrivateNetwork,            ///< Also VPNs that use the shared 100.64.0.0/10 range
    Internet,
    Forbidden                  ///< Link-local, cloud metadata, multicast and unspecified
};

/// `bytes` is an IPv6 address; IPv4 is given in its mapped form (::ffff:a.b.c.d).
AddressKind classify_address(const std::array<uint8_t, 16>& bytes);

/// Looks the host up and returns an IP address that may be used. Connect to that
/// address, not to the name: it could lead elsewhere a moment later. Addresses on the
/// internet need `internet` and https.
std::optional<std::string> resolve_allowed(const ServerUrl& url, bool internet, std::string& error);

/// The same, but for at most 5 seconds, and only until `stopped` returns true.
std::optional<std::string> resolve_soon(const ServerUrl& url, bool internet, const std::function<bool()>& stopped,
                                        std::string& error);

}  // namespace snapllm
