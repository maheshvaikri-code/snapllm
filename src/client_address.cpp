#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include "snapllm/client_address.h"

#include <algorithm>
#include <cstddef>

namespace snapllm {
namespace {

constexpr AddressBytes kIpv4{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
constexpr int kIpv4Bits = 96;

bool is_ipv4(const AddressBytes& address) { return std::equal(kIpv4.begin(), kIpv4.begin() + 12, address.begin()); }

std::string text_of(const AddressBytes& address) {
    char text[INET6_ADDRSTRLEN]{};
    const bool ipv4 = is_ipv4(address);
    return inet_ntop(ipv4 ? AF_INET : AF_INET6, address.data() + (ipv4 ? 12 : 0), text, sizeof(text)) ? text : "";
}

std::string_view trimmed(std::string_view text) {
    const size_t start = text.find_first_not_of(" \t");
    if (start == std::string_view::npos) return {};
    return text.substr(start, text.find_last_not_of(" \t") - start + 1);
}

bool is_number(std::string_view text, size_t most_digits) {
    return !text.empty() && text.size() <= most_digits &&
           std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::optional<AddressBytes> read_address(std::string_view text) {
    // Some systems read a zone ("%en0") as part of an address
    if (text.empty() || text.size() >= INET6_ADDRSTRLEN || text.find('%') != std::string_view::npos) return std::nullopt;
    const std::string copy(text);
    AddressBytes address = kIpv4;
    if (inet_pton(AF_INET, copy.c_str(), address.data() + 12) == 1) return address;
    if (inet_pton(AF_INET6, copy.c_str(), address.data()) == 1) return address;
    return std::nullopt;
}

}  // namespace

std::optional<AddressBytes> parse_address(std::string_view text) {
    text = trimmed(text);
    if (!text.empty() && text.front() == '[') {
        const size_t end = text.find(']');
        if (end == std::string_view::npos) return std::nullopt;
        const std::string_view port = text.substr(end + 1);
        if (!port.empty() && (port.front() != ':' || !is_number(port.substr(1), 5))) return std::nullopt;
        text = text.substr(1, end - 1);
    } else if (std::count(text.begin(), text.end(), ':') == 1) {
        const size_t colon = text.find(':');
        if (!is_number(text.substr(colon + 1), 5)) return std::nullopt;
        text = text.substr(0, colon);
    }
    return read_address(text.substr(0, text.find('%')));
}

bool Network::contains(const AddressBytes& address) const {
    if (is_ipv4(address) != (bits >= kIpv4Bits && is_ipv4(start))) return false;
    for (int bit = 0; bit < bits; bit += 8) {
        const int rest = std::min(bits - bit, 8);
        const auto mask = static_cast<uint8_t>(0xff << (8 - rest));
        const auto at = static_cast<size_t>(bit / 8);
        if ((start[at] & mask) != (address[at] & mask)) return false;
    }
    return true;
}

std::string Network::text() const {
    const bool ipv4 = bits >= kIpv4Bits && is_ipv4(start);
    return text_of(start) + (bits == 128 ? "" : "/" + std::to_string(ipv4 ? bits - kIpv4Bits : bits));
}

std::optional<Network> parse_network(std::string_view text) {
    text = trimmed(text);
    const size_t slash = text.find('/');
    const auto address = read_address(text.substr(0, slash));
    if (!address) return std::nullopt;
    Network network{*address, 128};
    if (slash == std::string_view::npos) return network;

    const std::string_view length = text.substr(slash + 1);
    if (!is_number(length, 3)) return std::nullopt;
    const bool ipv4 = text.substr(0, slash).find(':') == std::string_view::npos;
    network.bits = std::stoi(std::string(length)) + (ipv4 ? kIpv4Bits : 0);
    if (network.bits > 128) return std::nullopt;
    // "::ffff:10.0.0.0/80" would be neither IPv4 nor IPv6
    if (is_ipv4(*address) && network.bits < kIpv4Bits) return std::nullopt;
    for (int bit = network.bits; bit < 128; ++bit) {
        network.start[static_cast<size_t>(bit / 8)] &= static_cast<uint8_t>(~(0x80 >> (bit % 8)));
    }
    return network;
}

bool is_in(const std::vector<Network>& networks, const AddressBytes& address) {
    return std::any_of(networks.begin(), networks.end(), [&](const Network& network) { return network.contains(address); });
}

bool ClientAddress::is_in(const std::vector<std::string>& networks) const {
    const auto address = known ? parse_address(text) : std::nullopt;
    return address && std::any_of(networks.begin(), networks.end(), [&](const std::string& item) {
        const auto network = parse_network(item);
        return network && network->contains(*address);
    });
}

ClientAddress find_client(const std::string& connected_from, const std::vector<std::string>& forwarded_for,
                          bool other_signs, const std::vector<Network>& trusted_proxies) {
    auto address = parse_address(connected_from);
    if (!address) return {connected_from, false};
    if (!is_in(trusted_proxies, *address)) {
        return {text_of(*address), forwarded_for.empty() && !other_signs};
    }
    if (forwarded_for.empty()) return {text_of(*address), !other_signs};
    for (auto header = forwarded_for.rbegin(); header != forwarded_for.rend(); ++header) {
        std::string_view rest = *header;
        while (true) {
            const size_t comma = rest.rfind(',');
            const auto before = parse_address(comma == std::string_view::npos ? rest : rest.substr(comma + 1));
            if (!before) return {text_of(*address), false};
            address = before;
            if (!is_in(trusted_proxies, *address)) return {text_of(*address), true};
            if (comma == std::string_view::npos) break;
            rest = rest.substr(0, comma);
        }
    }
    return {text_of(*address), true};
}

}  // namespace snapllm
