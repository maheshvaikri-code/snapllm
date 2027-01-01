/**
 * @file model_manager.h
 * @brief Model Manager - Multi-model orchestration and switching
 *
 * SnapLLM Model Manager provides:
 * - Model switching that includes any required residency reload
 * - Multi-model support with shared HOT cache
 * - GPU/CPU inference with llama.cpp backend
 * - Batch inference support
 */

#pragma once

#include "vpid_workspace.h"
#include "dequant_cache.h"
#include "vpid_bridge.h"
#include "model_types.h"
#include <string>
#include <memory>
#include <vector>
#include <optional>
#include <unordered_set>
#include <unordered_map>
#include <mutex>

namespace snapllm {

/**
 * @brief Domain type for cache optimization
 */
enum class DomainType {
    General = 0,    // Default balanced configuration
    Code,           // Code generation - large caches
    Chat,           // Conversational - balanced
    Reasoning,      // Complex reasoning - large processing cache
    Vision          // Vision tasks - minimal caching
};

/**
 * @brief Model Manager
 *
 * Orchestrates multiple models, handles switching, and manages resources.
 * A successful switch means the selected model is resident and ready.
 */
class ModelManager {
public:
    /**
     * @brief Construct with workspace root directory
     * @param workspace_root Path for model workspaces (default: ~/SnapLLM_Workspace)
     *                       Windows: %USERPROFILE%\SnapLLM_Workspace
     *                       Linux: $HOME/SnapLLM_Workspace
     */
    explicit ModelManager(const std::string& workspace_root = "");

    /**
     * @brief Construct with existing VPIDWorkspace (legacy)
     */
    explicit ModelManager(std::shared_ptr<VPIDWorkspace> vpid);

    // Model lifecycle
    // cache_only is retained for source compatibility; true fails explicitly
    // because direct cache-only construction is not implemented.
    bool load_model(const std::string& name, const std::string& gguf_path,
                    bool cache_only = false, DomainType domain = DomainType::General,
                    const GPUConfig& gpu_config = GPUConfig::auto_detect());
    void unload_model(const std::string& name);
    bool switch_model(const std::string& name);

    // Inference
    std::string generate(const std::string& prompt, size_t max_tokens = 100, size_t* actual_tokens = nullptr,
                        float temperature = 0.8f, float top_p = 0.95f, int top_k = 40, float repeat_penalty = 1.1f);
    /** Generate using an explicit model without mutating global selection state. */
    std::string generate_for_model(const std::string& model_name, const std::string& prompt,
                                   size_t max_tokens = 100, size_t* actual_tokens = nullptr,
                                   float temperature = 0.8f, float top_p = 0.95f,
                                   int top_k = 40, float repeat_penalty = 1.1f,
                                   size_t* prompt_tokens = nullptr,
                                   const std::function<bool()>& wanted = {});
    std::vector<std::string> generate_batch(const std::vector<std::string>& prompts, size_t max_tokens = 100);

    // Parallel batch processing with per-prompt chat messages and sampling parameters
    std::vector<BatchResult> generate_batch(
        const std::vector<BatchPromptItem>& items,
        float default_temp = 0.8f, float default_top_p = 0.95f,
        int default_top_k = 40, float default_repeat_penalty = 1.1f
    );
    /** Generate a batch for an explicit model without changing global selection. */
    std::vector<BatchResult> generate_batch_for_model(
        const std::string& model_name, const std::vector<BatchPromptItem>& items,
        float default_temp = 0.8f, float default_top_p = 0.95f,
        int default_top_k = 40, float default_repeat_penalty = 1.1f,
        const std::function<bool()>& wanted = {}
    );

    // Streaming inference - true token-by-token streaming with callback
    size_t generate_streaming(const std::string& prompt, TokenCallback callback,
                              size_t max_tokens = 100, float temperature = 0.8f,
                              float top_p = 0.95f, int top_k = 40, float repeat_penalty = 1.1f);
    /** Stream using an explicit model without mutating global selection state. */
    size_t generate_streaming_for_model(const std::string& model_name, const std::string& prompt,
                                        TokenCallback callback, size_t max_tokens = 100,
                                        float temperature = 0.8f, float top_p = 0.95f,
                                        int top_k = 40, float repeat_penalty = 1.1f);

    /** Continue a chat with an explicit model. See VPIDBridge::generate_chat. */
    void chat(const std::string& model_name, const std::vector<ChatMessageData>& messages,
              const TokenCallback& callback, const ChatOptions& options, ChatStats& stats);

    /** Read a document once, then ask about it. See VPIDBridge. */
    DocumentError read_document(const std::string& model_name, const std::string& content,
                                int context_size, DocumentState& document);
    DocumentError query_document(const std::string& model_name, const DocumentRef& document,
                                 const std::string& query, const ChatOptions& options,
                                 const TokenCallback& callback, ChatStats& stats);

    /** Turn texts into vectors. See VPIDBridge::embed. */
    void embed(const std::string& model_name, const std::vector<std::string>& texts, size_t dimensions,
               const std::function<bool()>& keep_going, std::vector<std::vector<float>>& vectors,
               ChatStats& stats);

    /** Judge how well documents answer a query. See VPIDBridge::rank. */
    void rank(const std::string& model_name, const std::string& query, const std::vector<std::string>& documents,
              size_t max_document_tokens, const std::function<bool()>& keep_going, std::vector<float>& scores,
              ChatStats& stats);

    // Reserved compatibility surface; throws because cache-only inference is
    // not implemented.
    std::string run_inference_from_cache(const std::string& model_name,
                                         const std::string& prompt, int max_tokens);

    // Status
    std::string get_current_model() const;
    std::vector<std::string> get_loaded_models() const;
    std::vector<std::string> list_models() const { return get_loaded_models(); }  // MCB alias
    bool is_loaded(const std::string& name) const;
    bool unload_model_bool(const std::string& name);  // Returns bool version for MCB
    ModelType get_model_type(const std::string& name) const;
    /// The file of a model, or nothing if it is not on this computer.
    std::string path_of(const std::string& name) const;

    /** Rebalance GPU residency and recover the active model after eviction. */
    bool rebalance_gpu();
    bool recover_model(const std::string& name);

    // Model info (for MCB integration)
    struct ModelInfo {
        std::string id;
        std::string path;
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

    std::optional<ModelInfo> get_model_info(const std::string& name) const;
    uint32_t get_vpid(const std::string& name) const;

    // Memory stats (for MCB)
    size_t get_gpu_memory_used() const;
    size_t get_gpu_memory_total() const;

    // Validation control
    void enable_validation(bool enabled);
    void set_validation_config(const ValidationConfig& config);
    const ValidationConfig& get_validation_config() const;

    // Prompt-cache control is reserved; both methods throw unsupported.
    void print_cache_stats() const;
    void clear_prompt_cache();
    void enable_prompt_cache(bool enabled);

    // Workspace access
    std::shared_ptr<VPIDWorkspace> get_workspace(const std::string& model_name) const;

    // Bridge access
    std::shared_ptr<VPIDBridge> get_bridge() const { return bridge_; }

private:
    std::string workspace_root_;
    std::shared_ptr<VPIDWorkspace> vpid_;
    std::shared_ptr<DequantCache> cache_;
    std::shared_ptr<VPIDBridge> bridge_;
    std::string current_model_;
    std::unordered_set<std::string> loaded_models_;
    std::unordered_map<std::string, std::string> model_paths_;  // model_name -> gguf_path for auto-reload
    std::unordered_map<std::string, GPUConfig> gpu_configs_;  // And how it was loaded
    std::unordered_map<std::string, ModelPurpose> purposes_;  // Of the loaded models, also while evicted
    bool prompt_cache_enabled_ = true;
    mutable std::mutex state_mutex_;
    mutable std::mutex lifecycle_mutex_;

    /// Why a model cannot write text; empty if it can.
    std::string no_text_reason(const std::string& name) const;

    // Auto-reload evicted model from disk cache
    bool ensure_model_in_gpu(const std::string& name);
    bool ensure_model_in_gpu_locked(const std::string& name);
};

} // namespace snapllm
