/**
 * @file client_address.h
 * @brief Where a request comes from, and whether it is in an allowed network
 */

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace snapllm {

/// An IPv6 address; IPv4 is given in its mapped form (::ffff:a.b.c.d).
using AddressBytes = std::array<uint8_t, 16>;

/// Reads "10.0.0.5" or "2001:db8::1", also with a port or a zone, as some proxies send them.
std::optional<AddressBytes> parse_address(std::string_view text);

/// One address, or all that start with the same bits.
struct Network {
    AddressBytes start{};
    int bits = 128;            ///< Of the 128, so an IPv4 network has 96 or more

    /// IPv4 addresses are only in IPv4 networks: "::/0" does not mean them.
    bool contains(const AddressBytes& address) const;
    std::string text() const;  ///< "10.0.0.0/8", or without "/" for one address
};

/// Reads "10.0.0.0/8" or an address. "10.1.2.3/8" becomes "10.0.0.0/8".
std::optional<Network> parse_network(std::string_view text);

bool is_in(const std::vector<Network>& networks, const AddressBytes& address);

struct ClientAddress {
    std::string text;          ///< For logs
    bool known = false;        ///< False if a proxy that is not trusted may hide the client

    /// Whether one of these networks has the client. An unknown client is in none.
    bool is_in(const std::vector<std::string>& networks) const;
};

/// Finds the client behind trusted proxies. Each proxy adds the address it saw to the end of
/// X-Forwarded-For, and everything before that can be made up. So the last address that is
/// not a trusted proxy counts.
/// @param forwarded_for The X-Forwarded-For headers, in their order
/// @param other_signs Whether another header shows that there is a proxy
ClientAddress find_client(const std::string& connected_from, const std::vector<std::string>& forwarded_for,
                          bool other_signs, const std::vector<Network>& trusted_proxies);

}  // namespace snapllm
