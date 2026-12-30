#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/listening_port.h"

#include <memory>

namespace snapllm {
namespace {

#ifndef _WIN32
/// On macOS, a server on one address of the computer can take the port from one on all addresses, and
/// the other way round. So this also has to be asked. Windows refuses both.
bool somebody_answers(const std::string& host, int port) {
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    const std::string address = host == "0.0.0.0" ? "127.0.0.1" : host == "::" ? "::1" : host;
    if (getaddrinfo(address.c_str(), std::to_string(port).c_str(), &hints, &found) != 0) return false;
    const std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> all(found, freeaddrinfo);
    for (const auto* one = found; one; one = one->ai_next) {
        const int connection = socket(one->ai_family, one->ai_socktype, one->ai_protocol);
        if (connection < 0) continue;
        const bool answers = connect(connection, one->ai_addr, one->ai_addrlen) == 0;  // At once: it is this computer
        close(connection);
        if (answers) return true;
    }
    return false;
}
#endif

}  // namespace

void keep_port_alone(httplib::Server& server) {
    server.set_socket_options([](socket_t socket) {
#ifdef _WIN32
        httplib::set_socket_opt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
        httplib::set_socket_opt(socket, SOL_SOCKET, SO_REUSEADDR, 1);  // Only for a port whose last server has ended
#endif
    });
}

std::string port_problem(const std::string& host, int port) {
#ifndef _WIN32
    if (somebody_answers(host, port)) {
        return "Port " + std::to_string(port) + " is already in use, maybe by another SnapLLM. Stop it, or choose another port with --port.";
    }
#endif
    httplib::Server probe;
    keep_port_alone(probe);
    const bool free = probe.bind_to_port(host, port);
    probe.stop();  // Its destructor does not close the port
    if (free) return {};
    return "SnapLLM cannot listen on " + host + ":" + std::to_string(port) +
           ". Another program may use this port, or the address does not belong to this computer. Choose another port with --port.";
}

}  // namespace snapllm
