#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/listening_port.h"

#include <iostream>
#include <memory>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#endif

namespace snapllm {
namespace {

using Addresses = std::unique_ptr<addrinfo, decltype(&freeaddrinfo)>;

Addresses addresses_of(const std::string& host, int port) {
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &found) != 0) found = nullptr;
    return Addresses(found, freeaddrinfo);
}

void use_alone(socket_t socket) {
#ifdef _WIN32
    httplib::set_socket_opt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
    httplib::set_socket_opt(socket, SOL_SOCKET, SO_REUSEADDR, 1);  // Only for a port whose last server has ended
#endif
}

enum class Port { free, used, unusable };

/// Takes the port for a moment. It does not listen, so no request arrives here.
Port try_port(const std::string& host, int port) {
    const auto all = addresses_of(host, port);
    auto result = Port::unusable;
    for (const auto* one = all.get(); one; one = one->ai_next) {
        const socket_t probe = ::socket(one->ai_family, one->ai_socktype, one->ai_protocol);
        if (probe == INVALID_SOCKET) continue;
        use_alone(probe);
        const bool bound = ::bind(probe, one->ai_addr, static_cast<socklen_t>(one->ai_addrlen)) == 0;
#ifdef _WIN32
        // Windows says "access denied" if a server on other addresses has the port alone
        const int problem = bound ? 0 : WSAGetLastError();
        const bool used = problem == WSAEADDRINUSE || problem == WSAEACCES;
#else
        const bool used = !bound && errno == EADDRINUSE;
#endif
        httplib::detail::close_socket(probe);
        if (bound) return Port::free;
        if (used) result = Port::used;
    }
    return result;
}

#ifndef _WIN32
/// On macOS, a server on one address of the computer can take the port from one on all addresses, and
/// the other way round. And "localhost" has two addresses. So this also has to be asked. Windows refuses
/// the first, and needs seconds to say that nobody answers.
bool somebody_answers(const std::string& host, int port) {
    std::vector<std::string> hosts{host};
    if (host == "0.0.0.0" || host == "::" || host == "127.0.0.1" || host == "::1") hosts = {"127.0.0.1", "::1"};
    for (const auto& name : hosts) {
        const auto all = addresses_of(name, port);
        for (const auto* one = all.get(); one; one = one->ai_next) {
            const int connection = ::socket(one->ai_family, one->ai_socktype, one->ai_protocol);
            if (connection < 0) continue;
            fcntl(connection, F_SETFL, O_NONBLOCK);
            bool answers = ::connect(connection, one->ai_addr, one->ai_addrlen) == 0;
            if (!answers && errno == EINPROGRESS) {
                pollfd wait{connection, POLLOUT, 0};
                int problem = 0;
                socklen_t size = sizeof(problem);
                // This computer refuses at once if nobody listens. Silence is a server with too much to do.
                answers = poll(&wait, 1, 1000) == 0 ||
                          (getsockopt(connection, SOL_SOCKET, SO_ERROR, &problem, &size) == 0 && problem == 0);
            }
            close(connection);
            if (answers) return true;
        }
    }
    return false;
}
#endif

}  // namespace

std::string take_port(httplib::Server& server, const std::string& host, int port) {
#ifdef __APPLE__
    // Without any option macOS refuses each overlap, also with a server that starts at the same moment. It also
    // refuses a port with old connections, so there is a second attempt. Not on Linux: it refuses overlaps
    // anyway, and connections of a server without the option keep the port for a minute.
    server.set_socket_options([](socket_t) {});
    if (!somebody_answers(host, port) && server.bind_to_port(host, port)) return {};
    server.stop();  // After a failed attempt it refuses all others until then
#endif
    if (auto problem = port_problem(host, port); !problem.empty()) return problem;
    server.set_socket_options(use_alone);
    if (server.bind_to_port(host, port)) return {};
    return "SnapLLM cannot listen on " + host + ":" + std::to_string(port) + ". Somebody else has just taken this port.";
}

std::string port_problem(const std::string& host, int port, std::chrono::seconds patience) {
    const std::string number = std::to_string(port);
#ifdef _WIN32
    const char* const by = "maybe by another SnapLLM or by Windows itself";
#else
    const char* const by = "maybe by another SnapLLM";
#endif
    const std::string used = "Port " + number + " is already in use, " + by + ". Stop it, or choose another port with --port.";
    auto state = try_port(host, port);
#ifndef _WIN32
    const auto end = std::chrono::steady_clock::now() + patience;
    for (bool told = false; state == Port::used && std::chrono::steady_clock::now() < end; state = try_port(host, port)) {
        if (somebody_answers(host, port)) return used;
        if (!told) std::cerr << "[Server] Port " << number << " is not free yet. Waiting for up to " << patience.count() << " seconds" << std::endl;
        told = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    // Not before: an address of another computer may not answer for minutes
    if (state == Port::free && somebody_answers(host, port)) return used;
#else
    (void)patience;
#endif
    if (state == Port::used) return used;
    if (state == Port::free) return {};
    return "SnapLLM cannot listen on " + host + ":" + number +
           ". The address may not belong to this computer, or the system does not allow this port. Choose others with --host and --port.";
}

}  // namespace snapllm
