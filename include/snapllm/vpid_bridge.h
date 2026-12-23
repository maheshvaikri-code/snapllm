/**
 * @file vpid_bridge.h
 * @brief Bridge between vPID cache and llama.cpp inference
 *
 * This module acts as an adapter between SnapLLM's vPID cache system
 * and llama.cpp's inference engine. It allows llama.cpp to load
 * pre-dequantized F32 tensors directly from the vPID workspace
 * instead of loading and dequantizing from GGUF files.
 */

#pragma once

#include "vpid_workspace.h"
#include "cache_precision.h"
#include "chat_session.h"
#include "dequant_cache.h"
#include "vpid_hot_cache.h"
#include "validation.h"
#include "workspace_metadata.h"
#include <string>
#include <memory>
#include <optional>
#include <unordered_map>
#include <mutex>
#include <shared_mutex>
#include <condition_variable>
#include <functional>
#include <atomic>
#include <filesystem>
#include <limits>

// Token streaming callback type
// Parameters: token_text, token_id, is_eos (end of sequence)
// Return: true to continue, false to stop generation
using TokenCallback = std::function<bool(const std::string& token, int token_id, bool is_eos)>;

/**
 * @brief GPU configuration for model loading
 */
struct GPUConfig {
    int n_gpu_layers = -1;      // Number of layers to offload to GPU (-1 = auto, 0 = CPU only, 999 = all)
    size_t vram_budget_mb = 0;  // VRAM budget in MB (0 = auto-detect)
    bool use_flash_attn = true; // Enable Flash Attention when available
    
    static GPUConfig auto_detect() {
        GPUConfig config;
        config.n_gpu_layers = -1;  // Auto-detect
        return config;
    }
    
    static GPUConfig cpu_only() {
        GPUConfig config;
        config.n_gpu_layers = 0;
        return config;
    }
    
    static GPUConfig with_layers(int layers) {
        GPUConfig config;
        config.n_gpu_layers = layers;
        return config;
    }
};

// Forward declare llama.cpp types
struct llama_model;
struct llama_context;
struct ggml_tensor;
struct ggml_context;

namespace snapllm {

class KVCacheExtractor;
struct ChatSession;

namespace model_lifecycle {

constexpr size_t subtract_saturating(size_t value, size_t amount) noexcept {
    return amount >= value ? 0 : value - amount;
}

constexpr bool budget_requires_eviction(
    size_t used_mb,
    size_t needed_mb,
    size_t budget_mb) noexcept {
    return budget_mb != 0 &&
           (used_mb > budget_mb || needed_mb > budget_mb - used_mb);
}

inline std::optional<size_t> checked_model_size_mb(
    const std::filesystem::path& path) noexcept {
    std::error_code error;
    const auto bytes = std::filesystem::file_size(path, error);
    if (error) {
        return std::nullopt;
    }
    constexpr std::uintmax_t bytes_per_mb = 1024U * 1024U;
    const auto megabytes =
        bytes / bytes_per_mb + (bytes % bytes_per_mb == 0U ? 0U : 1U);
    if (megabytes > (std::numeric_limits<size_t>::max)()) {
        return std::nullopt;
    }
    return static_cast<size_t>(megabytes);
}

class ContextLifetimeTracker {
public:
    std::shared_ptr<void> acquire(const std::string& model_name) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ++references_[model_name];
        }
        return std::shared_ptr<void>(
            this,
            [this, model_name](void*) noexcept {
                std::lock_guard<std::mutex> lock(mutex_);
                auto found = references_.find(model_name);
                if (found != references_.end() && --found->second == 0) {
                    references_.erase(found);
                    condition_.notify_all();
                }
            });
    }

    void wait_for_zero(const std::string& model_name) {
        std::unique_lock<std::mutex> lock(mutex_);
        condition_.wait(lock, [this, &model_name] {
            return references_.find(model_name) == references_.end();
        });
    }

    void wait_for_all() {
        std::unique_lock<std::mutex> lock(mutex_);
        condition_.wait(lock, [this] { return references_.empty(); });
    }

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    std::unordered_map<std::string, size_t> references_;
};

} // namespace model_lifecycle

/**
 * @brief Chat message data for batch processing
 */
struct ChatMessageData {
    std::string role;
    std::string content;
};

/**
 * @brief Per-prompt configuration for parallel batch processing
 */
struct BatchPromptItem {
    std::string raw_prompt;                        ///< Raw text prompt (backward compat)
    std::vector<ChatMessageData> messages;          ///< Chat messages [{role, content}]
    std::optional<std::string> system_prompt;       ///< Override default system prompt
    int max_tokens = 512;
    std::optional<float> temperature;
    std::optional<float> top_p;
    std::optional<int> top_k;
    std::optional<float> repeat_penalty;
};

/**
 * @brief Per-prompt result from parallel batch processing
 */
struct BatchResult {
    std::string generated_text;
    size_t tokens_generated = 0;
    double latency_ms = 0.0;
    bool success = true;
    std::string error;
};

/**
 * @class VPIDBridge
 * @brief Bridge between vPID cache and llama.cpp
 *
 * This class provides the integration layer that allows llama.cpp
 * to use pre-dequantized tensors from the vPID cache instead of
 * loading quantized weights from GGUF files.
 *
 * Key functionality:
 * - Load GGUF models using llama.cpp's parser
 * - Dequantize all tensors using llama.cpp's optimized kernels
 * - Store dequantized F32 tensors in vPID workspace
 * - Provide tensor data to llama.cpp during inference
 *
 * Usage:
 * @code
 * auto vpid = std::make_shared<VPIDWorkspace>("workspace.bin", 100 * 1024ULL * 1024 * 1024);
 * auto cache = std::make_shared<DequantCache>(vpid);
 * VPIDBridge bridge(cache);
 *
 * // Load model - dequantizes once and stores in vPID
 * bridge.load_model("llama3", "D:\\Models\\llama3-8b-q5.gguf");
 *
 * // Public generation APIs create and own inference contexts internally.
 * auto text = bridge.generate_text("llama3", "Hello");
 * @endcode
 */
class VPIDBridge {
public:
    /**
     * @brief Construct bridge with workspace root directory
     * @param workspace_root Root directory for model workspaces
     *                       Default: ~/SnapLLM_Workspace (user's home directory)
     */
    explicit VPIDBridge(const std::string& workspace_root = "");

    /**
     * @brief Destructor
     */
    ~VPIDBridge();

    /**
     * @brief Load GGUF model, dequantize, and store in vPID
     *
     * This method:
     * 1. Uses llama.cpp's GGUF parser to read model metadata and tensors
     * 2. Iterates through all tensors in the model
     * 3. Uses llama.cpp's optimized dequantization functions (dequantize_row_q4_0, etc.)
     * 4. Stores the resulting F32 tensors in vPID workspace
     * 5. Builds tensor catalog for fast lookup
     *
     * @param model_name Name to identify this model
     * @param gguf_path Path to GGUF file
     * @param force_reload If true, reload even if already in cache
     * @return true if successful, false otherwise
     */
    bool load_and_dequantize_model(
        const std::string& model_name,
        const std::string& gguf_path,
        bool force_reload = false,
        const GPUConfig& gpu_config = GPUConfig::auto_detect()
    );

    /**
     * @brief Unload model from cache
     * @param model_name Model to unload
     */
    void unload_model(const std::string& model_name);

    /**
     * @brief Check if model is loaded
     * @param model_name Model name
     * @return true if loaded
     */
    bool is_model_loaded(const std::string& model_name) const;

    /**
     * @brief Enable/disable validation
     * @param enabled Whether to enable validation
     */
    void enable_validation(bool enabled);

    /**
     * @brief Set max concurrent inference requests (default: 1 for GPU safety)
     * @param max_concurrent Maximum number of simultaneous inference operations
     */
    void set_max_concurrent_inferences(int max_concurrent);

    /** Set the KV cache precision used by contexts created from now on. */
    void set_cache_precision(CachePrecision precision) noexcept {
        cache_precision_.store(precision, std::memory_order_relaxed);
    }
    CachePrecision cache_precision() const noexcept {
        return cache_precision_.load(std::memory_order_relaxed);
    }

    /**
     * @brief Configure validation settings
     * @param config Validation configuration
     */
    void set_validation_config(const ValidationConfig& config);

    /**
     * @brief Get current validation configuration
     * @return Current validation config
     */
    const ValidationConfig& get_validation_config() const;

    /**
     * @brief Get workspace for a specific model
     * @param model_name Model name
     * @return Workspace pointer, or nullptr if model not loaded
     */
    std::shared_ptr<VPIDWorkspace> get_workspace(const std::string& model_name);

    /**
     * @brief Model information for MCB integration
     */
    struct BridgeModelInfo {
        std::string architecture;
        uint64_t parameters = 0;
        uint32_t context_length = 0;
        uint32_t n_layers = 0;
        uint32_t n_heads = 0;
        uint32_t head_dim = 0;
        uint32_t n_gpu_layers = 0;
        size_t memory_bytes = 0;
        uint32_t vpid = 0;
    };

    /**
     * @brief Get model information
     * @param model_name Model name
     * @return Model info if loaded
     */
    std::optional<BridgeModelInfo> get_model_info(const std::string& model_name) const;

    /**
     * @brief Get GPU memory used
     * @return GPU memory used in bytes
     */
    size_t get_gpu_memory_used() const;

    /**
     * @brief Get total GPU memory
     * @return Total GPU memory in bytes
     */
    size_t get_gpu_memory_total() const;

    /** Evict least-recently-used residents when configured VRAM is pressured. */
    bool rebalance_gpu_memory();

    /**
     * Inject deterministic lifecycle failures for hardware-independent tests.
     * These hooks are process-wide and must be reset after each test. They are
     * intentionally opt-in and have no effect during normal operation.
     */
    static void set_reload_failure_for_test(bool enabled) noexcept;
    static void set_rebalance_failure_for_test(bool enabled) noexcept;

    /**
     * @brief Generate text from a prompt (Phase 4)
     *
     * This is the end-to-end inference function that:
     * 1. Creates inference context
     * 2. Tokenizes prompt
     * 3. Evaluates tokens
     * 4. Samples and generates new tokens
     * 5. Returns generated text
     *
     * @param model_name Model to use for generation
     * @param prompt Input prompt text
     * @param max_tokens Maximum tokens to generate
     * @return Generated text string
     */
    std::string generate_text(
        const std::string& model_name,
        const std::string& prompt,
        int max_tokens = 50,
        size_t* actual_tokens = nullptr,
        float temperature = 0.8f,
        float top_p = 0.95f,
        int top_k = 40,
        float repeat_penalty = 1.1f
    );

    /**
     * @brief Generate text with streaming callback (true token-by-token streaming)
     *
     * This method enables real-time token streaming by calling the callback
     * function after each token is generated. The callback receives:
     * - token: The decoded text for this token
     * - token_id: The llama.cpp token ID
     * - is_eos: True if this is the end-of-sequence token
     *
     * @param model_name Model to use for generation
     * @param prompt Input prompt text
     * @param callback Function called for each generated token
     * @param max_tokens Maximum tokens to generate
     * @param temperature Sampling temperature (higher = more random)
     * @param top_p Nucleus sampling probability threshold
     * @param top_k Top-k sampling (0 = disabled)
     * @param repeat_penalty Repetition penalty
     * @return Total number of tokens generated
     */
    size_t generate_text_streaming(
        const std::string& model_name,
        const std::string& prompt,
        TokenCallback callback,
        int max_tokens = 50,
        float temperature = 0.8f,
        float top_p = 0.95f,
        int top_k = 40,
        float repeat_penalty = 1.1f
    );

    /**
     * @brief Generate text for multiple prompts in parallel using multi-sequence batch decoding
     *
     * Uses a single llama_context with multiple sequence IDs to process
     * all prompts concurrently. Each sequence gets independent sampling.
     *
     * @param model_name     Model to use
     * @param items          Vector of batch prompt items
     * @param default_temp   Default temperature if not overridden per-prompt
     * @param default_top_p  Default top_p if not overridden per-prompt
     * @param default_top_k  Default top_k if not overridden per-prompt
     * @param default_repeat Default repeat_penalty if not overridden per-prompt
     * @return Vector of results, one per input prompt (same order)
     */
    std::vector<BatchResult> generate_batch_parallel(
        const std::string& model_name,
        const std::vector<BatchPromptItem>& items,
        float default_temp = 0.8f,
        float default_top_p = 0.95f,
        int default_top_k = 40,
        float default_repeat_penalty = 1.1f
    );

    /**
     * @brief Generate text using pre-injected KV cache (vPID L2)
     *
     * This method generates text after KV cache has been injected via
     * KVCacheExtractor::inject(). It skips the prefill step for cached
     * context tokens and only processes the query tokens.
     *
     * @param model_name Model to use
     * @param ctx Pre-existing context with injected KV cache
     * @param query The query/prompt to process (context already cached)
     * @param context_token_count Number of tokens already in KV cache
     * @param max_tokens Maximum tokens to generate
     * @param temperature Sampling temperature
     * @param top_p Top-p sampling
     * @param top_k Top-k sampling
     * @param repeat_penalty Repetition penalty
     * @return Generated text
     */
    std::string generate_with_injected_kv(
        const std::string& model_name,
        llama_context* ctx,
        const std::string& query,
        int context_token_count,
        int max_tokens = 50,
        float temperature = 0.8f,
        float top_p = 0.95f,
        int top_k = 40,
        float repeat_penalty = 1.1f
    );

    /**
     * @brief Generate text with streaming using pre-injected KV cache (vPID L2)
     *
     * This is the streaming version of generate_with_injected_kv.
     * Skips context prefill by using the already-populated KV cache.
     *
     * @param model_name Name of the model to use
     * @param ctx llama_context with KV cache already injected
     * @param query Query text to generate response for
     * @param context_token_count Number of tokens already in KV cache
     * @param callback Callback function for streaming tokens
     * @param max_tokens Maximum tokens to generate
     * @param temperature Sampling temperature
     * @param top_p Top-p sampling
     * @param top_k Top-k sampling
     * @param repeat_penalty Repetition penalty
     * @return Number of tokens generated
     */
    size_t generate_streaming_with_injected_kv(
        const std::string& model_name,
        llama_context* ctx,
        const std::string& query,
        int context_token_count,
        TokenCallback callback,
        int max_tokens = 50,
        float temperature = 0.8f,
        float top_p = 0.95f,
        int top_k = 40,
        float repeat_penalty = 1.1f
    );

    /**
     * Continue a chat. Only text that is not loaded from the previous request is
     * read. `stats` is updated before the first callback.
     */
    void generate_chat(
        const std::string& model_name, const std::vector<ChatMessageData>& messages,
        const TokenCallback& callback, const ChatOptions& options, ChatStats& stats);

    /**
     * Replace older messages by a summary if the conversation is nearly full.
     * Call after the reply was delivered. Returns true if a summary was made.
     */
    bool compact_chat(
        const std::string& model_name, std::vector<ChatMessageData> messages,
        const std::string& reply, const ChatOptions& options);

    /** Free the memory of conversations that are kept loaded. */
    void release_chat_sessions();

private:
    friend class KVCacheExtractor;

    static constexpr size_t kMaxChatSessions = 2;
    struct ChatSlot;
    std::shared_ptr<ChatSession> take_chat_session(
        const std::string& model_name, const ChatOptions& options);
    void return_chat_session(const std::string& model_name, std::shared_ptr<ChatSession> session);

    // Sessions lease their model, so they must be released before waiting for a
    // model to become unused. A request in progress owns its session, and the
    // epoch tells it to free that session instead of returning it.
    std::mutex chat_sessions_mutex_;
    std::unordered_map<std::string, std::shared_ptr<ChatSession>> chat_sessions_;
    uint64_t chat_session_epoch_ = 0;
    chat::CompactionStore compactions_;

    // Raw llama.cpp pointers are internal-only. The lease keeps model storage
    // alive for every context created by KVCacheExtractor.
    std::pair<llama_context*, std::shared_ptr<void>> create_leased_inference_context(
        const std::string& model_name,
        int n_ctx = 2048,
        int n_batch = 512,
        std::optional<CachePrecision> precision = std::nullopt);
    llama_context* create_inference_context(
        const std::string& model_name,
        int n_ctx = 2048,
        int n_batch = 512,
        std::optional<CachePrecision> precision = std::nullopt);
    const float* get_tensor_data(
        const std::string& model_name,
        const std::string& tensor_name);
    const TensorInfo* get_tensor_info(
        const std::string& model_name,
        const std::string& tensor_name);

    std::string workspace_root_;  // Root directory for all model workspaces
    std::unique_ptr<VPIDHotCache> hot_cache_;  // HOT tier RAM cache (shared across ALL models)
    TensorValidator validator_;  // Tensor validation system
    std::unique_ptr<WorkspaceMetadata> workspace_metadata_;  // Persistent cache metadata

    // Per-model storage
    std::unordered_map<std::string, std::shared_ptr<DequantCache>> model_caches_;  // model_name -> cache
    std::unordered_map<std::string, llama_model*> loaded_models_;  // model_name -> llama_model
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> model_access_times_;  // For LRU eviction
    mutable std::mutex models_mutex_;  // Mutable to allow locking in const methods
    mutable std::shared_mutex lifecycle_mutex_;  // Inference holds shared ownership; load/unload is exclusive
    model_lifecycle::ContextLifetimeTracker context_lifetimes_;

    // GPU memory management - Smart VRAM budgeting
    std::unordered_map<std::string, size_t> model_vram_usage_;  // model_name -> VRAM in MB
    size_t total_vram_used_ = 0;  // Current total VRAM usage in MB
    std::atomic<CachePrecision> cache_precision_{CachePrecision::FP8};
    size_t configured_vram_budget_mb_ = 0;  // 0 means capacity is unknown; do not evict speculatively

    inline static std::atomic<bool> reload_failure_for_test_{false};
    inline static std::atomic<bool> rebalance_failure_for_test_{false};

    /**
     * @brief Evict models until we have enough VRAM space
     * @param needed_mb VRAM space needed in MB
     * @return true if enough space was freed, false otherwise
     */
    bool ensure_vram_space(size_t needed_mb);

    // RAM Cache for FLASH RELOAD - stores evicted model's GGUF path for fast reload
    struct RAMCacheEntry {
        std::string gguf_path;              // Path to GGUF file for reload
        std::string extracted_name;         // Extracted model name
        std::string quant_type;             // Quantization type
        std::chrono::steady_clock::time_point cached_time;
    };
    std::unordered_map<std::string, RAMCacheEntry> ram_cache_;  // model_name -> cache entry

    // Inference concurrency control - prevents GPU OOM from concurrent contexts
    // Only max_concurrent_inferences_ requests can run inference simultaneously;
    // additional requests block until a slot opens.
    mutable std::mutex inference_mutex_;
    std::condition_variable inference_cv_;
    int active_inferences_ = 0;
    int max_concurrent_inferences_ = 1;  // Default: serialize GPU inference

    class InferenceSlotGuard;
    void acquire_inference_slot();
    void release_inference_slot();

    // Static flag for llama.cpp backend - only init once across all instances
    static bool backend_initialized_;
    static std::mutex backend_mutex_;

    /**
     * @brief Evict least recently used model from GPU memory
     * @return Name of evicted model, or empty string if no eviction needed
     */
    std::string evict_lru_model();

    /**
     * @brief Dequantize a single tensor using llama.cpp functions
     * @param tensor_data Pointer to quantized data
     * @param tensor_type GGML type (Q4_0, Q5_0, etc.)
     * @param num_elements Number of elements
     * @return Vector of dequantized F32 values
     */
    std::vector<float> dequantize_tensor(
        const void* tensor_data,
        int tensor_type,
        size_t num_elements
    );

    /**
     * @brief Load model with llama.cpp structure but wire tensors to vPID
     *
     * This is the custom loader that:
     * 1. Loads GGUF with llama.cpp (gets model structure)
     * 2. Replaces tensor data pointers with vPID pointers
     * 3. Enables fast reload without re-dequantization
     *
     * @param model_name Model name
     * @param gguf_path Path to GGUF file
     * @param model_info Metadata with vPID offsets
     * @param cache DequantCache instance containing the tensors
     * @return true if successful
     */
    bool load_model_with_vpid_tensors(
        const std::string& model_name,
        const std::string& gguf_path,
        const ModelInfo* model_info,
        std::shared_ptr<DequantCache> cache
    );

    /**
     * @brief Get or create DequantCache for a specific model
     *
     * Creates workspace at: D:\SnapLLM_Workspace\<model_name>\<quant_type>\workspace.bin
     * The file is a small reservation unless index.json lists stored tensors.
     *
     * @param cache_key Cache lookup key
     * @param workspace_model_name Model name (e.g., "medicine-llm")
     * @param quant_type Quantization type (e.g., "Q8_0")
     * @return Shared pointer to DequantCache, or nullptr on failure
     */
    std::shared_ptr<DequantCache> get_or_create_cache(
        const std::string& cache_key,
        const std::string& workspace_model_name,
        const std::string& quant_type
    );
};

} // namespace snapllm
