/**
 * @file listening_port.h
 * @brief One port for one server
 *
 * Operating systems can let two programs listen on the same port. Requests then reach either of them.
 */

#pragma once

#include <chrono>
#include <string>

namespace httplib { class Server; }

namespace snapllm {

/// Binds the server to a port that nobody else has or gets. Returns what is wrong, or nothing.
std::string take_port(httplib::Server& server, const std::string& host, int port);

/// Why a server cannot listen there, or nothing if it can. Waits for a port that is taken although nobody
/// answers: Linux keeps the port of versions up to 1.18.1 for a minute after they end.
std::string port_problem(const std::string& host, int port, std::chrono::seconds patience = std::chrono::seconds(0));

}  // namespace snapllm
