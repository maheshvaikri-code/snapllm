/**
 * @file multimodal_bridge.cpp
 * @brief Implementation of multimodal bridge using llama.cpp's mtmd library
 */

#include "snapllm/multimodal_bridge.h"
#include "snapllm/chat_pictures.h"
#include "snapllm/chat_sampling.h"
#include "snapllm/cpu_threads.h"
#include "snapllm/server_limits.h"
#include "snapllm/gpu_offload.h"

#ifdef SNAPLLM_HAS_MULTIMODAL

#include "llama.h"
#include "mtmd.h"
#include "mtmd-helper.h"

#include <algorithm>
#include <iostream>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <mutex>

// A small file can unpack to gigabytes, so the decoder only gets the memory that the size of the picture explains
namespace {
thread_local size_t most_picture_memory = 0;  ///< In one piece
void* picture_malloc(size_t size) { return size <= most_picture_memory ? std::malloc(size) : nullptr; }
void* picture_realloc(void* old, size_t size) { return size <= most_picture_memory ? std::realloc(old, size) : nullptr; }
}  // namespace

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#define STBI_MALLOC(size) picture_malloc(size)
#define STBI_REALLOC(old, size) picture_realloc(old, size)
#define STBI_FREE(old) std::free(old)
#include "stb_image.h"

namespace snapllm {

/// Of all pictures of a request. They are held in memory at the same time
constexpr int64_t kMaximumPixels = 64 * 1000 * 1000;
/// Each part of a JPEG file goes through the whole picture. Cameras and programs write about 10
constexpr int kMaximumJpegScans = 100;

struct MultimodalBridge::Impl {
    llama_model* model = nullptr;
    llama_context* ctx = nullptr;
    mtmd_context* mtmd_ctx = nullptr;

    MultimodalConfig config;
    bool has_vision = false;
    bool has_audio = false;
    std::mutex mutex;

    // Guarded separately from `mutex`, which is held for a whole generation,
    // so listing models never blocks behind inference.
    std::mutex identity_mutex;
    std::string model_name;
    ModelPlacement placement;

    ~Impl() {
        unload();
    }

    void unload() {
        {
            std::lock_guard<std::mutex> identity_lock(identity_mutex);
            model_name.clear();
            placement = {};
        }
        if (mtmd_ctx) {
            mtmd_free(mtmd_ctx);
            mtmd_ctx = nullptr;
        }
        if (ctx) {
            llama_free(ctx);
            ctx = nullptr;
        }
        if (model) {
            llama_model_free(model);
            model = nullptr;
        }
        has_vision = false;
        has_audio = false;
    }
};

MultimodalBridge::MultimodalBridge() : impl_(std::make_unique<Impl>()) {}

MultimodalBridge::~MultimodalBridge() = default;

bool MultimodalBridge::load_model(const MultimodalConfig& config) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    // Unload existing model
    impl_->unload();
    impl_->config = config;

    std::cout << "[MultimodalBridge] Loading multimodal model..." << std::endl;
    std::cout << "[MultimodalBridge] Model: " << config.model_path << std::endl;
    std::cout << "[MultimodalBridge] MMProj: " << config.mmproj_path << std::endl;

    // Initialize llama backend
    llama_backend_init();

    // Load the main LLM model
    llama_model_params model_params = llama_model_default_params();
    const bool automatic = config.n_gpu_layers < 0;
    model_params.n_gpu_layers = automatic
        ? automatic_gpu_layers(config.model_path, config.mmproj_path, config.vram_budget_left_mb) : config.n_gpu_layers;

    std::cout << "[MultimodalBridge] Loading LLM with n_gpu_layers=" << model_params.n_gpu_layers << std::endl;

    impl_->model = llama_model_load_from_file(config.model_path.c_str(), model_params);
    if (!impl_->model) {
        std::cerr << "[MultimodalBridge] Failed to load model: " << config.model_path << std::endl;
        return false;
    }

    std::cout << "[MultimodalBridge] LLM model loaded successfully" << std::endl;

    // Create llama context
    llama_context_params ctx_params = llama_context_default_params();
    ctx_params.n_ctx = config.ctx_size;
    ctx_params.n_threads = inference_threads(config.n_threads);
    ctx_params.n_threads_batch = inference_threads(config.n_threads);

    impl_->ctx = init_context_with_precision(
        impl_->model, ctx_params, config.cache_precision);
    if (!impl_->ctx) {
        std::cerr << "[MultimodalBridge] Failed to create llama context" << std::endl;
        impl_->unload();
        return false;
    }

    std::cout << "[MultimodalBridge] LLM context created" << std::endl;

    // Initialize mtmd (multimodal) context
    mtmd_context_params mtmd_params = mtmd_context_params_default();
    mtmd_params.use_gpu = config.use_gpu && !(automatic && model_params.n_gpu_layers == 0);
    mtmd_params.media_marker = kPictureMark;
    mtmd_params.n_threads = inference_threads(config.n_threads);

    std::cout << "[MultimodalBridge] Initializing mtmd context..." << std::endl;

    impl_->mtmd_ctx = mtmd_init_from_file(
        config.mmproj_path.c_str(),
        impl_->model,
        mtmd_params
    );

    std::cout << "[MultimodalBridge] mtmd_init_from_file returned" << std::endl;

    if (!impl_->mtmd_ctx) {
        std::cerr << "[MultimodalBridge] Failed to load multimodal projector: " << config.mmproj_path << std::endl;
        impl_->unload();
        return false;
    }

    std::cout << "[MultimodalBridge] Multimodal projector loaded" << std::endl;

    // Check capabilities - with null checks
    if (impl_->mtmd_ctx) {
        impl_->has_vision = mtmd_support_vision(impl_->mtmd_ctx);
        impl_->has_audio = mtmd_support_audio(impl_->mtmd_ctx);
    }

    std::cout << "[MultimodalBridge] Vision support: " << (impl_->has_vision ? "yes" : "no") << std::endl;
    std::cout << "[MultimodalBridge] Audio support: " << (impl_->has_audio ? "yes" : "no") << std::endl;

    const std::string registered_name =
        config.model_name.empty() ? get_model_info() : config.model_name;
    {
        std::lock_guard<std::mutex> identity_lock(impl_->identity_mutex);
        impl_->model_name = registered_name;
        impl_->placement = placement_of(impl_->model, model_params.n_gpu_layers);
        impl_->placement.companion_on_gpu = mtmd_params.use_gpu && llama_supports_gpu_offload();
    }

    return true;
}

bool MultimodalBridge::is_loaded() const {
    return impl_->model != nullptr && impl_->ctx != nullptr && impl_->mtmd_ctx != nullptr;
}

void MultimodalBridge::unload() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->unload();
}

bool MultimodalBridge::supports_vision() const {
    return impl_->has_vision;
}

bool MultimodalBridge::supports_audio() const {
    return impl_->has_audio;
}

std::string MultimodalBridge::get_model_info() const {
    if (!impl_->model) return "No model loaded";

    char buf[256];
    llama_model_desc(impl_->model, buf, sizeof(buf));
    return buf;
}

std::string MultimodalBridge::get_model_name() const {
    std::lock_guard<std::mutex> identity_lock(impl_->identity_mutex);
    return impl_->model_name;
}

ModelPlacement MultimodalBridge::placement() const {
    std::lock_guard<std::mutex> identity_lock(impl_->identity_mutex);
    return impl_->placement;
}

namespace {

using Clock = std::chrono::steady_clock;
using Bitmaps = std::vector<mtmd::bitmap_ptr>;

double ms_since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

/// Counts a few too many if other data of the file looks like it.
int count_scans(std::string_view jpeg) {
    int scans = 0;
    for (size_t at = 0; (at = jpeg.find("\xFF\xDA", at)) != std::string_view::npos; at += 2) ++scans;
    return scans;
}

/// Decodes the pictures of a chat, in their order. Returns why it did not work, or an empty text.
std::string decode_pictures(const std::vector<ChatMessageData>& messages, Bitmaps& bitmaps) {
    int64_t pixels = 0;
    for (const auto& message : messages) {
        for (const auto& picture : message.pictures) {
            const auto* bytes = reinterpret_cast<const stbi_uc*>(picture->bytes.data());
            const int size = static_cast<int>(picture->bytes.size());
            int width = 0, height = 0, channels = 0;
            most_picture_memory = size_t{1} << 20;
            if (!stbi_info_from_memory(bytes, size, &width, &height, &channels)) {
                return picture->type == "image/webp" ? "Models on this computer cannot read WebP. Send a PNG or JPEG file"
                                                     : "A picture is damaged, or not a PNG, JPEG or GIF file";
            }
            pixels += static_cast<int64_t>(width) * height;
            if (!limits::is_valid_decoded_image_dimensions(width, height) || pixels > kMaximumPixels) {
                return "The pictures are too large. One can have up to 4096 x 4096 pixels, and all together 64 million";
            }
            if (picture->type == "image/jpeg" && count_scans(picture->bytes) > kMaximumJpegScans) {
                return "A JPEG file has too many parts. Save it again as a normal JPEG or PNG file";
            }
            // Up to 8 bytes for a pixel. The decoder doubles its memory when it is not enough
            const size_t unpacked = (static_cast<size_t>(width) * 8 + 8) * static_cast<size_t>(height);
            most_picture_memory += 2 * std::max(unpacked, picture->bytes.size());
            const std::unique_ptr<stbi_uc, void (*)(void*)> rgb(
                stbi_load_from_memory(bytes, size, &width, &height, &channels, 3), stbi_image_free);
            if (!rgb) return "A picture is damaged";
            bitmaps.emplace_back(mtmd_bitmap_init(static_cast<uint32_t>(width), static_cast<uint32_t>(height), rgb.get()));
            if (!bitmaps.back()) return "There is not enough memory for the pictures";
        }
    }
    return {};
}

}  // namespace

void MultimodalBridge::chat(const std::string& name, const std::vector<ChatMessageData>& messages,
                            const TokenCallback& callback, const ChatOptions& options, ChatStats& stats,
                            const std::function<bool()>& wanted) {
    const auto fail = [&](int status, const std::string& reason) {
        stats.error = reason;
        stats.error_status = status;
        callback("", -1, true);
    };
    const auto left = [&] { return wanted && !wanted(); };
    const auto stop = [&] { fail(499, "The client has gone"); };

    const std::lock_guard<std::mutex> lock(impl_->mutex);
    if (left()) return stop();  // While others were answered
    const auto start = Clock::now();
    if (!is_loaded() || get_model_name() != name) return fail(503, "The model '" + name + "' is not loaded");
    if (!impl_->has_vision && count_pictures(messages) > 0) return fail(400, "The model '" + name + "' cannot see pictures");
    Bitmaps bitmaps;  // Of one request at a time, since they need much memory
    if (const auto problem = decode_pictures(messages, bitmaps); !problem.empty()) return fail(400, problem);
    llama_context* context = impl_->ctx;
    const llama_vocab* vocab = llama_model_get_vocab(impl_->model);

    // The oldest messages have to go if there is no room for a reply
    const size_t capacity = llama_n_ctx(context);
    const size_t room = std::min<size_t>(static_cast<size_t>(std::max(options.max_tokens, 1)), capacity / 4);
    std::vector<ChatMessageData> view = messages;
    size_t first_picture = 0;
    mtmd::input_chunks_ptr chunks;
    while (true) {
        if (left()) return stop();
        chunks.reset(mtmd_input_chunks_init());
        const std::string text = chat_text(impl_->model, view, options.no_think);
        mtmd_input_text input{};
        input.text = text.c_str();
        input.text_len = text.size();
        input.add_special = true;
        input.parse_special = true;
        std::vector<const mtmd_bitmap*> used;
        for (size_t i = first_picture; i < bitmaps.size(); ++i) used.push_back(bitmaps[i].get());
        if (!chunks || mtmd_tokenize(impl_->mtmd_ctx, chunks.get(), &input, used.data(), used.size()) != 0) {
            return fail(400, "The model could not read the pictures");
        }
        stats.prompt_tokens = mtmd_helper_get_n_tokens(chunks.get());
        if (stats.prompt_tokens + room <= capacity) break;
        const auto droppable = [](const ChatMessageData& message) { return message.role != "system" && message.role != "developer"; };
        // Several at once, by a low guess of their tokens: preparing the pictures again takes long
        const size_t too_many = stats.prompt_tokens + room - capacity;
        for (size_t dropped = 0; dropped < too_many;) {
            const auto oldest = std::find_if(view.begin(), view.end(), droppable);
            if (oldest == view.end() || std::find_if(oldest + 1, view.end(), droppable) == view.end()) {
                if (dropped > 0) break;  // It may fit now
                return fail(400, "This is too long for the model, which can read " + std::to_string(capacity - room) + " tokens here and got " +
                                     std::to_string(stats.prompt_tokens) + ". Send fewer or smaller pictures, or load it with a larger 'ctx_size'");
            }
            dropped += oldest->content.size() / 6 + oldest->pictures.size() * 64 + 1;
            first_picture += oldest->pictures.size();
            view.erase(oldest);
        }
    }

    const Sampler sampler = make_sampler(vocab, options);
    Sampler grammar;
    if (!options.grammar.empty() && !(grammar = make_grammar(vocab, options.grammar))) {
        return fail(400, "The model cannot write in the required format");
    }
    llama_memory_clear(llama_get_memory(context), true);
    llama_pos position = 0;
    const size_t count = mtmd_input_chunks_size(chunks.get());
    for (size_t i = 0; i < count; ++i) {
        if (left()) return stop();
        if (mtmd_helper_eval_chunk_single(impl_->mtmd_ctx, context, mtmd_input_chunks_get(chunks.get(), i), position, 0,
                                          static_cast<int32_t>(llama_n_batch(context)), i + 1 == count, &position) != 0) {
            return fail(500, "The model could not read the request");
        }
    }
    llama_synchronize(context);
    stats.prefill_ms = ms_since(start);

    const auto writing = Clock::now();
    stats.hit_length_limit = true;
    while (stats.generated_tokens < static_cast<size_t>(std::max(options.max_tokens, 0))) {
        llama_token token = grammar ? sample_with_grammar(sampler.get(), grammar.get(), context, -1)
                                    : llama_sampler_sample(sampler.get(), context, -1);
        if (token < 0) {
            stats.error = "The model found no way to continue in the required format";
            stats.error_status = 500;
            break;
        }
        if (llama_vocab_is_eog(vocab, token)) {
            stats.hit_length_limit = false;
            break;
        }
        char piece[256];
        const int length = llama_token_to_piece(vocab, token, piece, sizeof(piece), 0, true);
        ++stats.generated_tokens;
        if (!callback(std::string(piece, static_cast<size_t>(std::max(length, 0))), token, false)) {
            stats.hit_length_limit = false;
            break;
        }
        if (stats.prompt_tokens + stats.generated_tokens >= capacity) break;
        if (llama_decode(context, llama_batch_get_one(&token, 1)) != 0) {
            stats.error = "The model stopped unexpectedly";
            stats.error_status = 500;
            break;
        }
    }
    stats.generation_ms = ms_since(writing);
    callback("", -1, true);
}

} // namespace snapllm

#else // !SNAPLLM_HAS_MULTIMODAL

// Stub implementation when multimodal is disabled
namespace snapllm {

struct MultimodalBridge::Impl {};

MultimodalBridge::MultimodalBridge() : impl_(std::make_unique<Impl>()) {}
MultimodalBridge::~MultimodalBridge() = default;

bool MultimodalBridge::load_model(const MultimodalConfig&) {
    std::cerr << "[MultimodalBridge] Multimodal support not compiled\n";
    return false;
}

bool MultimodalBridge::is_loaded() const { return false; }
void MultimodalBridge::unload() {}
bool MultimodalBridge::supports_vision() const { return false; }
bool MultimodalBridge::supports_audio() const { return false; }
std::string MultimodalBridge::get_model_info() const { return "Not available"; }

std::string MultimodalBridge::get_model_name() const { return ""; }
ModelPlacement MultimodalBridge::placement() const { return {}; }

void MultimodalBridge::chat(const std::string&, const std::vector<ChatMessageData>&, const TokenCallback& callback,
                            const ChatOptions&, ChatStats& stats, const std::function<bool()>&) {
    stats.error = "This build of SnapLLM has no vision models";
    stats.error_status = 501;
    callback("", -1, true);
}

} // namespace snapllm

#endif // SNAPLLM_HAS_MULTIMODAL
