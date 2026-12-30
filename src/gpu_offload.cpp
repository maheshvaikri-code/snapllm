#include "snapllm/gpu_offload.h"

#include "ggml-backend.h"
#include "gguf.h"

namespace snapllm {

GpuMemory detect_gpu_memory() {
    GpuMemory memory;
#if (defined(__APPLE__) && defined(__arm64__)) || defined(SNAPLLM_HAS_VULKAN)
    constexpr std::size_t bytes_per_mb = 1024U * 1024U;
    const auto add = [&](ggml_backend_dev_t device) {
        std::size_t free_bytes = 0;
        std::size_t total_bytes = 0;
        ggml_backend_dev_memory(device, &free_bytes, &total_bytes);
        memory.total_mb += total_bytes / bytes_per_mb;
        // ggml subtracts without a check, so the result wraps when over-allocated
        memory.free_mb += free_bytes > total_bytes ? 0 : free_bytes / bytes_per_mb;
        memory.name += (memory.name.empty() ? "" : " + ") + std::string(ggml_backend_dev_description(device));
    };
    for (std::size_t i = 0; i < ggml_backend_dev_count(); ++i) {
        const auto device = ggml_backend_dev_get(i);
        if (ggml_backend_dev_type(device) == GGML_BACKEND_DEVICE_TYPE_GPU) add(device);
    }
    if (memory.name.empty()) {
        if (const auto device = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_IGPU)) add(device);
    }
#endif
    return memory;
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

}  // namespace snapllm
