/**
 * @file gpu_offload.h
 * @brief Chooses how much of a model to place on the GPU
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <string>

namespace snapllm {

/// Passed to llama.cpp to put every layer, and the output layer, on the GPU.
constexpr int kAllGpuLayers = 999;

/// Assumed for a GPU that does not report its memory.
constexpr std::size_t kUnknownGpuMb = 7000;

/**
 * Layers of a model that fit in the GPU memory that is free right now.
 *
 * A fifth of that memory, 4 GB at most, stays free for conversation caches and
 * compute buffers. A model that does not fit is split in proportion to its size.
 */
inline int layers_that_fit(std::size_t model_mb, std::size_t free_mb, int layer_count) {
    const std::size_t reserve_mb = std::min<std::size_t>(free_mb / 5, 4096);
    const std::size_t usable_mb = free_mb - reserve_mb;
    if (model_mb <= usable_mb) {
        return kAllGpuLayers;
    }
    const double share = static_cast<double>(usable_mb) / static_cast<double>(model_mb);
    return static_cast<int>(share * std::max(layer_count, 0));
}

struct GpuMemory {
    std::size_t free_mb = 0;
    std::size_t total_mb = 0;        // 0 without a GPU
    std::size_t first_total_mb = 0;  // Of the first GPU, which image models use alone
    std::string name;
};

/**
 * GPU memory as reported by CUDA, Metal, Vulkan or ROCm, of the GPUs that llama.cpp uses: all dedicated ones, or
 * else the integrated ones. For GPUs that share the memory of the computer, the total is what the
 * system recommends, not the size of installed RAM.
 */
GpuMemory detect_gpu_memory();

/// Layers for a model whose second file, for pictures or sound, goes on the GPU as a whole.
/// All of them without a GPU, where the number means nothing. A budget replaces what the GPU says.
int automatic_gpu_layers(const std::string& path, const std::string& companion_path, std::size_t budget_mb = 0);

/// Number of layers recorded in a GGUF file, or 32 if it cannot be read.
int gguf_layer_count(const std::string& path);

}  // namespace snapllm
