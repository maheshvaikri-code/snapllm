/**
 * @file vpid_bridge.cpp
 * @brief vPID-llama.cpp Bridge Implementation
 */

#include "snapllm/vpid_bridge.h"
#include "snapllm/log_line.h"
#include "snapllm/chat_sampling.h"
#include "snapllm/cpu_threads.h"
#include "snapllm/gpu_offload.h"
#include <iostream>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <cstring>
#include <atomic>
#include <array>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
extern "C" {
#include "sha256.h"
}

#ifdef _OPENMP
#include <omp.h>
#endif

// Include llama.cpp headers
extern "C" {
#include "ggml.h"
#include "ggml-common.h"  // For block types (block_mxfp4, etc.)
#include "ggml-quants.h"
}
#include "llama.h"

// Include private headers for tensor access (proof-of-concept only)
// In production, you'd use the public API or implement a custom backend
#include "llama-model.h"

namespace snapllm {

namespace {

std::optional<std::string> calculate_file_sha256(
    const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return std::nullopt;

    sha256_t state{};
    sha256_init(&state);
    std::vector<unsigned char> buffer(1024U * 1024U);
    while (input) {
        input.read(
            reinterpret_cast<char*>(buffer.data()),
            static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count > 0) {
            sha256_update(
                &state, buffer.data(), static_cast<std::size_t>(count));
        }
    }
    if (!input.eof()) return std::nullopt;

    unsigned char digest[SHA256_DIGEST_SIZE]{};
    sha256_final(&state, digest);
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (const auto byte : digest) {
        output << std::setw(2) << static_cast<unsigned int>(byte);
    }
    return output.str();
}

} // anonymous namespace

// Get default workspace path based on OS
static std::string get_default_workspace() {
#ifdef _WIN32
    const char* userprofile = std::getenv("USERPROFILE");
    if (userprofile) {
        return std::string(userprofile) + "\\SnapLLM_Workspace";
    }
    return "C:\\SnapLLM_Workspace";
#else
    const char* home = std::getenv("HOME");
    if (home) {
        return std::string(home) + "/SnapLLM_Workspace";
    }
    return "/tmp/SnapLLM_Workspace";
#endif
}

// Static member definitions
bool VPIDBridge::backend_initialized_ = false;
std::mutex VPIDBridge::backend_mutex_;

class VPIDBridge::InferenceSlotGuard {
public:
    explicit InferenceSlotGuard(VPIDBridge& bridge) : bridge_(bridge) {
        bridge_.acquire_inference_slot();
    }
    ~InferenceSlotGuard() noexcept {
        bridge_.release_inference_slot();
    }
    InferenceSlotGuard(const InferenceSlotGuard&) = delete;
    InferenceSlotGuard& operator=(const InferenceSlotGuard&) = delete;

private:
    VPIDBridge& bridge_;
};

VPIDBridge::VPIDBridge(const std::string& workspace_root)
    : workspace_root_(workspace_root.empty() ? get_default_workspace() : workspace_root),
      hot_cache_(std::make_unique<VPIDHotCache>(2ULL * 1024 * 1024 * 1024)),  // 2GB HOT cache (shared across ALL models)
      validator_(ValidationConfig()),  // Initialize with validation disabled by default
      workspace_metadata_(std::make_unique<WorkspaceMetadata>(workspace_root.empty() ? get_default_workspace() : workspace_root))
{
    LogLine() << "VPIDBridge: Initialized with 3-tier caching (HOT/WARM/COLD)" << std::endl;
    LogLine() << "VPIDBridge: Workspace root: " << workspace_root_ << std::endl;
    LogLine() << "VPIDBridge: HOT cache size: 2GB (shared across all models)" << std::endl;
    LogLine() << "VPIDBridge: Per-model workspaces: <model_name>/<quant_type>/workspace.bin" << std::endl;

    // Initialize workspace metadata
    if (!workspace_metadata_->initialize()) {
        LogLine(std::cerr) << "Warning: Failed to initialize workspace metadata" << std::endl;
    }
}

VPIDBridge::~VPIDBridge() {
    // Clean up all loaded models
    std::unique_lock<std::shared_mutex> lifecycle_lock(lifecycle_mutex_);
    release_chat_sessions();
    context_lifetimes_.wait_for_all();
    std::lock_guard<std::mutex> lock(models_mutex_);

    if (!loaded_models_.empty()) {
        LogLine() << "Cleaning up " << loaded_models_.size() << " loaded models..." << std::endl;

        for (auto& pair : loaded_models_) {
            LogLine() << "  Freeing model: " << pair.first << std::endl;
            llama_model_free(pair.second);
        }

        loaded_models_.clear();
    }
    model_access_times_.clear();
    model_vram_usage_.clear();
    placements_.clear();
    model_caches_.clear();
    ram_cache_.clear();
    total_vram_used_ = 0;

    // NOTE: Don't call llama_backend_free() here - it's a shared resource
    // Let it be cleaned up at program exit naturally
}

std::string VPIDBridge::evict_lru_model() {
    // Must be called with models_mutex_ held
    if (loaded_models_.empty()) {
        return "";  // Nothing to evict
    }

    // Find the least recently used model
    std::string lru_model;
    auto oldest_time = std::chrono::steady_clock::time_point::max();

    for (const auto& [name, access_time] : model_access_times_) {
        if (access_time < oldest_time) {
            oldest_time = access_time;
            lru_model = name;
        }
    }

    if (lru_model.empty()) {
        LogLine(std::cerr) << "[GPU Memory] Warning: Could not find LRU model to evict" << std::endl;
        return "";
    }

    // Get VRAM freed by this eviction
    size_t freed_mb = 0;
    auto vram_it = model_vram_usage_.find(lru_model);
    if (vram_it != model_vram_usage_.end()) {
        freed_mb = vram_it->second;
        total_vram_used_ =
            model_lifecycle::subtract_saturating(total_vram_used_, freed_mb);
        model_vram_usage_.erase(vram_it);
    }

    // Evict the LRU model
    LogLine() << "[GPU Memory] Evicting model '" << lru_model << "' from GPU (LRU, frees " << freed_mb << " MB)" << std::endl;

    auto it = loaded_models_.find(lru_model);
    if (it != loaded_models_.end()) {
        release_chat_sessions();
        context_lifetimes_.wait_for_zero(lru_model);
        llama_model_free(it->second);
        loaded_models_.erase(it);
        placements_[lru_model].in_memory = false;
        model_access_times_.erase(lru_model);
        hot_cache_->evict_model(lru_model);
        LogLine() << "[GPU Memory] Model '" << lru_model << "' evicted. Estimated VRAM: "
                  << total_vram_used_ << "/" << configured_vram_budget_mb_ << " MB" << std::endl;
    }

    return lru_model;
}

bool VPIDBridge::ensure_vram_space(size_t needed_mb) {
    if (!model_lifecycle::budget_requires_eviction(
            total_vram_used_, needed_mb, configured_vram_budget_mb_)) {
        return true;
    }

    const size_t available_mb =
        model_lifecycle::subtract_saturating(configured_vram_budget_mb_, total_vram_used_);
    LogLine() << "[GPU Memory] Need " << needed_mb << " MB, have " << available_mb
              << " MB of configured capacity free, evicting..." << std::endl;

    // Evict models until we have enough space
    while (model_lifecycle::budget_requires_eviction(
               total_vram_used_, needed_mb, configured_vram_budget_mb_) &&
           !loaded_models_.empty()) {
        std::string evicted = evict_lru_model();
        if (evicted.empty()) {
            break;  // No more models to evict
        }
    }

    return !model_lifecycle::budget_requires_eviction(
        total_vram_used_, needed_mb, configured_vram_budget_mb_);
}

bool VPIDBridge::load_and_dequantize_model(
    const std::string& model_name,
    const std::string& gguf_path,
    bool force_reload,
    const GPUConfig& gpu_config)
{
    if (reload_failure_for_test_.load(std::memory_order_relaxed)) {
        LogLine(std::cerr) << "[GPU Recovery] Injected reload failure (test hook)" << std::endl;
        return false;
    }
    std::unique_lock<std::shared_mutex> lifecycle_lock(lifecycle_mutex_);
    release_chat_sessions();
    context_lifetimes_.wait_for_zero(model_name);
    if (gpu_config.vram_budget_mb > 0) {
        std::lock_guard<std::mutex> lock(models_mutex_);
        configured_vram_budget_mb_ = gpu_config.vram_budget_mb;
    }

    LogLine() << "Loading model: " << model_name << std::endl;
    LogLine() << "  From: " << gguf_path << std::endl;

    // Extract model name and quantization type from GGUF path
    std::string extracted_model_name = WorkspaceMetadata::extract_model_name(gguf_path);
    std::string quant_type = WorkspaceMetadata::extract_quant_type(gguf_path);
    const auto gguf_hash = calculate_file_sha256(gguf_path);
    if (!gguf_hash) {
        LogLine(std::cerr) << "Failed to calculate model SHA-256" << std::endl;
        return false;
    }

    // Get or create per-model cache
    // Cache is keyed by user-provided model_name, workspace path uses extracted names
    auto cache = get_or_create_cache(model_name, extracted_model_name, quant_type);
    if (!cache) {
        LogLine(std::cerr) << "Failed to create workspace for model" << std::endl;
        return false;
    }

    // Check if already loaded AND in GPU memory
    if (!force_reload && cache->is_model_loaded(model_name)) {
        // Also verify model is actually in GPU (not just metadata cached)
        {
            std::lock_guard<std::mutex> lock(models_mutex_);
            if (loaded_models_.find(model_name) != loaded_models_.end()) {
                LogLine() << "Model '" << model_name << "' already loaded in GPU" << std::endl;
                return true;
            }
        }
        // Model metadata exists but was evicted from GPU - continue to reload
        LogLine() << "  Model '" << model_name << "' was evicted from GPU, reloading..." << std::endl;
    }

    LogLine() << "  Detected model name: " << extracted_model_name << std::endl;
    LogLine() << "  Detected quant type: " << quant_type << std::endl;

    // Initialize llama.cpp backend (only once)
    {
        std::lock_guard<std::mutex> lock(backend_mutex_);
        if (!backend_initialized_) {
            llama_backend_init();
            backend_initialized_ = true;
            LogLine() << "  [Backend] llama.cpp backend initialized" << std::endl;
        }
    }

    const auto checked_size = model_lifecycle::checked_model_size_mb(gguf_path);
    if (!checked_size) {
        LogLine(std::cerr) << "  [GPU Memory] Failed to determine model file size" << std::endl;
        return false;
    }
    const size_t model_size_mb = *checked_size;
    const int layer_count = gguf_layer_count(gguf_path);
    const bool automatic = gpu_config.n_gpu_layers < 0;
    const bool has_gpu = detect_gpu_memory().total_mb > 0;

    // Within a budget, models that were not used for a while make room
    if (has_gpu && gpu_config.n_gpu_layers != 0) {
        std::lock_guard<std::mutex> lock(models_mutex_);
        const size_t budget_mb = configured_vram_budget_mb_;
        if (budget_mb > 0 && loaded_models_.find(model_name) == loaded_models_.end()) {
            // A model that is too large for the budget is divided, unless its layers were set
            const size_t needed_mb = automatic ? std::min(room_for_model_mb(model_size_mb), budget_mb)
                                               : layers_mb(model_size_mb, gpu_config.n_gpu_layers, layer_count);
            if (needed_mb > budget_mb || !ensure_vram_space(needed_mb)) {
                LogLine(std::cerr) << "  [GPU Memory] " << gpu_config.n_gpu_layers << " layers need " << needed_mb
                                   << " MB, more than the budget of " << budget_mb << " MB" << std::endl;
                return false;
            }
        }
    }

    // Load model using llama.cpp
    llama_model_params model_params = llama_model_default_params();
    model_params.load_mode = LLAMA_LOAD_MODE_MMAP;  // OS page cache speeds up reloads of evicted models

    // How many layers go on the GPU: as set by the user, or as many as fit
    int n_gpu_layers = gpu_config.n_gpu_layers;
    if (!automatic) {
        LogLine() << "  [GPU] Manual config: " << n_gpu_layers << " layers on GPU" << std::endl;
        if (n_gpu_layers == 0) {
            LogLine() << "  [GPU] CPU-only mode requested" << std::endl;
        }
    } else if (!has_gpu) {
        n_gpu_layers = kAllGpuLayers;  // Means nothing without a GPU
        LogLine() << "  [GPU] No GPU found, using the CPU" << std::endl;
    } else {
        const GpuMemory gpu = gpu_memory_within(vram_budget_left_mb(0, model_name));
        n_gpu_layers = layers_that_fit(model_size_mb, gpu.usable_mb, layer_count);
        LogLine() << "  [GPU] " << gpu.name << ": model " << model_size_mb << " MB, "
                  << gpu.free_mb << " of " << gpu.total_mb << " MB free, "
                  << (n_gpu_layers == kAllGpuLayers ? std::string("all") : std::to_string(n_gpu_layers))
                  << " layers on GPU" << std::endl;
    }
    const size_t model_size_for_vram = has_gpu ? layers_mb(model_size_mb, n_gpu_layers, layer_count) : 0;

    model_params.n_gpu_layers = n_gpu_layers;

    llama_model* model = llama_model_load_from_file(gguf_path.c_str(), model_params);
    if (!model) {
        LogLine(std::cerr) << "Failed to load model with llama.cpp" << std::endl;
        return false;
    }

    LogLine() << "  ✅ Model loaded successfully!" << std::endl;

    // Register model in DequantCache so inference can find it
    size_t num_tensors = model->tensors_by_name.size();
    uint64_t total_size = llama_model_size(model);

    LogLine() << "  Registering model in cache (tensors: " << num_tensors << ", size: "
              << (total_size / (1024*1024)) << " MB)" << std::endl;

    if (!cache->register_model(model_name, gguf_path, num_tensors, total_size)) {
        LogLine(std::cerr) << "  Warning: Failed to register model in cache" << std::endl;
    }

    // Store model pointer for inference
    const ModelPurpose purpose = model_purpose(model, gguf_path);
    const bool incomplete_ranker = purpose == ModelPurpose::Ranking && !has_judging_layer(gguf_path);
    {
        std::lock_guard<std::mutex> lock(models_mutex_);

        // Free old model if exists
        auto it = loaded_models_.find(model_name);
        if (it != loaded_models_.end()) {
            LogLine() << "  Freeing old model instance..." << std::endl;
            llama_model_free(it->second);
            auto old_vram_it = model_vram_usage_.find(model_name);
            if (old_vram_it != model_vram_usage_.end()) {
                total_vram_used_ = model_lifecycle::subtract_saturating(
                    total_vram_used_, old_vram_it->second);
            }
        }

        loaded_models_[model_name] = model;
        purposes_[model_name] = purpose;
        incomplete_rankers_.erase(model_name);
        if (incomplete_ranker) incomplete_rankers_.insert(model_name);
        model_file_hashes_[model_name] = *gguf_hash;
        model_access_times_[model_name] = std::chrono::steady_clock::now();
        
        // Track VRAM usage for this model
        model_vram_usage_[model_name] = model_size_for_vram;
        placements_[model_name] = placement_of(model, n_gpu_layers);
        total_vram_used_ += model_size_for_vram;
        LogLine() << "  [VRAM Tracking] Model '" << model_name << "' estimated usage "
                  << model_size_for_vram << " MB. Estimated total: " << total_vram_used_
                  << " MB" << std::endl;
    }

    LogLine() << "  Model ready for inference!" << std::endl;

    return true;
}

std::vector<float> VPIDBridge::dequantize_tensor(
    const void* tensor_data,
    int tensor_type,
    size_t num_elements)
{
    std::vector<float> result(num_elements);

    // Calculate number of blocks
    size_t block_size = 0;
    switch (tensor_type) {
        case GGML_TYPE_Q4_0:
        case GGML_TYPE_Q5_0:
        case GGML_TYPE_Q8_0:
        case GGML_TYPE_MXFP4:  // MXFP4 for MoE models
            block_size = 32;
            break;
        case GGML_TYPE_Q2_K:
        case GGML_TYPE_Q3_K:
        case GGML_TYPE_Q4_K:
        case GGML_TYPE_Q5_K:
        case GGML_TYPE_Q6_K:
            block_size = 256;
            break;
        case GGML_TYPE_F16:
        case GGML_TYPE_BF16:
            // F16/BF16 are not block-based
            block_size = 1;
            break;
        case GGML_TYPE_F32:
            // Already F32, just copy
            std::memcpy(result.data(), tensor_data, num_elements * sizeof(float));
            return result;
        default:
            LogLine(std::cerr) << "Unsupported tensor type: " << tensor_type << std::endl;
            return result;
    }

    size_t num_blocks = (num_elements + block_size - 1) / block_size;

    // Use llama.cpp's optimized dequantization functions
    switch (tensor_type) {
        case GGML_TYPE_Q4_0:
            dequantize_row_q4_0(
                reinterpret_cast<const block_q4_0*>(tensor_data),
                result.data(),
                num_elements
            );
            break;

        case GGML_TYPE_Q5_0:
            dequantize_row_q5_0(
                reinterpret_cast<const block_q5_0*>(tensor_data),
                result.data(),
                num_elements
            );
            break;

        case GGML_TYPE_Q8_0:
            dequantize_row_q8_0(
                reinterpret_cast<const block_q8_0*>(tensor_data),
                result.data(),
                num_elements
            );
            break;

        case GGML_TYPE_Q4_K:
            dequantize_row_q4_K(
                reinterpret_cast<const block_q4_K*>(tensor_data),
                result.data(),
                num_elements
            );
            break;

        case GGML_TYPE_Q5_K:
            dequantize_row_q5_K(
                reinterpret_cast<const block_q5_K*>(tensor_data),
                result.data(),
                num_elements
            );
            break;

        case GGML_TYPE_Q6_K:
            dequantize_row_q6_K(
                reinterpret_cast<const block_q6_K*>(tensor_data),
                result.data(),
                num_elements
            );
            break;

        case GGML_TYPE_Q2_K:
            dequantize_row_q2_K(
                reinterpret_cast<const block_q2_K*>(tensor_data),
                result.data(),
                num_elements
            );
            break;

        case GGML_TYPE_Q3_K:
            dequantize_row_q3_K(
                reinterpret_cast<const block_q3_K*>(tensor_data),
                result.data(),
                num_elements
            );
            break;

        case GGML_TYPE_MXFP4:
            // MXFP4 dequantization for MoE models (gpt-oss, etc.)
            dequantize_row_mxfp4(
                reinterpret_cast<const block_mxfp4*>(tensor_data),
                result.data(),
                num_elements
            );
            break;

        case GGML_TYPE_F16: {
            // Dequantize F16 to F32
            const ggml_fp16_t* src = reinterpret_cast<const ggml_fp16_t*>(tensor_data);
            for (size_t i = 0; i < num_elements; i++) {
                result[i] = ggml_fp16_to_fp32(src[i]);
            }
            break;
        }

        case GGML_TYPE_BF16: {
            // Dequantize BF16 to F32
            const ggml_bf16_t* src = reinterpret_cast<const ggml_bf16_t*>(tensor_data);
            for (size_t i = 0; i < num_elements; i++) {
                result[i] = ggml_bf16_to_fp32(src[i]);
            }
            break;
        }

        default:
            break;
    }

    return result;
}

llama_context* VPIDBridge::create_inference_context(
    const std::string& model_name,
    int n_ctx,
    int n_batch,
    std::optional<CachePrecision> precision,
    int max_conversations,
    uint32_t taken_back)
{
    std::lock_guard<std::mutex> lock(models_mutex_);

    // Check if model is loaded
    auto it = loaded_models_.find(model_name);
    if (it == loaded_models_.end()) {
        LogLine(std::cerr) << "Model not loaded: " << model_name << std::endl;
        LogLine(std::cerr) << "  Call load_and_dequantize_model() first" << std::endl;
        return nullptr;
    }

    // Update access time for LRU tracking
    model_access_times_[model_name] = std::chrono::steady_clock::now();

    llama_model* model = it->second;

    // Silent context creation for performance

    // Configure context parameters - optimized for performance
    llama_context_params ctx_params = llama_context_default_params();
    ctx_params.n_ctx = n_ctx;
    ctx_params.n_batch = n_batch;
    ctx_params.n_ubatch = n_batch;  // Unified batch size for parallel decoding
    ctx_params.n_threads = inference_threads(8);
    ctx_params.n_threads_batch = inference_threads(8);
    ctx_params.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_AUTO;  // Auto Flash Attention
    ctx_params.no_perf = false;    // Enable performance logging
    ctx_params.n_seq_max = static_cast<uint32_t>(max_conversations);
    ctx_params.kv_unified = max_conversations > 1;  // They share all of the memory
    ctx_params.n_rs_seq = taken_back;

    // Create context from the vPID-backed model
    llama_context* ctx = init_context_with_precision(
        model, ctx_params, precision.value_or(cache_precision()));
    if (!ctx) {
        LogLine(std::cerr) << "  Failed to create inference context!" << std::endl;
        return nullptr;
    }

    

    return ctx;
}

const float* VPIDBridge::get_tensor_data(
    const std::string& model_name,
    const std::string& tensor_name)
{
    // Look up per-model cache
    std::lock_guard<std::mutex> lock(models_mutex_);
    auto it = model_caches_.find(model_name);
    if (it == model_caches_.end()) {
        return nullptr;
    }
    return it->second->get_tensor(model_name, tensor_name);
}

const TensorInfo* VPIDBridge::get_tensor_info(
    const std::string& model_name,
    const std::string& tensor_name)
{
    // Look up per-model cache
    std::lock_guard<std::mutex> lock(models_mutex_);
    auto it = model_caches_.find(model_name);
    if (it == model_caches_.end()) {
        return nullptr;
    }
    return it->second->get_tensor_info(model_name, tensor_name);
}

void VPIDBridge::unload_model(const std::string& model_name) {
    std::unique_lock<std::shared_mutex> lifecycle_lock(lifecycle_mutex_);
    release_chat_sessions();
    context_lifetimes_.wait_for_zero(model_name);
    std::lock_guard<std::mutex> lock(models_mutex_);

    auto model_it = loaded_models_.find(model_name);
    if (model_it != loaded_models_.end()) {
        llama_model_free(model_it->second);
        loaded_models_.erase(model_it);
        model_file_hashes_.erase(model_name);
    }

    auto cache_it = model_caches_.find(model_name);
    if (cache_it != model_caches_.end()) {
        cache_it->second->unload_model(model_name);
        model_caches_.erase(cache_it);
    }

    auto vram_it = model_vram_usage_.find(model_name);
    if (vram_it != model_vram_usage_.end()) {
        total_vram_used_ =
            model_lifecycle::subtract_saturating(total_vram_used_, vram_it->second);
        model_vram_usage_.erase(vram_it);
    }

    model_access_times_.erase(model_name);
    placements_.erase(model_name);
    ram_cache_.erase(model_name);
    hot_cache_->evict_model(model_name);
}

bool VPIDBridge::is_model_loaded(const std::string& model_name) const {
    // Check if actual llama_model* is in GPU (not just metadata cache)
    std::lock_guard<std::mutex> lock(models_mutex_);
    return loaded_models_.find(model_name) != loaded_models_.end();
}

std::string VPIDBridge::generate_text(
    const std::string& model_name,
    const std::string& prompt,
    int max_tokens,
    size_t* actual_tokens,
    float temperature,
    float top_p,
    int top_k,
    float repeat_penalty,
    size_t* prompt_tokens,
    const std::function<bool()>& wanted)
{
    // Acquire inference slot (blocks if max concurrent reached)
    InferenceSlotGuard inference_slot(*this);

    LogLine() << "\n=== Phase 4: Token Generation with vPID Tensors ===" << std::endl;
    LogLine() << "Model: " << model_name << std::endl;
    LogLine() << "Prompt bytes: " << prompt.size() << std::endl;
    LogLine() << "Max tokens: " << max_tokens << std::endl;

    // Create inference context
    llama_context* ctx = create_inference_context(model_name, 4096, 512);
    if (!ctx) {
        LogLine(std::cerr) << "Failed to create inference context for generation" << std::endl;
        return "";
    }

    // Get the model and vocab
    llama_model* model = nullptr;
    {
        std::lock_guard<std::mutex> lock(models_mutex_);
        auto it = loaded_models_.find(model_name);
        if (it != loaded_models_.end()) {
            model = it->second;
        }
    }

    if (!model) {
        llama_free(ctx);
        return "";
    }

    const llama_vocab* vocab = llama_model_get_vocab(model);

    // Apply chat template if available (like LMStudio does)
    std::string formatted_prompt = prompt;
    const char* chat_template = llama_model_chat_template(model, nullptr);
    if (chat_template) {
        const std::string content = protect_markup(vocab, prompt);
        // Create chat messages with system prompt for language control
        llama_chat_message messages[] = {
            { "system", "You are a helpful AI assistant. Always respond in English." },
            { "user", content.c_str() }
        };

        // Get required buffer size
        std::vector<char> buf(content.size() * 4 + 512);  // Larger buffer for system prompt
        int32_t result = llama_chat_apply_template(
            chat_template,
            messages,
            2,      // n_msg (system + user)
            true,   // add_ass (add assistant prefix)
            buf.data(),
            buf.size()
        );

        if (result > 0 && result < (int32_t)buf.size()) {
            formatted_prompt = std::string(buf.data(), result);
            LogLine() << "[Chat Template] Applied model template with system prompt" << std::endl;
        }
    }

    LogLine() << "\n[Generation] Tokenizing prompt..." << std::endl;

    std::vector<llama_token> tokens = tokenize_chat(vocab, formatted_prompt);
    if (prompt_tokens) *prompt_tokens = tokens.size();
    if (tokens.empty()) {
        LogLine(std::cerr) << "Tokenization failed!" << std::endl;
        llama_free(ctx);
        return "";
    }

    // Process prompt tokens in batches to avoid exceeding n_batch limit
    const int BATCH_SIZE = 512;
    int n_tokens_total = static_cast<int>(tokens.size());
    int n_processed = 0;
    int decode_result = 0;

    while (n_processed < n_tokens_total) {
        if (wanted && !wanted()) {
            if (prompt_tokens) *prompt_tokens = static_cast<size_t>(n_processed);
            llama_free(ctx);
            return "";
        }
        int n_batch = std::min(BATCH_SIZE, n_tokens_total - n_processed);

        llama_batch batch = llama_batch_init(n_batch, 0, 1);
        for (int i = 0; i < n_batch; i++) {
            int idx = n_processed + i;
            batch.token[i] = tokens[idx];
            batch.pos[i] = idx;
            batch.n_seq_id[i] = 1;
            batch.seq_id[i][0] = 0;
            // Only compute logits for the very last token
            batch.logits[i] = (idx == n_tokens_total - 1) ? 1 : 0;
        }
        batch.n_tokens = n_batch;

        decode_result = llama_decode(ctx, batch);
        llama_batch_free(batch);

        if (decode_result != 0) {
            break;
        }
        n_processed += n_batch;
    }

    
    


    if (decode_result != 0) {


        LogLine(std::cerr) << "❌ [ERROR] llama_decode() failed with code: " << decode_result << std::endl;


        LogLine(std::cerr) << "  Tokens to decode: " << tokens.size() << std::endl;


        std::cerr.flush();


        llama_free(ctx);

        return "";


    }

    
    

    // Create proper sampler chain with penalties and temperature
    // Using sensible defaults: temp=0.7, top_k=40, top_p=0.95, repeat_penalty=1.3
    auto sparams = llama_sampler_chain_default_params();
    sparams.no_perf = false;
    llama_sampler* smpl = llama_sampler_chain_init(sparams);

    // Add penalties (repeat, frequency, presence) to prevent repetition
    llama_sampler_chain_add(smpl, llama_sampler_init_penalties(
        llama_vocab_n_tokens(vocab), max_tokens,      // penalty_last_n
        repeat_penalty,  // penalty_repeat - from API parameter
        0.0f,            // penalty_freq
        0.0f             // penalty_present
    ));

    // Add top-k filtering to limit choices (from API parameter)
    llama_sampler_chain_add(smpl, llama_sampler_init_top_k(top_k));

    // Add top-p (nucleus) sampling for diversity (from API parameter)
    llama_sampler_chain_add(smpl, llama_sampler_init_top_p(top_p, 1));
    
    // Add minP sampling like LMStudio
    llama_sampler_chain_add(smpl, llama_sampler_init_min_p(0.05f, 1));

    // Add temperature scaling for controlled randomness
    llama_sampler_chain_add(smpl, llama_sampler_init_temp(temperature));  // Match LMStudio

    // Final distribution sampling (not greedy!)
    llama_sampler_chain_add(smpl, llama_sampler_init_dist(0));

    // Generate tokens
    std::string result = prompt;
    int n_gen = 0;

    while (n_gen < max_tokens && (!wanted || wanted())) {
        // DIAGNOSTIC: Get logits before sampling
        const int n_vocab = llama_vocab_n_tokens(vocab);
        const float* logits = llama_get_logits_ith(ctx, -1);

        if (false && n_gen < 5 && logits) { // Disabled for performance
            LogLine() << "\n[DIAGNOSTIC] Token " << n_gen << " - Logit analysis:" << std::endl;

            // Find top 5 tokens by logit value
            std::vector<std::pair<float, llama_token>> logit_pairs;
            for (int i = 0; i < n_vocab; i++) {
                logit_pairs.push_back({logits[i], i});
            }
            std::sort(logit_pairs.begin(), logit_pairs.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });

            LogLine() << "  Top 5 tokens by logit:" << std::endl;
            for (int i = 0; i < 5; i++) {
                char token_buf[128];
                int n = llama_token_to_piece(vocab, logit_pairs[i].second, token_buf, sizeof(token_buf), 0, true);
                std::string token_str(token_buf, n > 0 ? n : 0);
                LogLine() << "    " << (i+1) << ". Token " << logit_pairs[i].second
                         << " (\"" << token_str << "\"): logit=" << logit_pairs[i].first << std::endl;
            }

            // Check logit statistics
            float min_logit = logits[0], max_logit = logits[0];
            double sum_logits = 0.0;
            int num_inf = 0, num_nan = 0;
            for (int i = 0; i < n_vocab; i++) {
                if (std::isnan(logits[i])) num_nan++;
                else if (std::isinf(logits[i])) num_inf++;
                else {
                    if (logits[i] < min_logit) min_logit = logits[i];
                    if (logits[i] > max_logit) max_logit = logits[i];
                    sum_logits += logits[i];
                }
            }
            LogLine() << "  Logit stats: range=[" << min_logit << ", " << max_logit << "]"
                     << ", NaNs=" << num_nan << ", Infs=" << num_inf << std::endl;
        }

        // Sample next token
        llama_token new_token = llama_sampler_sample(smpl, ctx, -1);

        // DEBUG: Show sampled token (DISABLED for performance)
        if (false && n_gen < 5) {
            char token_buf[128];
            int n = llama_token_to_piece(vocab, new_token, token_buf, sizeof(token_buf), 0, true);
            std::string token_str(token_buf, n > 0 ? n : 0);
            LogLine() << "\n[DEBUG] Sampled token " << n_gen << ": " << new_token
                     << " (\"" << token_str << "\")" << std::endl;
        }

        // Check for EOS
        if (llama_vocab_is_eog(vocab, new_token)) {
            LogLine() << "\n[Generation] EOS token reached after " << n_gen << " tokens" << std::endl;
            break;
        }

        // Decode token to text
        char buf[128];
        int n_chars = llama_token_to_piece(vocab, new_token, buf, sizeof(buf), 0, true);
        if (n_chars > 0) {
            result.append(buf, n_chars);
            // Streaming output disabled for performance
        }

        // Prepare next batch with single token
        llama_batch gen_batch = llama_batch_get_one(&new_token, 1);
        n_gen++;

        // Evaluate
        if (llama_decode(ctx, gen_batch) != 0) {
            LogLine(std::cerr) << "\nFailed to evaluate token " << n_gen << std::endl;
            break;
        }
    }

    LogLine() << "\n\n[Generation] Complete! Generated " << n_gen << " tokens" << std::endl;

    // Set actual tokens output
    if (actual_tokens) {
        *actual_tokens = static_cast<size_t>(n_gen);
    }

    // Cleanup
    llama_sampler_free(smpl);
    llama_free(ctx);

    return result;
}

// =============================================================================
// Parallel Batch Generation using llama.cpp Multi-Sequence API
// =============================================================================

namespace {

// Internal per-sequence state for parallel batch processing
struct SequenceState {
    int seq_id = -1;
    int prompt_index = -1;

    std::vector<llama_token> tokens;  // Tokenized prompt
    int n_prompt_tokens = 0;

    int n_past = 0;       // Position counter
    int n_decoded = 0;    // Tokens generated
    int max_tokens = 512;
    int32_t i_batch = -1; // Index into current batch for logit sampling
    bool finished = false;

    llama_sampler* smpl = nullptr;
    std::string output;

    ~SequenceState() {
        if (smpl) {
            llama_sampler_free(smpl);
            smpl = nullptr;
        }
    }

    // Non-copyable, movable
    SequenceState() = default;
    SequenceState(const SequenceState&) = delete;
    SequenceState& operator=(const SequenceState&) = delete;
    SequenceState(SequenceState&& o) noexcept
        : seq_id(o.seq_id), prompt_index(o.prompt_index),
          tokens(std::move(o.tokens)), n_prompt_tokens(o.n_prompt_tokens),
          n_past(o.n_past), n_decoded(o.n_decoded), max_tokens(o.max_tokens),
          i_batch(o.i_batch), finished(o.finished), smpl(o.smpl),
          output(std::move(o.output)) {
        o.smpl = nullptr;
    }
    SequenceState& operator=(SequenceState&& o) noexcept {
        if (this != &o) {
            if (smpl) llama_sampler_free(smpl);
            seq_id = o.seq_id; prompt_index = o.prompt_index;
            tokens = std::move(o.tokens); n_prompt_tokens = o.n_prompt_tokens;
            n_past = o.n_past; n_decoded = o.n_decoded; max_tokens = o.max_tokens;
            i_batch = o.i_batch; finished = o.finished;
            smpl = o.smpl; o.smpl = nullptr;
            output = std::move(o.output);
        }
        return *this;
    }
};

static constexpr int MAX_PARALLEL_SEQUENCES = 8;
static constexpr int kMaxBatchContext = 32768;   // Of all sequences together, so that the memory suffices
static constexpr int kRoomForReplies = 256;

} // anonymous namespace

std::vector<BatchResult> VPIDBridge::generate_batch_parallel(
    const std::string& model_name,
    const std::vector<BatchPromptItem>& items,
    float default_temp,
    float default_top_p,
    int default_top_k,
    float default_repeat_penalty,
    const std::function<bool()>& wanted)
{
    // Acquire inference slot (blocks if max concurrent reached)
    InferenceSlotGuard inference_slot(*this);

    auto total_start = std::chrono::high_resolution_clock::now();

    const int n_items = static_cast<int>(items.size());
    std::vector<BatchResult> all_results(n_items);

    if (n_items == 0) { return all_results; }

    // Process in chunks of MAX_PARALLEL_SEQUENCES
    bool left = false;   // Nobody waits for the replies any more
    const auto look = [&] { return left = left || (wanted && !wanted()); };
    for (int offset = 0; offset < n_items; offset += MAX_PARALLEL_SEQUENCES) {
        int chunk_size = std::min(MAX_PARALLEL_SEQUENCES, n_items - offset);
        if (look()) {
            for (int i = 0; i < chunk_size; i++) {
                all_results[offset + i].success = false;
                all_results[offset + i].error = "The client has gone";
            }
            continue;
        }

      try {
        // ---- Phase 1: Setup ----
        llama_model* model = nullptr;
        {
            std::lock_guard<std::mutex> lock(models_mutex_);
            auto it = loaded_models_.find(model_name);
            if (it != loaded_models_.end()) {
                model = it->second;
            }
        }

        if (!model) {
            for (int i = 0; i < chunk_size; i++) {
                all_results[offset + i].success = false;
                all_results[offset + i].error = "Model not loaded: " + model_name;
            }
            continue;
        }

        // Update access time
        {
            std::lock_guard<std::mutex> lock(models_mutex_);
            model_access_times_[model_name] = std::chrono::steady_clock::now();
        }

        const llama_vocab* vocab = llama_model_get_vocab(model);
        const char* chat_template = llama_model_chat_template(model, nullptr);

        // ---- Phase 2: Tokenize all prompts ----
        std::vector<SequenceState> seqs(chunk_size);
        int total_prompt_tokens = 0;
        int total_max_gen_tokens = 0;

        for (int i = 0; i < chunk_size; i++) {
            const auto& item = items[offset + i];
            seqs[i].seq_id = i;
            seqs[i].prompt_index = offset + i;
            seqs[i].max_tokens = item.max_tokens;

            // Format prompt with chat template
            std::string formatted_prompt;
            if (!item.messages.empty() && chat_template) {
                // Use provided messages
                std::vector<std::string> contents;
                for (const auto& m : item.messages) contents.push_back(protect_markup(vocab, m.content));
                std::vector<llama_chat_message> msgs;
                for (size_t m = 0; m < contents.size(); ++m) {
                    msgs.push_back({ item.messages[m].role.c_str(), contents[m].c_str() });
                }
                std::vector<char> buf(4096);
                int32_t tmpl_result = llama_chat_apply_template(
                    chat_template, msgs.data(), static_cast<int32_t>(msgs.size()),
                    true, buf.data(), static_cast<int32_t>(buf.size()));
                if (tmpl_result > 0 && tmpl_result < (int32_t)buf.size()) {
                    formatted_prompt = std::string(buf.data(), tmpl_result);
                } else if (tmpl_result > (int32_t)buf.size()) {
                    buf.resize(tmpl_result + 1);
                    tmpl_result = llama_chat_apply_template(
                        chat_template, msgs.data(), static_cast<int32_t>(msgs.size()),
                        true, buf.data(), static_cast<int32_t>(buf.size()));
                    if (tmpl_result > 0) formatted_prompt = std::string(buf.data(), tmpl_result);
                    else formatted_prompt = item.raw_prompt.empty() ? item.messages.back().content : item.raw_prompt;
                } else {
                    formatted_prompt = item.raw_prompt.empty() ? item.messages.back().content : item.raw_prompt;
                }
            } else if (!item.raw_prompt.empty() && chat_template) {
                // Raw prompt with system prompt
                const std::string sys = protect_markup(vocab, item.system_prompt.value_or(
                    "You are a helpful AI assistant. Always respond in English."));
                const std::string content = protect_markup(vocab, item.raw_prompt);
                llama_chat_message msgs[] = {
                    { "system", sys.c_str() },
                    { "user", content.c_str() }
                };
                std::vector<char> buf((content.size() + sys.size()) * 4 + 1024);
                int32_t tmpl_result = llama_chat_apply_template(
                    chat_template, msgs, 2, true, buf.data(), static_cast<int32_t>(buf.size()));
                if (tmpl_result > 0 && tmpl_result < (int32_t)buf.size()) {
                    formatted_prompt = std::string(buf.data(), tmpl_result);
                } else {
                    formatted_prompt = item.raw_prompt;
                }
            } else {
                formatted_prompt = item.raw_prompt;
                if (formatted_prompt.empty() && !item.messages.empty()) {
                    formatted_prompt = item.messages.back().content;
                }
            }

            if (formatted_prompt.empty()) {
                seqs[i].finished = true;
                all_results[offset + i].success = false;
                all_results[offset + i].error = "Empty prompt";
                continue;
            }

            // Tokenize
            seqs[i].tokens = tokenize_chat(vocab, formatted_prompt);
            const int n_tok = static_cast<int>(seqs[i].tokens.size());
            if (n_tok == 0) {
                seqs[i].finished = true;
                all_results[offset + i].success = false;
                all_results[offset + i].error = "Tokenization failed";
                continue;
            }
            if (total_prompt_tokens + n_tok + kRoomForReplies > kMaxBatchContext) {
                seqs[i].finished = true;
                all_results[offset + i].success = false;
                all_results[offset + i].error = n_tok + kRoomForReplies > kMaxBatchContext
                    ? "This prompt is too long: it has " + std::to_string(n_tok) + " tokens"
                    : "The prompts are too long to be read together. Send this one in a request of its own";
                continue;
            }
            seqs[i].n_prompt_tokens = n_tok;

            total_prompt_tokens += n_tok;
            total_max_gen_tokens = std::min(total_max_gen_tokens + item.max_tokens, kMaxBatchContext);
        }

        // Count active sequences
        int n_active = 0;
        for (int i = 0; i < chunk_size; i++) {
            if (!seqs[i].finished) n_active++;
        }
        if (n_active == 0) continue;

        // ---- Phase 3: Create context with multi-sequence support ----
        int n_ctx = total_prompt_tokens + total_max_gen_tokens + 256;  // Extra headroom
        n_ctx = std::max(n_ctx, 2048);
        n_ctx = std::min(n_ctx, kMaxBatchContext);

        llama_context_params ctx_params = llama_context_default_params();
        ctx_params.n_ctx = n_ctx;
        ctx_params.n_batch = 512;
        ctx_params.n_ubatch = 512;
        ctx_params.n_seq_max = chunk_size;
        ctx_params.n_threads = inference_threads(8);
        ctx_params.n_threads_batch = inference_threads(8);
        ctx_params.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_AUTO;
        ctx_params.no_perf = false;

        llama_context* ctx = init_context_with_precision(model, ctx_params, cache_precision());
        if (!ctx) {
            LogLine(std::cerr) << "[Batch] Failed to create multi-sequence context" << std::endl;
            for (int i = 0; i < chunk_size; i++) {
                if (seqs[i].finished) continue;
                all_results[offset + i].success = false;
                all_results[offset + i].error =
                    "Failed to create multi-sequence inference context";
            }
            continue;
        }

        LogLine() << "\n=== Parallel Batch Generation ===" << std::endl;
        LogLine() << "Sequences: " << n_active << ", Context: " << n_ctx
                  << ", Total prompt tokens: " << total_prompt_tokens << std::endl;

        // ---- Phase 4: Create per-sequence samplers ----
        for (int s = 0; s < chunk_size; s++) {
            if (seqs[s].finished) continue;

            const auto& item = items[offset + s];
            float temp = item.temperature.value_or(default_temp);
            float tp = item.top_p.value_or(default_top_p);
            int tk = item.top_k.value_or(default_top_k);
            float rp = item.repeat_penalty.value_or(default_repeat_penalty);

            auto sparams = llama_sampler_chain_default_params();
            sparams.no_perf = false;
            seqs[s].smpl = llama_sampler_chain_init(sparams);

            llama_sampler_chain_add(seqs[s].smpl, llama_sampler_init_penalties(
                llama_vocab_n_tokens(vocab), seqs[s].max_tokens, rp, 0.0f, 0.0f));
            llama_sampler_chain_add(seqs[s].smpl, llama_sampler_init_top_k(tk));
            llama_sampler_chain_add(seqs[s].smpl, llama_sampler_init_top_p(tp, 1));
            llama_sampler_chain_add(seqs[s].smpl, llama_sampler_init_min_p(0.05f, 1));
            llama_sampler_chain_add(seqs[s].smpl, llama_sampler_init_temp(temp));
            llama_sampler_chain_add(seqs[s].smpl, llama_sampler_init_dist(0));
        }

        // ---- Phase 5: Prefill all prompts with i_batch tracking ----
        llama_batch batch = llama_batch_init(512, 0, 1);
        llama_memory_t mem = llama_get_memory(ctx);
        if (!mem) {
            LogLine(std::cerr) << "[Batch] Failed to get memory handle from context" << std::endl;
            llama_batch_free(batch);
            llama_free(ctx);
            for (int i = 0; i < chunk_size; i++) {
                if (!seqs[i].finished) {
                    all_results[offset + i].success = false;
                    all_results[offset + i].error = "Failed to get memory handle";
                }
            }
            continue;
        }
        bool prefill_ok = true;

        for (int s = 0; s < chunk_size && prefill_ok; s++) {
            if (seqs[s].finished) continue;

            for (int t = 0; t < seqs[s].n_prompt_tokens; t++) {
                batch.token[batch.n_tokens] = seqs[s].tokens[t];
                batch.pos[batch.n_tokens] = t;
                batch.n_seq_id[batch.n_tokens] = 1;
                batch.seq_id[batch.n_tokens][0] = seqs[s].seq_id;

                bool is_last = (t == seqs[s].n_prompt_tokens - 1);
                batch.logits[batch.n_tokens] = is_last ? 1 : 0;

                if (is_last) {
                    seqs[s].i_batch = batch.n_tokens;  // Track logit position
                }

                batch.n_tokens++;

                if (batch.n_tokens >= 512) {
                    int ret = look() ? 1 : llama_decode(ctx, batch);
                    if (ret != 0) {
                        prefill_ok = false;
                        break;
                    }
                    // If we flushed and a sequence's last token was in this batch,
                    // we need to sample NOW before the next decode overwrites logits.
                    // Check if any sequence's i_batch was in this batch range.
                    for (int ss = 0; ss < chunk_size; ss++) {
                        if (seqs[ss].finished) continue;
                        if (seqs[ss].i_batch >= 0 && seqs[ss].i_batch < batch.n_tokens) {
                            // Sample first token for this sequence now
                            llama_token new_token = llama_sampler_sample(
                                seqs[ss].smpl, ctx, seqs[ss].i_batch);

                            if (llama_vocab_is_eog(vocab, new_token)) {
                                seqs[ss].finished = true;
                                llama_memory_seq_rm(mem, seqs[ss].seq_id, -1, -1);
                            } else {
                                char buf[128];
                                int n_chars = llama_token_to_piece(vocab, new_token, buf, sizeof(buf), 0, true);
                                if (n_chars > 0) seqs[ss].output.append(buf, n_chars);
                                // Store token for next batch
                                seqs[ss].tokens.clear();
                                seqs[ss].tokens.push_back(new_token);
                                seqs[ss].n_decoded++;
                            }
                            seqs[ss].i_batch = -1;  // Reset
                        }
                    }
                    batch.n_tokens = 0;
                }
            }

            seqs[s].n_past = seqs[s].n_prompt_tokens;
        }

        // Flush remaining
        if (prefill_ok && batch.n_tokens > 0) {
            int ret = llama_decode(ctx, batch);
            if (ret != 0) {
                prefill_ok = false;
            } else {
                // Sample first token for sequences whose last token is in this batch
                for (int ss = 0; ss < chunk_size; ss++) {
                    if (seqs[ss].finished) continue;
                    if (seqs[ss].i_batch >= 0 && seqs[ss].i_batch < batch.n_tokens) {
                        llama_token new_token = llama_sampler_sample(
                            seqs[ss].smpl, ctx, seqs[ss].i_batch);

                        if (llama_vocab_is_eog(vocab, new_token)) {
                            seqs[ss].finished = true;
                            llama_memory_seq_rm(mem, seqs[ss].seq_id, -1, -1);
                        } else {
                            char buf[128];
                            int n_chars = llama_token_to_piece(vocab, new_token, buf, sizeof(buf), 0, true);
                            if (n_chars > 0) seqs[ss].output.append(buf, n_chars);
                            seqs[ss].tokens.clear();
                            seqs[ss].tokens.push_back(new_token);
                            seqs[ss].n_decoded++;
                        }
                        seqs[ss].i_batch = -1;
                    }
                }
            }
            batch.n_tokens = 0;
        }

        if (!prefill_ok) {
            llama_batch_free(batch);
            llama_free(ctx);
            for (int i = 0; i < chunk_size; i++) {
                if (!seqs[i].finished) {
                    all_results[offset + i].success = false;
                    all_results[offset + i].error = left ? "The client has gone" : "Prefill decode failed";
                    all_results[offset + i].prompt_tokens = static_cast<size_t>(seqs[i].n_prompt_tokens);
                }
            }
            continue;
        }

        // Now enter the main generation loop
        // Each active sequence has its first generated token stored in seqs[s].tokens[0]
        while (true) {
            batch.n_tokens = 0;

            for (int s = 0; s < chunk_size; s++) {
                if (seqs[s].finished) continue;
                if (seqs[s].tokens.empty()) continue;
                if (seqs[s].n_decoded >= seqs[s].max_tokens) {
                    seqs[s].finished = true;
                    llama_memory_seq_rm(mem, seqs[s].seq_id, -1, -1);
                    continue;
                }

                seqs[s].i_batch = batch.n_tokens;

                batch.token[batch.n_tokens] = seqs[s].tokens[0];
                batch.pos[batch.n_tokens] = seqs[s].n_past;
                batch.n_seq_id[batch.n_tokens] = 1;
                batch.seq_id[batch.n_tokens][0] = seqs[s].seq_id;
                batch.logits[batch.n_tokens] = 1;
                batch.n_tokens++;

                seqs[s].n_past++;
            }

            if (batch.n_tokens == 0 || look()) break;  // All done

            int ret = llama_decode(ctx, batch);
            if (ret != 0) {
                LogLine(std::cerr) << "[Batch] Generation decode failed (ret=" << ret << ")" << std::endl;
                break;
            }

            // Sample next token for each active sequence
            for (int s = 0; s < chunk_size; s++) {
                if (seqs[s].finished || seqs[s].i_batch < 0) continue;

                llama_token new_token = llama_sampler_sample(
                    seqs[s].smpl, ctx, seqs[s].i_batch);

                if (llama_vocab_is_eog(vocab, new_token) || seqs[s].n_decoded >= seqs[s].max_tokens) {
                    seqs[s].finished = true;
                    llama_memory_seq_rm(mem, seqs[s].seq_id, -1, -1);
                    continue;
                }

                char buf[128];
                int n_chars = llama_token_to_piece(vocab, new_token, buf, sizeof(buf), 0, true);
                if (n_chars > 0) seqs[s].output.append(buf, n_chars);

                seqs[s].tokens.clear();
                seqs[s].tokens.push_back(new_token);
                seqs[s].n_decoded++;
            }
        }

        // ---- Phase 7: Collect results ----
        auto chunk_end = std::chrono::high_resolution_clock::now();
        double chunk_time_ms = std::chrono::duration<double, std::milli>(chunk_end - total_start).count();

        for (int s = 0; s < chunk_size; s++) {
            int idx = offset + s;
            if (all_results[idx].success) {
                all_results[idx].generated_text = seqs[s].output;
                all_results[idx].prompt_tokens = static_cast<size_t>(seqs[s].n_prompt_tokens);
                all_results[idx].tokens_generated = seqs[s].n_decoded;
                all_results[idx].latency_ms = chunk_time_ms;
            }
        }

        LogLine() << "[Batch] Chunk complete: " << n_active << " sequences, "
                  << chunk_time_ms << "ms total" << std::endl;

        // Cleanup
        llama_batch_free(batch);
        llama_free(ctx);

      } catch (const std::exception& e) {
        LogLine(std::cerr) << "[Batch] Exception in chunk processing: " << e.what() << std::endl;
        for (int i = 0; i < chunk_size; i++) {
            if (all_results[offset + i].success && all_results[offset + i].generated_text.empty()) {
                all_results[offset + i].success = false;
                all_results[offset + i].error = std::string("Batch exception: ") + e.what();
            }
        }
      } catch (...) {
        LogLine(std::cerr) << "[Batch] Unknown exception in chunk processing" << std::endl;
        for (int i = 0; i < chunk_size; i++) {
            if (all_results[offset + i].success && all_results[offset + i].generated_text.empty()) {
                all_results[offset + i].success = false;
                all_results[offset + i].error = "Unknown batch processing error";
            }
        }
      }
    }

    auto total_end = std::chrono::high_resolution_clock::now();
    double total_ms = std::chrono::duration<double, std::milli>(total_end - total_start).count();
    LogLine() << "[Batch] All " << n_items << " prompts complete in " << total_ms << "ms" << std::endl;

    return all_results;
}

size_t VPIDBridge::generate_text_streaming(
    const std::string& model_name,
    const std::string& prompt,
    TokenCallback callback,
    int max_tokens,
    float temperature,
    float top_p,
    int top_k,
    float repeat_penalty)
{
    // Acquire inference slot (blocks if max concurrent reached)
    InferenceSlotGuard inference_slot(*this);

    // Create inference context
    llama_context* ctx = create_inference_context(model_name, 4096, 512);
    if (!ctx) {
        LogLine(std::cerr) << "Failed to create inference context for streaming" << std::endl;
        callback("", -1, true);  // Signal error
        return 0;
    }

    // Get the model and vocab
    llama_model* model = nullptr;
    {
        std::lock_guard<std::mutex> lock(models_mutex_);
        auto it = loaded_models_.find(model_name);
        if (it != loaded_models_.end()) {
            model = it->second;
        }
    }

    if (!model) {
        llama_free(ctx);
        callback("", -1, true);
        return 0;
    }

    const llama_vocab* vocab = llama_model_get_vocab(model);

    // Apply chat template if available
    std::string formatted_prompt = prompt;
    const char* chat_template = llama_model_chat_template(model, nullptr);
    if (chat_template) {
        llama_chat_message messages[] = {
            { "system", "You are a helpful AI assistant. Always respond in English." },
            { "user", prompt.c_str() }
        };
        std::vector<char> buf(prompt.size() * 4 + 512);
        int32_t result = llama_chat_apply_template(
            chat_template, messages, 2, true, buf.data(), buf.size()
        );
        if (result > 0 && result < (int32_t)buf.size()) {
            formatted_prompt = std::string(buf.data(), result);
        }
    }

    // Tokenize
    const int n_tokens = -llama_tokenize(
        vocab, formatted_prompt.c_str(), formatted_prompt.size(),
        NULL, 0, true, true
    );
    std::vector<llama_token> tokens(n_tokens);
    if (llama_tokenize(vocab, formatted_prompt.c_str(), formatted_prompt.size(),
                       tokens.data(), tokens.size(), true, true) < 0) {
        llama_free(ctx);
        callback("", -1, true);
        return 0;
    }

    // Evaluate prompt in batches to avoid exceeding n_batch limit
    const int BATCH_SIZE = 512;
    int n_tokens_total = static_cast<int>(tokens.size());
    int n_processed = 0;
    bool prefill_failed = false;

    while (n_processed < n_tokens_total) {
        int n_batch = std::min(BATCH_SIZE, n_tokens_total - n_processed);

        llama_batch batch = llama_batch_init(n_batch, 0, 1);
        for (int i = 0; i < n_batch; i++) {
            int idx = n_processed + i;
            batch.token[i] = tokens[idx];
            batch.pos[i] = idx;
            batch.n_seq_id[i] = 1;
            batch.seq_id[i][0] = 0;
            // Only compute logits for the very last token
            batch.logits[i] = (idx == n_tokens_total - 1) ? 1 : 0;
        }
        batch.n_tokens = n_batch;

        if (llama_decode(ctx, batch) != 0) {
            llama_batch_free(batch);
            prefill_failed = true;
            break;
        }
        llama_batch_free(batch);
        n_processed += n_batch;
    }

    if (prefill_failed) {
        llama_free(ctx);
        callback("", -1, true);
        return 0;
    }

    // Create sampler chain
    auto sparams = llama_sampler_chain_default_params();
    sparams.no_perf = false;
    llama_sampler* smpl = llama_sampler_chain_init(sparams);
    
    llama_sampler_chain_add(smpl, llama_sampler_init_penalties(
        llama_vocab_n_tokens(vocab), max_tokens, repeat_penalty, 0.0f, 0.0f
    ));
    llama_sampler_chain_add(smpl, llama_sampler_init_top_k(top_k));
    llama_sampler_chain_add(smpl, llama_sampler_init_top_p(top_p, 1));
    llama_sampler_chain_add(smpl, llama_sampler_init_min_p(0.05f, 1));
    llama_sampler_chain_add(smpl, llama_sampler_init_temp(temperature));
    llama_sampler_chain_add(smpl, llama_sampler_init_dist(0));

    // Stream tokens
    size_t n_gen = 0;
    bool should_continue = true;

    while (n_gen < static_cast<size_t>(max_tokens) && should_continue) {
        llama_token new_token = llama_sampler_sample(smpl, ctx, -1);

        // Check for EOS
        bool is_eos = llama_vocab_is_eog(vocab, new_token);
        
        // Decode token to text
        char buf[128];
        int n_chars = llama_token_to_piece(vocab, new_token, buf, sizeof(buf), 0, true);
        std::string token_text(buf, n_chars > 0 ? n_chars : 0);

        // Call the streaming callback - returns false to stop
        should_continue = callback(token_text, new_token, is_eos);
        
        if (is_eos) {
            break;
        }

        // Prepare next batch
        llama_batch gen_batch = llama_batch_get_one(&new_token, 1);
        n_gen++;

        if (llama_decode(ctx, gen_batch) != 0) {
            callback("", -1, true);  // Signal error
            break;
        }
    }

    // Cleanup
    llama_sampler_free(smpl);
    llama_free(ctx);

    return n_gen;
}

void VPIDBridge::enable_validation(bool enabled) {
    validator_.enable(enabled);
    if (enabled) {
        LogLine() << "[VALIDATION] Enabled - tensor validation will run at all stages" << std::endl;
    } else {
        LogLine() << "[VALIDATION] Disabled - skipping tensor validation" << std::endl;
    }
}

// =============================================================================
// Inference Concurrency Control
// =============================================================================

void VPIDBridge::set_max_concurrent_inferences(int max_concurrent) {
    inference_gate_.set_limit(static_cast<size_t>(std::max(1, max_concurrent)));
}

void VPIDBridge::acquire_inference_slot(const std::string& group) {
    lifecycle_mutex_.lock_shared();
    inference_gate_.acquire(group);
}

void VPIDBridge::release_inference_slot(const std::string& group) {
    inference_gate_.release(group);
    lifecycle_mutex_.unlock_shared();
}

void VPIDBridge::set_validation_config(const ValidationConfig& config) {
    validator_.set_config(config);
    LogLine() << "[VALIDATION] Configuration updated:" << std::endl;
    LogLine() << "  Enable: " << (config.enable_validation ? "yes" : "no") << std::endl;
    LogLine() << "  Dequantization: " << (config.validate_dequantization ? "yes" : "no") << std::endl;
    LogLine() << "  vPID Write: " << (config.validate_vpid_write ? "yes" : "no") << std::endl;
    LogLine() << "  vPID Read: " << (config.validate_vpid_read ? "yes" : "no") << std::endl;
    LogLine() << "  Tensor Wiring: " << (config.validate_tensor_wiring ? "yes" : "no") << std::endl;
    LogLine() << "  Verbose: " << (config.verbose_output ? "yes" : "no") << std::endl;
}

const ValidationConfig& VPIDBridge::get_validation_config() const {
    return validator_.get_config();
}

std::shared_ptr<VPIDWorkspace> VPIDBridge::get_workspace(const std::string& model_name) {
    std::lock_guard<std::mutex> lock(models_mutex_);
    auto it = model_caches_.find(model_name);
    if (it == model_caches_.end()) {
        return nullptr;
    }
    return it->second->get_vpid();
}

std::shared_ptr<DequantCache> VPIDBridge::get_or_create_cache(
    const std::string& cache_key,
    const std::string& workspace_model_name,
    const std::string& quant_type)
{
    // Check if cache already exists (keyed by cache_key for easy lookup)
    auto it = model_caches_.find(cache_key);
    if (it != model_caches_.end()) {
        return it->second;
    }

    // Create new workspace for this model at: workspace_root/workspace_model_name/quant_type/workspace.bin
    // Use platform-native path composition. The previous hard-coded '\\'
    // separator created literal backslashes on Linux containers, so the
    // non-root runtime user could not create its workspace under /workspace.
    const std::filesystem::path workspace_path_fs =
        std::filesystem::path(workspace_root_) / workspace_model_name / quant_type / "workspace.bin";
    const std::string workspace_path = workspace_path_fs.string();
    LogLine() << "  [Per-Model Workspace] Creating: " << workspace_path << std::endl;

    // Create workspace directory
    std::filesystem::path dir_path = std::filesystem::path(workspace_path).parent_path();
    std::filesystem::create_directories(dir_path);

    // Weights run directly from the GGUF, so nothing is written here by default.
    // Older releases reserved 6x the GGUF size (at least 10 GB) for FP32
    // tensors; keep only a token reservation and give that space back. A file
    // that index.json still describes holds tensors the loader reads: keep it.
    constexpr size_t kIdleWorkspaceBytes = 1024 * 1024;
    size_t workspace_size = kIdleWorkspaceBytes;
    std::error_code workspace_error;
    const auto existing_size = std::filesystem::file_size(workspace_path_fs, workspace_error);
    if (!workspace_error && existing_size > kIdleWorkspaceBytes) {
        if (workspace_metadata_->model_exists(workspace_model_name, quant_type)) {
            workspace_size = static_cast<size_t>(existing_size);
        } else {
            // The manifest points into the FP32 region; drop it first so no
            // reader can follow it into released space.
            std::filesystem::remove(
                dir_path / "vdpe_cache" / "workspace_manifest.bin", workspace_error);
            LogLine() << "  [Workspace] Releasing unused FP32 reservation of "
                      << (existing_size / (1024 * 1024)) << " MB" << std::endl;
        }
    }

    // Create VPIDWorkspace with dynamic size
    // use_direct_io = TRUE for controlled RAM usage with tensor cache
    // use_direct_io = FALSE so memory mapping can back external tensors.
    // cache_budget = 4GB for tensor cache (used when Direct I/O is enabled)
    bool use_direct_io = false;  // FALSE = memory mapping for FAST external tensor loading!
    size_t cache_budget_bytes = 4ULL * 1024 * 1024 * 1024;  // 4GB cache
    auto vpid = std::make_shared<VPIDWorkspace>(workspace_path, workspace_size, use_direct_io, cache_budget_bytes);

    if (use_direct_io) {
        LogLine() << "  [Memory Mode] Direct I/O mode ENABLED - On-demand loading with "
                  << (cache_budget_bytes / (1024*1024*1024)) << "GB cache" << std::endl;
    } else {
        LogLine() << "  [Memory Mode] Memory-mapped mode ENABLED - Full workspace mapped to RAM" << std::endl;
    }

    // CRITICAL: Initialize the workspace (creates file and sets up memory mapping)
    if (!vpid->initialize()) {
        LogLine(std::cerr) << "  [ERROR] Failed to initialize VPIDWorkspace for " << workspace_model_name << std::endl;
        return nullptr;
    }

    // Create DequantCache
    auto cache = std::make_shared<DequantCache>(vpid);

    // Store in map (keyed by cache_key, workspace organized by workspace_model_name)
    model_caches_[cache_key] = cache;

    LogLine() << "  [Per-Model Workspace] ✓ Created cache for " << workspace_model_name << " (" << quant_type << ")" << std::endl;

    return cache;
}

//=============================================================================
// MCB Integration Methods
//=============================================================================

std::optional<VPIDBridge::BridgeModelInfo> VPIDBridge::get_model_info(const std::string& model_name) const {
    std::lock_guard<std::mutex> lock(models_mutex_);

    auto it = loaded_models_.find(model_name);
    if (it == loaded_models_.end() || !it->second) {
        return std::nullopt;
    }

    llama_model* model = it->second;

    BridgeModelInfo info;
    info.architecture = "unknown";

    // Get model info from llama.cpp (using correct API names)
    info.n_layers = llama_model_n_layer(model);
    info.n_heads = llama_model_n_head(model);
    int n_embd = llama_model_n_embd(model);
    info.head_dim = info.n_heads > 0 ? n_embd / info.n_heads : 0;
    info.context_length = llama_model_n_ctx_train(model);

    // Estimate parameter count from embedding dimension and layers
    info.parameters = 0;
    const auto placed = placements_.find(model_name);
    info.n_gpu_layers = placed == placements_.end() ? 0 : placed->second.gpu_layers;
    info.vpid = 0;

    // Get VRAM usage
    auto vram_it = model_vram_usage_.find(model_name);
    if (vram_it != model_vram_usage_.end()) {
        info.memory_bytes = vram_it->second * 1024 * 1024;  // Convert MB to bytes
    }

    return info;
}

std::optional<ModelPlacement> VPIDBridge::placement(const std::string& model_name) const {
    std::lock_guard<std::mutex> lock(models_mutex_);
    const auto found = placements_.find(model_name);
    return found == placements_.end() ? std::nullopt : std::optional<ModelPlacement>(found->second);
}

std::optional<size_t> VPIDBridge::vram_budget_left_mb(size_t budget_mb, const std::string& replaced) const {
    std::lock_guard<std::mutex> lock(models_mutex_);
    if (budget_mb == 0) budget_mb = configured_vram_budget_mb_;
    if (budget_mb == 0) return std::nullopt;
    const auto old = model_vram_usage_.find(replaced);
    const size_t used = old == model_vram_usage_.end()
        ? total_vram_used_ : model_lifecycle::subtract_saturating(total_vram_used_, old->second);
    return model_lifecycle::subtract_saturating(budget_mb, used);
}

size_t VPIDBridge::get_gpu_memory_used() const {
    std::lock_guard<std::mutex> lock(models_mutex_);
    return total_vram_used_ * 1024 * 1024;  // Convert MB to bytes
}

size_t VPIDBridge::get_gpu_memory_total() const {
    std::lock_guard<std::mutex> lock(models_mutex_);
    return configured_vram_budget_mb_ * 1024 * 1024;  // 0 means unknown/unconfigured
}

bool VPIDBridge::rebalance_gpu_memory() {
    if (rebalance_failure_for_test_.load(std::memory_order_relaxed)) {
        LogLine(std::cerr) << "[GPU Recovery] Injected rebalance failure (test hook)" << std::endl;
        return false;
    }
    std::lock_guard<std::mutex> lock(models_mutex_);
    if (configured_vram_budget_mb_ == 0) {
        return false; // Capacity is unknown; never evict speculatively.
    }
    const size_t high_watermark = (configured_vram_budget_mb_ * 85) / 100;
    bool changed = false;
    while (total_vram_used_ > high_watermark && !loaded_models_.empty()) {
        if (evict_lru_model().empty()) break;
        changed = true;
    }
    return changed || total_vram_used_ <= high_watermark;
}

void VPIDBridge::set_reload_failure_for_test(bool enabled) noexcept {
    reload_failure_for_test_.store(enabled, std::memory_order_relaxed);
}

void VPIDBridge::set_rebalance_failure_for_test(bool enabled) noexcept {
    rebalance_failure_for_test_.store(enabled, std::memory_order_relaxed);
}

} // namespace snapllm
