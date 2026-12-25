#pragma once

#include <algorithm>
#include <thread>

namespace snapllm {

/**
 * Threads to use for inference: `wanted`, but never more than the machine has
 * cores. ggml's threads wait for each other actively, so with one too many
 * every step waits for a thread that is not running.
 */
inline int inference_threads(int wanted) {
    const auto cores = static_cast<int>(std::thread::hardware_concurrency());
    return std::max(1, cores > 0 ? std::min(wanted, cores) : wanted);
}

}  // namespace snapllm
