#include "snapllm/embedding_engine.h"

#include "snapllm/chat_session.h"
#include "snapllm/cpu_threads.h"
#include "snapllm/vpid_bridge.h"

#include "llama.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <sstream>
#include <utility>

namespace snapllm {
namespace {

constexpr size_t kTextsPerStep = 64;
/// More is not faster, and other requests would wait longer. One text may be longer.
constexpr size_t kTokensPerStep = 2048;
/// Memory for a step. The smallest that fits the longest text is used.
constexpr size_t kCapacities[] = {2048, 8192, 32768};
constexpr size_t kPieceTokens = 512;
/// Texts that have to be computed in one piece need much memory for it.
constexpr size_t kLongestPiece = 8192;

std::string metadata(const llama_model* model, const std::string& field) {
    char text[128];
    if (llama_model_meta_val_str(model, "general.architecture", text, sizeof(text)) < 0) return {};
    const std::string key = std::string(text) + "." + field;
    return llama_model_meta_val_str(model, key.c_str(), text, sizeof(text)) < 0 ? std::string() : text;
}

/// Whether a long text can be computed bit by bit: each word only looks back, and the
/// last one stands for the text.
bool reads_in_pieces(const llama_model* model) {
    return metadata(model, "pooling_type") == std::to_string(LLAMA_POOLING_TYPE_LAST) &&
           metadata(model, "attention.causal") != "false" && !llama_model_has_encoder(model);
}

struct Batch {
    explicit Batch(size_t size) : tokens(llama_batch_init(static_cast<int32_t>(size), 0, 1)) {}
    ~Batch() { llama_batch_free(tokens); }
    Batch(const Batch&) = delete;
    Batch& operator=(const Batch&) = delete;

    void add(int32_t token, size_t position, size_t sequence) {
        const int32_t i = tokens.n_tokens++;
        tokens.token[i] = token;
        tokens.pos[i] = static_cast<llama_pos>(position);
        tokens.n_seq_id[i] = 1;
        tokens.seq_id[i][0] = static_cast<llama_seq_id>(sequence);
        tokens.logits[i] = 1;
    }

    llama_batch tokens;
};

}  // namespace

ModelPurpose model_purpose(const llama_model* model) {
    const std::string pooling = metadata(model, "pooling_type");
    if (pooling == std::to_string(LLAMA_POOLING_TYPE_RANK)) return ModelPurpose::Ranking;
    // Models that read in both directions cannot write, also if the file says no more
    return (!pooling.empty() && pooling != std::to_string(LLAMA_POOLING_TYPE_NONE)) ||
           metadata(model, "attention.causal") == "false"
        ? ModelPurpose::Embeddings : ModelPurpose::Text;
}

bool shorten_and_normalize(std::vector<float>& vector, size_t dimensions) {
    if (dimensions > 0 && dimensions < vector.size()) vector.resize(dimensions);
    double sum = 0.0;
    for (const float value : vector) sum += static_cast<double>(value) * value;
    const double length = std::sqrt(sum);
    if (!std::isfinite(length) || length <= 0.0) return false;
    for (float& value : vector) value = static_cast<float>(value / length);
    return true;
}

size_t EmbeddingEngine::longest_text(const llama_model* model) {
    const int32_t trained = llama_model_n_ctx_train(model);
    const size_t most = reads_in_pieces(model) ? kCapacities[std::size(kCapacities) - 1] : kLongestPiece;
    return trained > 0 ? std::min(static_cast<size_t>(trained), most) : most;
}

std::shared_ptr<EmbeddingEngine> EmbeddingEngine::create(
    llama_model* model, std::shared_ptr<void> lease, size_t text_size) {
    size_t capacity = 0;
    for (const size_t candidate : kCapacities) {
        capacity = candidate;
        if (candidate >= text_size) break;
    }
    llama_context_params params = llama_context_default_params();
    params.n_ctx = static_cast<uint32_t>(capacity);
    params.n_batch = static_cast<uint32_t>(reads_in_pieces(model) ? kPieceTokens : capacity);
    params.n_ubatch = params.n_batch;
    params.n_seq_max = static_cast<uint32_t>(kTextsPerStep);
    params.kv_unified = true;      // The texts share all of the memory
    params.n_threads = inference_threads(8);
    params.n_threads_batch = inference_threads(8);
    params.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_AUTO;
    params.embeddings = true;
    if (metadata(model, "pooling_type").empty()) params.pooling_type = LLAMA_POOLING_TYPE_MEAN;
    llama_context* context = llama_init_from_model(model, params);
    if (!context) return nullptr;
    return std::shared_ptr<EmbeddingEngine>(new EmbeddingEngine(context, std::move(lease), capacity));
}

EmbeddingEngine::EmbeddingEngine(llama_context* context, std::shared_ptr<void> lease, size_t capacity)
    : context_(context), lease_(std::move(lease)), capacity_(capacity) {}

EmbeddingEngine::~EmbeddingEngine() {
    llama_free(context_);          // Before the lease ends
}

bool EmbeddingEngine::run(const std::vector<std::vector<int32_t>>& texts,
                          const std::function<bool()>& keep_going,
                          std::vector<std::vector<float>>& vectors, std::string& error) {
    vectors.assign(texts.size(), {});
    for (size_t begin = 0; begin < texts.size();) {
        if (!keep_going()) return false;
        size_t end = begin;
        for (size_t tokens = 0; end < texts.size() && end - begin < kTextsPerStep; ++end) {
            tokens += texts[end].size();
            if (tokens > (end == begin ? capacity_ : kTokensPerStep)) break;
        }
        if (end == begin) {
            error = "A text is too long";
            return false;
        }
        std::unique_lock<std::mutex> lock(mutex_);
        const uint64_t ticket = next_ticket_++;
        turn_changed_.wait(lock, [&] { return turn_ == ticket; });
        lock.unlock();
        bool computed = false;
        try {
            computed = compute(texts, begin, end, vectors);
        } catch (const std::exception& reason) {
            std::cerr << "[Embeddings] " << reason.what() << std::endl;
        }
        lock.lock();
        ++turn_;
        lock.unlock();
        turn_changed_.notify_all();
        if (!computed) {
            error = "The model could not compute the embeddings";
            return false;
        }
        begin = end;
    }
    return true;
}

bool EmbeddingEngine::compute(const std::vector<std::vector<int32_t>>& texts, size_t begin, size_t end,
                              std::vector<std::vector<float>>& vectors) {
    if (const auto memory = llama_get_memory(context_)) llama_memory_clear(memory, true);
    const auto width = static_cast<size_t>(llama_model_n_embd_out(llama_get_model(context_)));
    const size_t room = llama_n_batch(context_);
    Batch batch(room);
    std::vector<size_t> complete;  // Texts whose last token is in the batch
    const auto flush = [&] {
        if (batch.tokens.n_tokens == 0) return true;
        if (llama_decode(context_, batch.tokens) != 0) return false;
        for (const size_t text : complete) {
            // Also waits until the result is there
            const float* values = llama_get_embeddings_seq(context_, static_cast<llama_seq_id>(text - begin));
            if (!values) return false;
            vectors[text].assign(values, values + width);
        }
        complete.clear();
        batch.tokens.n_tokens = 0;
        return true;
    };
    for (size_t text = begin; text < end; ++text) {
        const auto& tokens = texts[text];
        for (size_t i = 0; i < tokens.size(); ++i) {
            if (static_cast<size_t>(batch.tokens.n_tokens) == room && !flush()) return false;
            batch.add(tokens[i], i, text - begin);
        }
        complete.push_back(text);
    }
    return flush();
}

// =============================================================================
// VPIDBridge
// =============================================================================

ModelPurpose VPIDBridge::purpose_of(const std::string& model_name) const {
    std::lock_guard<std::mutex> lock(models_mutex_);
    const auto model = loaded_models_.find(model_name);
    return model == loaded_models_.end() ? ModelPurpose::Text : model_purpose(model->second);
}

std::shared_ptr<EmbeddingEngine> VPIDBridge::embedding_engine(const std::string& model_name, size_t text_size) {
    // One at a time, so that two requests do not both make an engine
    std::lock_guard<std::mutex> creating(embedding_creation_mutex_);
    std::shared_ptr<EmbeddingEngine> smaller;
    {
        std::lock_guard<std::mutex> lock(embedding_engines_mutex_);
        const auto found = embedding_engines_.find(model_name);
        if (found != embedding_engines_.end()) {
            if (found->second->text_size() >= text_size) return found->second;
            smaller = std::move(found->second);
            embedding_engines_.erase(found);
        }
    }
    smaller.reset();               // Frees its memory first, unless it is still in use
    llama_model* model = nullptr;
    std::shared_ptr<void> lease;
    {
        std::lock_guard<std::mutex> lock(models_mutex_);
        const auto loaded = loaded_models_.find(model_name);
        if (loaded == loaded_models_.end()) return nullptr;
        model = loaded->second;
        lease = context_lifetimes_.acquire(model_name);
    }
    auto engine = EmbeddingEngine::create(model, std::move(lease), text_size);
    if (!engine) return nullptr;
    std::shared_ptr<EmbeddingEngine> discarded;  // Freed after unlocking
    std::lock_guard<std::mutex> lock(embedding_engines_mutex_);
    // Seldom more than one or two are loaded; starting again is quick
    if (embedding_engines_.size() >= kMaxEmbeddingEngines) {
        discarded = std::move(embedding_engines_.begin()->second);
        embedding_engines_.erase(embedding_engines_.begin());
    }
    embedding_engines_[model_name] = engine;
    return engine;
}

void VPIDBridge::embed(const std::string& model_name, const std::vector<std::string>& texts,
                       size_t dimensions, const std::function<bool()>& keep_going,
                       std::vector<std::vector<float>>& vectors, ChatStats& stats) {
    ChatSlot slot(*this, model_name);
    const auto start = std::chrono::steady_clock::now();
    const auto fail = [&](int status, const std::string& error) {
        stats.error = error;
        stats.error_status = status;
        vectors.clear();
    };
    std::string hash;
    const llama_model* model = find_model(model_name, hash);
    if (!model) return fail(503, "The model '" + model_name + "' is not loaded");
    {
        std::lock_guard<std::mutex> lock(models_mutex_);
        model_access_times_[model_name] = std::chrono::steady_clock::now();
    }
    if (model_purpose(model) != ModelPurpose::Embeddings) {
        return fail(422, "The model '" + model_name + "' does not make embeddings");
    }
    const auto width = static_cast<size_t>(llama_model_n_embd_out(model));
    if (dimensions > width) {
        return fail(400, "'dimensions' is at most " + std::to_string(width) + " for this model");
    }

    const size_t limit = EmbeddingEngine::longest_text(model);
    std::vector<std::vector<int32_t>> tokens;
    tokens.reserve(texts.size());
    size_t longest = 0;
    size_t total = 0;
    for (size_t i = 0; i < texts.size(); ++i) {
        // Text is never treated as markup of the model
        tokens.push_back(tokenize_text(model, texts[i]));
        const size_t size = tokens.back().size();
        const std::string which = texts.size() > 1 ? "Text " + std::to_string(i + 1) : "The text";
        if (size == 0) return fail(400, which + " has nothing that the model can read");
        if (size > limit) {
            return fail(400, which + " is too long: it has " + std::to_string(size) + " tokens, and '" + model_name +
                                 "' reads at most " + std::to_string(limit) + ". Split it into smaller parts.");
        }
        longest = std::max(longest, size);
        total += size;
    }

    const auto engine = embedding_engine(model_name, longest);
    if (!engine) return fail(503, "Not enough memory to compute embeddings");
    stats.prompt_tokens = total;   // They also count if the request is cancelled
    std::string error;
    if (!engine->run(tokens, keep_going, vectors, error)) {
        return fail(error.empty() ? 499 : 500, error.empty() ? "The request was cancelled" : error);
    }
    for (auto& vector : vectors) {
        if (!shorten_and_normalize(vector, dimensions)) return fail(500, "The model returned an empty embedding");
    }
    stats.prefill_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::ostringstream line;       // In one piece, because several requests may write at once
    line << "[Embeddings] " << texts.size() << " texts with " << total << " tokens in " << stats.prefill_ms << " ms\n";
    std::cout << line.str() << std::flush;
}

}  // namespace snapllm
