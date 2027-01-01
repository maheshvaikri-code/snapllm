#include "snapllm/gpu_offload.h"

#include "ggml-backend.h"
#include "gguf.h"
#include "llama.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <vector>

namespace snapllm {

namespace {
std::atomic<bool> models_were_loaded{false};

GpuMemory ask_gpus(bool only_names) {

    GpuMemory memory;
    constexpr std::size_t bytes_per_mb = 1024U * 1024U;
    const auto add = [&](ggml_backend_dev_t device) {
        const std::string name = ggml_backend_dev_description(device);
        memory.devices.push_back({name, std::nullopt, std::nullopt});
        if (only_names) return;
        std::size_t free_bytes = 0;
        std::size_t total_bytes = 0;
        ggml_backend_dev_memory(device, &free_bytes, &total_bytes);
        const bool told = total_bytes > 0;
        if (!told) {  // The driver did not tell
            free_bytes = total_bytes = kUnknownGpuMb * bytes_per_mb;
            memory.reported = false;
        }
        // ggml subtracts without a check, so the result wraps when over-allocated. With unified memory
        // CUDA reports what the computer has free, which can be more than the GPU has.
        free_bytes = free_bytes > SIZE_MAX / 2 ? 0 : std::min(free_bytes, total_bytes);
        memory.total_mb += total_bytes / bytes_per_mb;
        if (memory.first_total_mb == 0) memory.first_total_mb = memory.total_mb;
        if (told) {
            memory.devices.back().total_mb = total_bytes / bytes_per_mb;
            // Some drivers for Vulkan do not know what is in use. ggml then says that all is free
            if (free_bytes < total_bytes || gpu_support() != "Vulkan") memory.devices.back().free_mb = free_bytes / bytes_per_mb;
        }
        memory.free_mb += free_bytes / bytes_per_mb;
        memory.usable_mb += usable_gpu_mb(free_bytes / bytes_per_mb);
        memory.name += (memory.name.empty() ? "" : " + ") + name;
    };
    const auto id_of = [](ggml_backend_dev_t device) {
        ggml_backend_dev_props props{};
        ggml_backend_dev_get_props(device, &props);
        return props.device_id;
    };
    // The same choice as llama_model_load in llama.cpp
    std::vector<ggml_backend_dev_t> dedicated;
    std::vector<ggml_backend_dev_t> integrated;
    for (std::size_t i = 0; i < ggml_backend_dev_count(); ++i) {
        const auto device = ggml_backend_dev_get(i);
        const auto type = ggml_backend_dev_type(device);
        if (type == GGML_BACKEND_DEVICE_TYPE_GPU) {
            // Two drivers can show the same card, but not with CUDA or ROCm. Those also ask for the memory here
            const char* id = only_names ? nullptr : id_of(device);
            const bool known = id && std::any_of(dedicated.begin(), dedicated.end(), [&](ggml_backend_dev_t other) {
                const char* other_id = id_of(other);
                return other_id && std::strcmp(id, other_id) == 0;
            });
            if (!known) dedicated.push_back(device);
        } else if (type == GGML_BACKEND_DEVICE_TYPE_IGPU &&
                   (integrated.empty() ||
                    ggml_backend_dev_backend_reg(device) == ggml_backend_dev_backend_reg(integrated.back()))) {
            integrated.push_back(device);
        }
    }
    memory.shared = dedicated.empty() ? !integrated.empty() : gpu_support() == "Metal";
    for (const auto device : dedicated.empty() ? integrated : dedicated) add(device);
    return memory;
}

}  // namespace

GpuMemory detect_gpu_memory() {
    models_were_loaded = true;  // Only loading asks here
    return ask_gpus(false);
}

GpuMemory recent_gpu_memory() {
    static std::mutex mutex;
    static GpuMemory memory;
    static std::chrono::steady_clock::time_point asked;
    std::lock_guard<std::mutex> lock(mutex);
    const auto now = std::chrono::steady_clock::now();
    if (asked == std::chrono::steady_clock::time_point{} || now - asked > std::chrono::seconds(2)) {
        const std::string support = gpu_support();
        memory = ask_gpus((support == "CUDA" || support == "ROCm") && !models_were_loaded);
        asked = now;
    }
    return memory;
}

std::string gpu_support() {
    // Not from the list of ggml: Vulkan is missing there if there is no driver
#if defined(SNAPLLM_HAS_ROCM)
    return "ROCm";
#elif defined(SNAPLLM_HAS_CUDA)
    return "CUDA";
#elif defined(SNAPLLM_HAS_VULKAN)
    return "Vulkan";
#elif defined(SNAPLLM_HAS_METAL)
    return "Metal";
#else
    return "";
#endif
}

ModelPlacement placement_of(const llama_model* model, int gpu_layers) {
    models_were_loaded = true;
    // Counted like llama.cpp does for the GPU: with those that guess further tokens, and one for the output
    const int layers = llama_model_n_layer(model) + llama_model_n_layer_nextn(model) + 1;
    if (!llama_supports_gpu_offload()) return {0, layers};
    return {gpu_layers < 0 ? layers : std::min(gpu_layers, layers), layers};
}

GpuMemory gpu_memory_within(std::optional<std::size_t> budget_left_mb) {
    GpuMemory gpu = detect_gpu_memory();
    if (gpu.total_mb == 0 || !budget_left_mb) return gpu;
    if (!gpu.reported || *budget_left_mb < gpu.free_mb) {
        gpu.free_mb = *budget_left_mb;
        gpu.usable_mb = gpu.reported ? std::min(gpu.usable_mb, usable_gpu_mb(gpu.free_mb)) : usable_gpu_mb(gpu.free_mb);
        gpu.name += ", within the budget";
    }
    return gpu;
}

int gguf_layer_count(const std::string& path) {
    constexpr int fallback = 32;
    gguf_init_params params = {/*.no_alloc =*/true, /*.ctx =*/nullptr};
    gguf_context* gguf = gguf_init_from_file(path.c_str(), params);
    if (!gguf) {
        return fallback;
    }
    int layers = fallback;
    const auto arch = gguf_find_key(gguf, "general.architecture");
    if (arch >= 0 && gguf_get_kv_type(gguf, arch) == GGUF_TYPE_STRING) {
        const std::string key = std::string(gguf_get_val_str(gguf, arch)) + ".block_count";
        const auto count = gguf_find_key(gguf, key.c_str());
        if (count >= 0 && gguf_get_kv_type(gguf, count) == GGUF_TYPE_UINT32) {
            layers = static_cast<int>(gguf_get_val_u32(gguf, count));
        }
    }
    gguf_free(gguf);
    return layers;
}

int automatic_gpu_layers(const std::string& path, const std::string& companion_path,
                         std::optional<std::size_t> budget_left_mb) {
    const GpuMemory gpu = gpu_memory_within(budget_left_mb);
    if (gpu.total_mb == 0) return kAllGpuLayers;
    const auto size_mb = [](const std::string& file) -> std::size_t {
        std::error_code error;
        const auto bytes = std::filesystem::file_size(std::filesystem::u8path(file), error);
        return error ? 0 : static_cast<std::size_t>(bytes / (1024U * 1024U));
    };
    const std::size_t companion_mb = size_mb(companion_path);
    const std::size_t usable_mb = gpu.usable_mb > companion_mb ? gpu.usable_mb - companion_mb : 0;
    return layers_that_fit(size_mb(path), usable_mb, gguf_layer_count(path));
}

}  // namespace snapllm
