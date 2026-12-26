/**
 * @file http_library.h
 * @brief cpp-httplib with the settings that SnapLLM uses
 *
 * Every file that needs httplib must include this header, before any other:
 * the settings have to be the same everywhere, and on Windows the socket headers
 * have to come before windows.h.
 */

#pragma once

// httplib configuration - MUST come before including httplib.h
#define CPPHTTPLIB_FORM_URL_ENCODED_PAYLOAD_MAX_LENGTH 1048576  // 1MB
#define CPPHTTPLIB_LISTEN_BACKLOG 512
#define CPPHTTPLIB_TCP_NODELAY true
#define CPPHTTPLIB_THREAD_POOL_COUNT 8  // Cap HTTP threads (inference serialized by semaphore)

// Windows socket headers need to come before httplib on Windows
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#pragma comment(lib, "ws2_32.lib")
#endif

// SNAPLLM_HTTPS in CMake; needed to connect to https:// servers
#ifdef SNAPLLM_HAS_HTTPS
#define CPPHTTPLIB_OPENSSL_SUPPORT
#endif

#include "cpp-httplib/httplib.h"
