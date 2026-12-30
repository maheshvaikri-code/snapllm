/**
 * @file listening_port.h
 * @brief One port for one server
 *
 * Operating systems can let two programs listen on the same port. Requests then reach either of them.
 */

#pragma once

#include <string>

namespace httplib { class Server; }

namespace snapllm {

/// Lets nobody else listen on the port of this server. Call it before the server listens.
void keep_port_alone(httplib::Server& server);

/// Why a server cannot listen there, or nothing if it can.
std::string port_problem(const std::string& host, int port);

}  // namespace snapllm
