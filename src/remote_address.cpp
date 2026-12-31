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
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include "snapllm/remote_address.h"

#include "snapllm/server_security.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>

namespace snapllm {
namespace {

constexpr size_t kMaximumUrlBytes = 2048;

bool starts_with(const std::string& text, const std::string& start) {
    return text.compare(0, start.size(), start) == 0;
}

std::array<uint8_t, 16> address_bytes(const sockaddr* address) {
    std::array<uint8_t, 16> bytes{};
    if (address->sa_family == AF_INET6) {
        std::memcpy(bytes.data(), &reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr, 16);
    } else {
        bytes[10] = bytes[11] = 0xff;
        std::memcpy(bytes.data() + 12, &reinterpret_cast<const sockaddr_in*>(address)->sin_addr, 4);
    }
    return bytes;
}

AddressKind classify_ipv4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    if (a == 127) return AddressKind::ThisComputer;
    // Alibaba Cloud's metadata service is inside the shared range
    if (a == 100 && b == 100 && c == 100 && d == 200) return AddressKind::Forbidden;
    if (a == 10 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) ||
        (a == 100 && b >= 64 && b < 128)) {
        return AddressKind::PrivateNetwork;
    }
    if (a == 0 || a >= 224 || (a == 169 && b == 254)) return AddressKind::Forbidden;
    return AddressKind::Internet;
}

}  // namespace

std::string ServerUrl::origin() const {
    const std::string name = host.find(':') == std::string::npos ? host : "[" + host + "]";
    return (https ? "https://" : "http://") + name + ":" + std::to_string(port);
}

std::optional<ServerUrl> parse_server_url(const std::string& text, std::string& error) {
    error = "The address must look like http://192.168.1.20:8000";
    if (text.size() > kMaximumUrlBytes ||
        std::any_of(text.begin(), text.end(), [](unsigned char c) { return c <= 0x20 || c >= 0x7f; })) {
        return std::nullopt;
    }
    ServerUrl url;
    size_t start = 0;
    if (starts_with(text, "https://")) {
        url.https = true;
        start = 8;
    } else if (starts_with(text, "http://")) {
        start = 7;
    } else {
        return std::nullopt;
    }
    if (text.find_first_of("?#\\%", start) != std::string::npos) return std::nullopt;
    const size_t slash = std::min(text.find('/', start), text.size());
    std::string authority = text.substr(start, slash - start);
    if (authority.find('@') != std::string::npos) {
        error = "The address must not contain a user name or password. Use the API key field.";
        return std::nullopt;
    }

    std::string port;
    const size_t colon = authority.rfind(':');
    const bool bracketed = !authority.empty() && authority.front() == '[';
    const size_t bracket = authority.find(']');
    if (bracketed && bracket == std::string::npos) return std::nullopt;
    if (colon != std::string::npos && (!bracketed || colon > bracket)) {
        if (bracketed && colon != bracket + 1) return std::nullopt;
        port = authority.substr(colon + 1);
        authority.erase(colon);
        if (port.empty() || port.size() > 5 ||
            !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            return std::nullopt;
        }
    }
    if (bracketed) {
        if (authority.back() != ']') return std::nullopt;
        authority = authority.substr(1, authority.size() - 2);
    } else if (authority.find(':') != std::string::npos) {
        return std::nullopt;
    }
    if (!security::is_valid_bind_host(authority)) return std::nullopt;
    url.host = authority;
    url.port = port.empty() ? (url.https ? 443 : 80) : std::stoi(port);
    if (url.port < 1 || url.port > 65535) return std::nullopt;

    url.path = text.substr(slash);
    const auto drop_slashes = [&] {
        while (!url.path.empty() && url.path.back() == '/') url.path.pop_back();
    };
    drop_slashes();
    if (url.path.size() >= 3 && url.path.compare(url.path.size() - 3, 3, "/v1") == 0) {
        url.path.erase(url.path.size() - 3);
        drop_slashes();
    }
    error.clear();
    return url;
}

AddressKind classify_address(const std::array<uint8_t, 16>& bytes) {
    const auto zeros = [&](size_t count) {
        return std::all_of(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(count),
                           [](uint8_t byte) { return byte == 0; });
    };
    const auto embedded = [&](size_t at) {
        return classify_ipv4(bytes[at], bytes[at + 1], bytes[at + 2], bytes[at + 3]);
    };
    if (zeros(10) && bytes[10] == 0xff && bytes[11] == 0xff) return embedded(12);
    if (zeros(15) && bytes[15] == 1) return AddressKind::ThisComputer;
    if (zeros(12)) return AddressKind::Forbidden;  // Unspecified, and the old IPv4 form
    // Addresses that lead to an IPv4 address through a translator
    const std::array<uint8_t, 4> nat64{0x00, 0x64, 0xff, 0x9b};
    if (std::equal(nat64.begin(), nat64.end(), bytes.begin())) {
        return embedded(12) == AddressKind::Internet ? AddressKind::Internet : AddressKind::Forbidden;
    }
    if (bytes[0] == 0x20 && bytes[1] == 0x02) {  // 6to4
        return embedded(2) == AddressKind::Internet ? AddressKind::Internet : AddressKind::Forbidden;
    }
    const std::array<uint8_t, 16> aws_metadata{0xfd, 0x00, 0x0e, 0xc2, 0, 0, 0, 0,
                                               0, 0, 0, 0, 0, 0, 0x02, 0x54};
    if (bytes == aws_metadata) return AddressKind::Forbidden;
    if ((bytes[0] & 0xfe) == 0xfc) return AddressKind::PrivateNetwork;
    if ((bytes[0] & 0xe0) == 0x20) return AddressKind::Internet;
    return AddressKind::Forbidden;
}

std::optional<std::string> resolve_allowed(const ServerUrl& url, bool internet, std::string& error) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(url.host.c_str(), nullptr, &hints, &found) != 0 || !found) {
        error = "The name '" + url.host + "' was not found";
        return std::nullopt;
    }
    const std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> owner(found, &freeaddrinfo);

    // The connection uses the address that was checked here, so it is safe to skip
    // others. Names such as "my-pc.local" often have a link-local address as well.
    std::string first;
    std::string first_ipv4;
    error = "The name '" + url.host + "' was not found";
    for (const addrinfo* item = found; item; item = item->ai_next) {
        if (item->ai_family != AF_INET && item->ai_family != AF_INET6) continue;
        const AddressKind kind = classify_address(address_bytes(item->ai_addr));
        if (kind == AddressKind::Forbidden) {
            error = "SnapLLM does not connect to this kind of address";
            continue;
        }
        if (kind == AddressKind::Internet && !internet) {
            error = "This address is on the internet. Connect it as a cloud provider.";
            continue;
        }
        if (kind == AddressKind::Internet && !url.https) {
            error = "Servers outside your own network need an https:// address, because "
                    "others could read your chats and the API key on the way";
            continue;
        }
        char text[INET6_ADDRSTRLEN] = {};
        const void* address = item->ai_family == AF_INET
            ? static_cast<const void*>(&reinterpret_cast<const sockaddr_in*>(item->ai_addr)->sin_addr)
            : static_cast<const void*>(&reinterpret_cast<const sockaddr_in6*>(item->ai_addr)->sin6_addr);
        if (!inet_ntop(item->ai_family, address, text, sizeof(text))) continue;
        if (first.empty()) first = text;
        if (first_ipv4.empty() && item->ai_family == AF_INET) first_ipv4 = text;
    }
    // Model servers often listen on IPv4 only, also when "localhost" has both
    const std::string chosen = first_ipv4.empty() ? first : first_ipv4;
    if (chosen.empty()) return std::nullopt;
    error.clear();
    return chosen;
}

constexpr auto kLongestLookup = std::chrono::seconds(5);

/// resolve_allowed can take minutes and cannot be ended early. A lookup that takes
/// too long goes on alone and is forgotten.
std::optional<std::string> resolve_soon(const ServerUrl& url, bool internet, const std::function<bool()>& stopped,
                                        std::string& error) {
    struct Lookup {
        std::mutex mutex;
        std::condition_variable done;
        bool finished = false;
        std::optional<std::string> address;
        std::string error;
    };
    static std::atomic<int> running{0};
    constexpr int kMaxRunning = 128;
    error = "The name of the server could not be looked up in time";
    if (running.fetch_add(1) >= kMaxRunning) {
        running.fetch_sub(1);
        return std::nullopt;
    }
    const auto lookup = std::make_shared<Lookup>();
    try {
        std::thread([lookup, url, internet] {
            std::string problem;
            std::optional<std::string> address;
            try {
                address = resolve_allowed(url, internet, problem);
            } catch (const std::exception& failure) {
                problem = failure.what();
            }
            running.fetch_sub(1);
            std::lock_guard<std::mutex> lock(lookup->mutex);
            lookup->address = std::move(address);
            lookup->error = std::move(problem);
            lookup->finished = true;
            lookup->done.notify_all();
        }).detach();
    } catch (const std::system_error&) {
        running.fetch_sub(1);
        return std::nullopt;
    }
    const auto end = std::chrono::steady_clock::now() + kLongestLookup;
    std::unique_lock<std::mutex> lock(lookup->mutex);
    while (!lookup->finished) {
        if (stopped() || std::chrono::steady_clock::now() >= end) return std::nullopt;
        lookup->done.wait_for(lock, std::chrono::milliseconds(100));
    }
    error = lookup->error;
    return lookup->address;
}

}  // namespace snapllm
