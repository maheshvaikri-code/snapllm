/**
 * @file reading_limit.h
 * @brief Ends a stream whose client does not read it
 *
 * A reply is sent while the model writes it. If the connection takes no more data, the model waits, and
 * everybody else who wants to use it waits, too.
 */

#pragma once

#include "http_library.h"

#include <chrono>
#include <memory>

namespace snapllm {

/// A single write that does not move on for this long ends the connection.
constexpr int kMaxWriteSeconds = 30;
/// All waiting of one stream together, so that reading a little now and then does not help either.
constexpr std::chrono::seconds kMaxWaitingForReader{60};

/// Call first in a content provider. After too much waiting, the stream counts as closed.
inline void limit_waiting(httplib::DataSink& sink) {
    struct State {
        std::chrono::steady_clock::duration waited{};
        bool ended = false;
    };
    const auto state = std::make_shared<State>();
    sink.write = [state, write = sink.write](const char* data, size_t length) {
        if (state->ended) return false;
        const auto start = std::chrono::steady_clock::now();
        const bool sent = write(data, length);
        state->waited += std::chrono::steady_clock::now() - start;
        state->ended = !sent || state->waited > kMaxWaitingForReader;
        return sent;
    };
    sink.is_writable = [state, writable = sink.is_writable] { return !state->ended && writable(); };
}

}  // namespace snapllm
