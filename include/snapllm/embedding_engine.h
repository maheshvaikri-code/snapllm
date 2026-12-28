/**
 * @file embedding_engine.h
 * @brief Turns texts into vectors, or judges them, with a model that was made for it
 */

#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct llama_context;
struct llama_model;

namespace snapllm {

/// What a GGUF model is made for.
enum class ModelPurpose {
    Text,
    Embeddings,
    Ranking,                       ///< Judges how well a text fits a question
};
/// `path` is the file of the model: some only show by their layers that they rank texts.
ModelPurpose model_purpose(const llama_model* model, const std::string& path);
/// Whether a file has the layer that turns a text into a judgement. It got lost in some.
bool has_judging_layer(const std::string& path);

/**
 * Computes many short texts in one step. Requests take turns after each step, so that a
 * long one does not hold up the others.
 */
class EmbeddingEngine {
public:
    /// The longest text that the model can read.
    static size_t longest_text(const llama_model* model);

    /// `lease` keeps the model loaded. Texts have at most `text_size` tokens.
    /// Returns nothing if there is not enough memory.
    static std::shared_ptr<EmbeddingEngine> create(llama_model* model, ModelPurpose purpose,
                                                   std::shared_ptr<void> lease, size_t text_size);
    ~EmbeddingEngine();
    EmbeddingEngine(const EmbeddingEngine&) = delete;
    EmbeddingEngine& operator=(const EmbeddingEngine&) = delete;

    /// What the model returns for each text: a vector, or its judgements. `keep_going` is asked before each step.
    /// Returns false if it said no, or explains the `error`.
    bool run(const std::vector<std::vector<int32_t>>& texts, const std::function<bool()>& keep_going,
             std::vector<std::vector<float>>& vectors, std::string& error);

    size_t text_size() const { return capacity_; }

private:
    EmbeddingEngine(llama_context* context, std::shared_ptr<void> lease, size_t capacity, size_t width);
    bool compute(const std::vector<std::vector<int32_t>>& texts, size_t begin, size_t end,
                 std::vector<std::vector<float>>& vectors);

    llama_context* context_;
    std::shared_ptr<void> lease_;
    const size_t capacity_;        ///< Tokens of all texts in a step
    const size_t width_;           ///< How many numbers there are for each text

    std::mutex mutex_;
    std::condition_variable turn_changed_;
    uint64_t next_ticket_ = 0;     ///< Requests take turns in the order in which they asked
    uint64_t turn_ = 0;
};

/// Shortens a vector to its first `dimensions` numbers, and gives it length 1 again.
/// Returns false if it has no direction.
bool shorten_and_normalize(std::vector<float>& vector, size_t dimensions);

}  // namespace snapllm
