// Where requests come from, and which networks have an address.
#include "snapllm/client_address.h"

#include <iostream>
#include <string>
#include <vector>

namespace {

using namespace snapllm;

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

bool in(const std::string& network, const std::string& address) {
    const auto parsed = parse_network(network);
    const auto bytes = parse_address(address);
    expect(parsed && bytes, "readable: " + network + " and " + address);
    return parsed && bytes && parsed->contains(*bytes);
}

std::vector<Network> networks(const std::vector<std::string>& texts) {
    std::vector<Network> result;
    for (const auto& text : texts) result.push_back(parse_network(text).value());
    return result;
}

std::string client(const std::string& from, const std::vector<std::string>& forwarded,
                   const std::vector<std::string>& trusted, bool other_signs = false) {
    const auto found = find_client(from, forwarded, other_signs, networks(trusted));
    return found.text + (found.known ? "" : " ?");
}

void check_networks() {
    for (const auto& [text, shown] : std::vector<std::pair<std::string, std::string>>{
             {"10.0.0.5", "10.0.0.5"}, {" 10.1.2.3/8 ", "10.0.0.0/8"}, {"192.168.1.77/25", "192.168.1.0/25"},
             {"0.0.0.0/0", "0.0.0.0/0"}, {"10.0.0.5/32", "10.0.0.5"}, {"::1", "::1"}, {"2001:DB8:1::/33", "2001:db8::/33"},
             {"::/0", "::/0"}, {"::ffff:10.0.0.0/104", "10.0.0.0/8"}, {"::ffff:10.0.0.5", "10.0.0.5"}}) {
        const auto network = parse_network(text);
        expect(network && network->text() == shown, text + " is shown as " + (network ? network->text() : "nothing"));
    }
    for (const char* wrong : {"", " ", "10.0.0", "10.0.0.0/33", "10.0.0.0/", "10.0.0.0/-1", "10.0.0.0/8/8", "::/129", "10.0.0.0/1e1",
                              "example.com", "localhost", "*", "10.0.0.256", "10.0.0.1:80", "[::1]", "fe80::1%en0", "::ffff:10.0.0.0/80",
                              "10.0.0.0/0008", "010.0.0.1/ 8", "1111:2222:3333:4444:5555:6666:7777:8888:9999"}) {
        expect(!parse_network(wrong), std::string("not a network: ") + wrong);
    }
    expect(in("10.0.0.0/8", "10.255.0.1") && !in("10.0.0.0/8", "11.0.0.1"), "whole bytes");
    expect(in("192.168.1.0/25", "192.168.1.127") && !in("192.168.1.0/25", "192.168.1.128"), "parts of a byte");
    expect(in("10.0.0.5", "10.0.0.5") && !in("10.0.0.5", "10.0.0.4"), "one address");
    expect(in("10.0.0.0/8", "::ffff:10.0.0.1"), "IPv4 on an IPv6 socket");
    expect(in("0.0.0.0/0", "8.8.8.8") && !in("0.0.0.0/0", "2001:db8::1"), "all of IPv4 is not IPv6");
    expect(in("::/0", "2001:db8::1") && !in("::/0", "8.8.8.8"), "all of IPv6 is not IPv4");
    expect(in("2001:db8::/33", "2001:db8:7fff::1") && !in("2001:db8::/33", "2001:db8:8000::1"), "IPv6");
}

void check_clients() {
    expect(client("10.0.0.5", {}, {}) == "10.0.0.5", "a direct connection");
    expect(client("::ffff:10.0.0.5", {}, {}) == "10.0.0.5", "the short form is shown");
    expect(client("10.0.0.5", {"1.2.3.4"}, {}) == "10.0.0.5 ?", "a claim by an unknown proxy does not count");
    expect(client("10.0.0.5", {}, {}, true) == "10.0.0.5 ?", "other signs of a proxy");
    expect(client("127.0.0.1", {"1.2.3.4"}, {"127.0.0.1"}) == "1.2.3.4", "one proxy");
    expect(client("127.0.0.1", {"10.0.0.1, 1.2.3.4"}, {"127.0.0.1"}) == "1.2.3.4", "what the client made up does not count");
    expect(client("127.0.0.1", {"6.6.6.6, 1.2.3.4,10.0.0.9"}, {"127.0.0.1", "10.0.0.0/8"}) == "1.2.3.4", "two proxies");
    expect(client("127.0.0.1", {"6.6.6.6", "1.2.3.4", "10.0.0.9"}, {"127.0.0.1", "10.0.0.0/8"}) == "1.2.3.4", "several headers");
    expect(client("127.0.0.1", {"10.0.0.7, 10.0.0.9"}, {"127.0.0.1", "10.0.0.0/8"}) == "10.0.0.7", "only trusted ones");
    expect(client("127.0.0.1", {"1.2.3.4:5678"}, {"127.0.0.1"}) == "1.2.3.4", "with a port");
    expect(client("127.0.0.1", {"[2001:db8::1]:5678"}, {"127.0.0.1"}) == "2001:db8::1", "IPv6 with a port");
    for (const char* wrong : {"", "unknown", "1.2.3.4,", "1.2.3.4, _hidden", "1.2.3.4:x", "[::1", "[::1]x"}) {
        expect(client("127.0.0.1", {wrong}, {"127.0.0.1"}) == "127.0.0.1 ?", std::string("unreadable: ") + wrong);
    }
    expect(client("127.0.0.1", {}, {"127.0.0.1"}) == "127.0.0.1", "a program next to the proxy");
    expect(client("127.0.0.1", {}, {"127.0.0.1"}, true) == "127.0.0.1 ?", "a proxy that sends other headers");
    expect(client("fe80::1%en0", {}, {}) == "fe80::1", "a zone");
    expect(client("batch", {}, {}) == "batch ?", "no address");

    const ClientAddress known{"10.0.0.5", true};
    expect(known.is_in({"192.168.0.0/16", "10.0.0.0/8"}) && !known.is_in({"192.168.0.0/16"}) && !known.is_in({}), "in a list");
    expect(!(ClientAddress{"10.0.0.5", false}).is_in({"10.0.0.0/8"}), "an unknown client is in no network");
}

}  // namespace

int main() {
    check_networks();
    check_clients();
    if (failures == 0) std::cout << "All client address tests passed\n";
    return failures == 0 ? 0 : 1;
}
