#include "snapllm/remote_address.h"

#include <iostream>
#include <string>

#ifdef _WIN32
#include <winsock2.h>
#endif

using namespace snapllm;

namespace {
int failures = 0;

void check(bool condition, const std::string& name) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL " << name << std::endl;
}

std::string read(const std::string& text) {
    std::string error;
    const auto url = parse_server_url(text, error);
    check(url.has_value() == error.empty(), "error matches the result: " + text);
    return url ? url->text() : "";
}

AddressKind ipv4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return classify_address({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, a, b, c, d});
}

/// Fails if the address may be used.
std::string refused(const std::string& text, bool internet = true) {
    std::string error;
    const auto url = parse_server_url(text, error);
    if (!url) return "not an address";
    return resolve_allowed(*url, internet, error) ? "" : error;
}
}  // namespace

int main() {
    check(read("http://10.0.0.5:8000") == "http://10.0.0.5:8000", "plain");
    check(read("http://gpu-box:8000/v1/") == "http://gpu-box:8000", "/v1 is dropped");
    check(read("https://example.com/openai/v1") == "https://example.com:443/openai", "path is kept");
    check(read("http://[fd12::1]:30000/") == "http://[fd12::1]:30000", "IPv6");
    check(read("http://host") == "http://host:80", "default port");
    for (const char* bad : {"", "gpu-box:8000", "ftp://host", "file:///etc/passwd", "http://", "http://:80",
                            "http://user:secret@host", "http://host:0", "http://host:70000", "http://host:8a",
                            "http://host/a?b=c", "http://host/#a", "http://ho st", "http://host\r\nX: y",
                            "http://[::1", "http://::1", "http://[::1]x:80", "http://host/%2e", "http://a:b:80"}) {
        check(read(bad).empty(), std::string("refused: ") + bad);
    }

    check(ipv4(127, 0, 0, 1) == AddressKind::ThisComputer, "loopback");
    for (const auto& kind : {ipv4(10, 1, 2, 3), ipv4(172, 16, 0, 1), ipv4(172, 31, 9, 9),
                             ipv4(192, 168, 1, 20), ipv4(100, 64, 0, 1)}) {
        check(kind == AddressKind::PrivateNetwork, "private");
    }
    for (const auto& kind : {ipv4(8, 8, 8, 8), ipv4(172, 32, 0, 1), ipv4(100, 128, 0, 1), ipv4(192, 169, 0, 1)}) {
        check(kind == AddressKind::Internet, "internet");
    }
    for (const auto& kind : {ipv4(169, 254, 169, 254), ipv4(0, 0, 0, 0), ipv4(224, 0, 0, 1),
                             ipv4(255, 255, 255, 255), ipv4(100, 100, 100, 200)}) {
        check(kind == AddressKind::Forbidden, "forbidden");
    }
    using Bytes = std::array<uint8_t, 16>;
    check(classify_address(Bytes{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}) == AddressKind::ThisComputer, "::1");
    check(classify_address(Bytes{}) == AddressKind::Forbidden, "::");
    check(classify_address(Bytes{0xfd, 0x12}) == AddressKind::PrivateNetwork, "fd12::");
    check(classify_address(Bytes{0xfe, 0x80}) == AddressKind::Forbidden, "fe80::");
    check(classify_address(Bytes{0xfd, 0, 0x0e, 0xc2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0x54}) ==
              AddressKind::Forbidden, "AWS metadata over IPv6");
    check(classify_address(Bytes{0, 0x64, 0xff, 0x9b, 0, 0, 0, 0, 0, 0, 0, 0, 169, 254, 169, 254}) ==
              AddressKind::Forbidden, "metadata through NAT64");
    check(classify_address(Bytes{0x20, 0x02, 127, 0, 0, 1}) == AddressKind::Forbidden, "loopback through 6to4");
    check(classify_address(Bytes{0x26, 0x06, 0x47}) == AddressKind::Internet, "public IPv6");

#ifdef _WIN32
    // The lookup needs it. In the server the HTTP library does this.
    WSADATA winsock;
    check(WSAStartup(MAKEWORD(2, 2), &winsock) == 0, "Winsock");
#endif
    check(refused("http://127.0.0.1:8000").empty(), "local server");
    check(refused("http://192.168.1.20:8000").empty(), "private server");
    check(!refused("http://169.254.169.254").empty(), "cloud metadata");
    check(!refused("https://169.254.169.254").empty(), "cloud metadata with https");
    check(!refused("http://8.8.8.8").empty(), "internet without https");
    check(refused("https://8.8.8.8").empty(), "internet with https");
    check(!refused("http://2852039166").empty(), "metadata address as one number");
    check(!refused("http://0").empty(), "0 is not a way to this computer");
    check(refused("https://8.8.8.8", true).empty(), "a provider");
    check(refused("https://8.8.8.8", false).find("cloud provider") != std::string::npos, "the internet needs permission");
    check(refused("http://10.0.0.5", false).empty(), "private networks do not");

    if (failures == 0) std::cout << "All remote address tests passed" << std::endl;
    return failures == 0 ? 0 : 1;
}
