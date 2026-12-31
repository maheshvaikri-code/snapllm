/**
 * @file multimodal_bridge.h
 * @brief Bridge for multimodal (vision/audio) support using llama.cpp's mtmd library
 *
 * This module provides integration with llama.cpp's mtmd library for vision-language
 * models like Qwen2.5-Omni, LLaVA, Gemma3, etc.
 */

#pragma once

#include "snapllm/gpu_offload.h"
#include "cache_precision.h"
#include "chat_message.h"
#include "chat_session.h"
#include "model_types.h"
#include <optional>
#include <string>
#include <memory>
#include <vector>
#include <functional>

// Forward declarations
struct llama_model;
struct llama_context;
struct mtmd_context;
struct mtmd_bitmap;
struct mtmd_input_chunks;

namespace snapllm {

/**
 * @struct MultimodalConfig
 * @brief Configuration for multimodal model loading
 */
struct MultimodalConfig {
    std::string model_name;      // Caller-supplied identifier used by the API
    std::string model_path;      // Path to main LLM model (.gguf)
    std::string mmproj_path;     // Path to multimodal projector (.gguf)
    bool use_gpu = true;         // Use GPU for vision encoding
    int n_threads = 4;           // Number of threads for encoding
    int n_gpu_layers = -1;       // GPU layers for LLM (-1 = as many as fit)
    std::optional<std::size_t> vram_budget_left_mb;  // For -1: at most this much GPU memory
    int ctx_size = 8192;         // Context size
    CachePrecision cache_precision = CachePrecision::FP8;  // KV cache precision
};

/**
 * @class MultimodalBridge
 * @brief Bridge for multimodal inference with vision-language models
 *
 * Supports models like:
 * - Qwen2.5-Omni (vision + audio)
 * - LLaVA (vision)
 * - Gemma3 (vision)
 * - MiniCPM-V (vision)
 */
class MultimodalBridge {
public:
    /// Gets the reply as it is written. Returns false to stop
    using TokenCallback = std::function<bool(const std::string& token, int token_id, bool is_done)>;

    /**
     * @brief Construct multimodal bridge
     */
    MultimodalBridge();

    /**
     * @brief Destructor
     */
    ~MultimodalBridge();

    // Prevent copying
    MultimodalBridge(const MultimodalBridge&) = delete;
    MultimodalBridge& operator=(const MultimodalBridge&) = delete;

    /**
     * @brief Load a multimodal model with its projector
     *
     * @param config Model configuration
     * @return true if successful
     */
    bool load_model(const MultimodalConfig& config);

    /**
     * @brief Check if a model is loaded
     * @return true if model is loaded
     */
    bool is_loaded() const;

    /**
     * @brief Unload the current model
     */
    void unload();

    /**
     * @brief Check if model supports vision
     * @return true if vision is supported
     */
    bool supports_vision() const;

    /**
     * @brief Check if model supports audio
     * @return true if audio is supported
     */
    bool supports_audio() const;

    /**
     * @brief Answer a chat, with or without pictures
     *
     * Leaves out the oldest messages if the chat is too long. Errors are in the stats.
     * @param name The model that should answer. It can have been replaced in the meantime
     * @param callback Gets the reply as it is written, and returns false to stop
     * @param wanted Whether somebody still waits, asked while the chat is read. Empty: always
     */
    void chat(const std::string& name, const std::vector<ChatMessageData>& messages, const TokenCallback& callback,
              const ChatOptions& options, ChatStats& stats, const std::function<bool()>& wanted = {});

    /**
     * @brief Get model info
     * @return Model architecture name
     */
    std::string get_model_info() const;

    /**
     * @brief Get the identifier the loaded model was registered under
     *
     * Falls back to the architecture description when no name was supplied.
     * Does not wait for a running generation.
     * @return Model identifier, or an empty string when nothing is loaded
     */
    std::string get_model_name() const;

    /**
     * @brief Whether the loaded model places any layers on a GPU
     */
    ModelPlacement placement() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace snapllm
