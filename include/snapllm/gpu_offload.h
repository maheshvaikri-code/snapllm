/**
 * @file gpu_offload.h
 * @brief Chooses how much of a model to place on the GPU
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

struct llama_model;

namespace snapllm {

/// Passed to llama.cpp to put every layer, and the output layer, on the GPU.
constexpr int kAllGpuLayers = 999;

/// Assumed for a GPU that does not report its memory.
constexpr std::size_t kUnknownGpuMb = 7000;

/// Free memory of one GPU without a fifth, 4 GB at most, for conversation caches and compute buffers.
inline std::size_t usable_gpu_mb(std::size_t free_mb) {
    return free_mb - std::min<std::size_t>(free_mb / 5, 4096);
}

/// Free memory at which a model fits as a whole, so the opposite of usable_gpu_mb().
inline std::size_t room_for_model_mb(std::size_t model_mb) {
    return model_mb + std::min<std::size_t>((model_mb + 3) / 4, 4096);
}

/// Layers of a model that fit in this memory. A model that does not fit is split in proportion to its size.
inline int layers_that_fit(std::size_t model_mb, std::size_t usable_mb, int layer_count) {
    if (model_mb <= usable_mb) {
        return kAllGpuLayers;
    }
    const double share = static_cast<double>(usable_mb) / static_cast<double>(model_mb);
    return static_cast<int>(share * (std::max)(layer_count, 0));
}

/// What so many layers of a model take. The output counts as one more layer, as in llama.cpp.
inline std::size_t layers_mb(std::size_t model_mb, int layers, int layer_count) {
    const std::size_t all = static_cast<std::size_t>((std::max)(layer_count, 0)) + 1;
    const std::size_t used = (std::min)(static_cast<std::size_t>((std::max)(layers, 0)), all);
    return (model_mb * used + all - 1) / all;
}

/// Where a loaded model is. The output counts as one more layer.
struct ModelPlacement {
    int gpu_layers = 0;
    int layers = 0;
    bool in_memory = true;  // False after it made room for another one, until its next use
    bool companion_on_gpu = false;  // The second file, for pictures or sound

    bool uses_gpu() const { return gpu_layers > 0 || companion_on_gpu; }
};

struct GpuDevice {
    std::string name;
    std::optional<std::size_t> free_mb;   // Empty if it did not tell
    std::optional<std::size_t> total_mb;
};

struct GpuMemory {
    std::size_t free_mb = 0;
    std::size_t usable_mb = 0;       // Free, without what each GPU keeps for conversations
    std::size_t total_mb = 0;        // 0 without a GPU
    std::size_t first_total_mb = 0;  // Of the first GPU, which image models use alone
    bool shared = false;             // It uses the memory of the computer, as in a Mac
    bool reported = true;            // False if a GPU did not tell, so its numbers are assumed
    std::string name;
    std::vector<GpuDevice> devices;
};

/**
 * GPU memory as reported by CUDA, Metal, Vulkan or ROCm, of the GPUs that llama.cpp uses: all dedicated ones, or
 * else the integrated ones. For GPUs that share the memory of the computer, the total is what the
 * system recommends, not the size of installed RAM.
 */
GpuMemory detect_gpu_memory();

/// The same with at most what is left of a budget. The budget counts alone if a GPU did not tell its memory.
GpuMemory gpu_memory_within(std::optional<std::size_t> budget_left_mb);

/// The same, asked at most every two seconds, for pages and programs that look often. With CUDA and ROCm, only the
/// names before the first model is loaded: asking for more would take memory of the GPU and keep it awake.
GpuMemory recent_gpu_memory();

/// The kind of GPU that this build is for, such as CUDA, or nothing if it only uses the CPU.
std::string gpu_support();

/// Where the layers of a model went that was loaded with this number for the GPU.
ModelPlacement placement_of(const llama_model* model, int gpu_layers);

/// Layers for a model whose second file, for pictures or sound, goes on the GPU as a whole.
/// All of them without a GPU, where the number means nothing.
int automatic_gpu_layers(const std::string& path, const std::string& companion_path,
                         std::optional<std::size_t> budget_left_mb = std::nullopt);

/// Number of layers recorded in a GGUF file, or 32 if it cannot be read.
int gguf_layer_count(const std::string& path);

}  // namespace snapllm
