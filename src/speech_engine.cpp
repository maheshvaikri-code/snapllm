#include "snapllm/speech_engine.h"
#include "snapllm/gpu_offload.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>

#include "gguf.h"

namespace snapllm {

// Also in builds without speech, so that they do not take such a model for one that writes
std::optional<SpeechKind> SpeechEngine::kind_of(const std::string& projector_path) {
    gguf_init_params params{};
    params.no_alloc = true;
    const std::unique_ptr<gguf_context, void (*)(gguf_context*)> file(gguf_init_from_file(projector_path.c_str(), params), gguf_free);
    if (!file) return std::nullopt;
    const auto has = [&](const char* name) {
        const int64_t key = gguf_find_key(file.get(), name);
        return key >= 0 && gguf_get_kv_type(file.get(), key) == GGUF_TYPE_BOOL && gguf_get_val_bool(file.get(), key);
    };
    if (has("clip.has_vision_encoder")) return std::nullopt;
    // Chat models that also hear are loaded as before
    for (const char* name : {"clip.projector_type", "clip.audio.projector_type"}) {
        const int64_t key = gguf_find_key(file.get(), name);
        if (key < 0 || gguf_get_kv_type(file.get(), key) != GGUF_TYPE_STRING) continue;
        const std::string type = gguf_get_val_str(file.get(), key);
        if (type == "ultravox" || type == "qwen2a" || type == "voxtral") return std::nullopt;
    }
    if (has("clip.has_gen_audio_encoder")) return SpeechKind::Speaks;
    return has("clip.has_audio_encoder") ? std::optional<SpeechKind>(SpeechKind::Listens) : std::nullopt;
}

}  // namespace snapllm

#ifdef SNAPLLM_HAS_MULTIMODAL

#include "llama.h"
#include "mtmd-helper.h"
#include "mtmd.h"

namespace snapllm {
namespace {

using Clock = std::chrono::steady_clock;
using Result = SpeechEngine::Result;

struct ModelDeleter { void operator()(llama_model* model) const { llama_model_free(model); } };
struct ContextDeleter { void operator()(llama_context* context) const { llama_free(context); } };
struct SamplerDeleter { void operator()(llama_sampler* sampler) const { llama_sampler_free(sampler); } };
using Sampler = std::unique_ptr<llama_sampler, SamplerDeleter>;

constexpr const char* kTextStart = "<asr_text>";   // Only the models of Qwen3-ASR have it
constexpr uint32_t kSeed = 1;                      // The same text sounds the same

double ms_since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

Result failed(int status, std::string reason) {
    Result result;
    result.status = status;
    result.error = std::move(reason);
    return result;
}

/// Ends early. What was computed until then still counts.
Result stopped(Result result, int status, std::string reason) {
    result.status = status;
    result.error = std::move(reason);
    return result;
}

/// Signs that control the model become normal text.
std::string without_signs(std::string text) {
    for (const char* sign : {"<|", mtmd_default_marker(), kTextStart}) {
        for (size_t at = 0; (at = text.find(sign, at)) != std::string::npos; at += 2) text.insert(at + 1, " ");
    }
    return text;
}

llama_token find_token(const llama_vocab* vocab, const std::string& text) {
    llama_token found[4];
    const int count = llama_tokenize(vocab, text.c_str(), static_cast<int32_t>(text.size()), found, 4, false, true);
    return count == 1 ? found[0] : LLAMA_TOKEN_NULL;
}

std::string piece_of(const llama_vocab* vocab, llama_token token) {
    char text[256];
    const int length = llama_token_to_piece(vocab, token, text, sizeof(text), 0, true);
    return length > 0 ? std::string(text, static_cast<size_t>(length)) : std::string();
}

/// Bytes at the end that belong to a letter which is not complete.
size_t unfinished(const std::string& text) {
    for (size_t back = 1; back <= std::min<size_t>(3, text.size()); ++back) {
        const auto c = static_cast<unsigned char>(text[text.size() - back]);
        if ((c & 0xC0) == 0x80) continue;
        const size_t length = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        return length > back ? back : 0;
    }
    return 0;
}

std::string lower(std::string text) {
    for (char& c : text) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return text;
}

/// Chinese and Japanese have no spaces between sentences.
bool needs_space(const std::string& before, const std::string& after) {
    return !before.empty() && !after.empty() && static_cast<unsigned char>(before.back()) < 0x80 &&
           static_cast<unsigned char>(after.front()) < 0xE0 && after.front() != ' ' && before.back() != ' ';
}

}  // namespace

struct SpeechEngine::Loaded {
    std::mutex busy;                    ///< One request at a time
    std::unique_ptr<llama_model, ModelDeleter> model;
    std::unique_ptr<llama_context, ContextDeleter> context;
    mtmd::context_ptr sound;
    std::unique_ptr<mtmd_helper_gen_audio, mtmd_helper::mtmd_helper_gen_audio_deleter> voice_maker;
    mtmd::bitmap_ptr voice;             ///< Made by the model itself, so that it always sounds the same
    SpeechKind kind = SpeechKind::Listens;
    mtmd_gen_audio_type type = MTMD_GEN_AUDIO_TYPE_NONE;
    ModelPlacement placement;

    const llama_vocab* vocab() const { return llama_model_get_vocab(model.get()); }
    Result transcribe_stretch(const float* samples, size_t count, const TranscriptionRequest& request,
                              const std::function<bool(const std::string&)>& on_text, const std::function<bool()>& go_on,
                              std::string& text, std::string& language);
    Result speak_piece(const std::string& text, const std::string& language, const std::function<bool()>& go_on,
                       std::vector<float>& samples);
};

SpeechEngine::SpeechEngine() = default;
SpeechEngine::~SpeechEngine() = default;

std::string SpeechEngine::load(const std::string& name, const std::string& path, const std::string& projector_path,
                               int gpu_layers, int threads) {
    const auto kind = kind_of(projector_path);
    if (!kind) return "The second file is not one for speech";
    auto loaded = std::make_shared<Loaded>();
    loaded->kind = *kind;
    if (gpu_layers < 0) gpu_layers = automatic_gpu_layers(path, projector_path);

    auto model_params = llama_model_default_params();
    model_params.n_gpu_layers = gpu_layers;
    loaded->model.reset(llama_model_load_from_file(path.c_str(), model_params));
    if (!loaded->model) return "The model file could not be loaded";
    loaded->placement = placement_of(loaded->model.get(), gpu_layers);
    if (*kind == SpeechKind::Listens && find_token(loaded->vocab(), kTextStart) == LLAMA_TOKEN_NULL) {
        return "SnapLLM cannot use this model for speech to text. Use one of Qwen3-ASR";
    }

    auto params = llama_context_default_params();
    const int32_t trained = llama_model_n_ctx_train(loaded->model.get());
    params.n_ctx = static_cast<uint32_t>(std::clamp(trained, 512, 8192));
    params.n_batch = params.n_ubatch = std::min<uint32_t>(params.n_ctx, 2048);
    params.n_threads = params.n_threads_batch = threads;
    params.embeddings = *kind == SpeechKind::Speaks;
    loaded->context.reset(llama_init_from_model(loaded->model.get(), params));
    if (!loaded->context) return "There is not enough memory for this model";

    auto sound_params = mtmd_context_params_default();
    sound_params.use_gpu = loaded->placement.companion_on_gpu = loaded->placement.gpu_layers > 0;
    sound_params.n_threads = threads;
    loaded->sound.reset(mtmd_init_from_file(projector_path.c_str(), loaded->model.get(), sound_params));
    if (!loaded->sound) return "The two files do not fit together";

    if (*kind == SpeechKind::Speaks) {
        const auto info = mtmd_gen_audio_get_info(loaded->sound.get());
        loaded->type = info.type;
        if ((info.type != MTMD_GEN_AUDIO_TYPE_SOPRANO && info.type != MTMD_GEN_AUDIO_TYPE_QWEN3TTS) || info.n_channels != 1) {
            return "SnapLLM cannot use this model for text to speech. Use Soprano or Qwen3-TTS";
        }
        loaded->voice_maker.reset(mtmd_helper_gen_audio_init(loaded->context.get(), loaded->sound.get()));
        if (!loaded->voice_maker) return "The model could not be made ready";
        if (info.type == MTMD_GEN_AUDIO_TYPE_QWEN3TTS && mtmd_support_audio(loaded->sound.get()) &&
            mtmd_get_audio_sample_rate(loaded->sound.get()) == info.sample_rate) {
            // Without an example, it would speak with another voice each time
            std::vector<float> example;
            const auto made = loaded->speak_piece("Good morning. This is how my voice sounds, and it stays like this for every text.",
                                                  "en", [] { return true; }, example);
            if (!made.error.empty()) return "The model could not speak";
            loaded->voice.reset(mtmd_bitmap_init_from_audio(example.size(), example.data()));
        }
    }
    std::shared_ptr<Loaded> before;     // Freed after the lock
    std::lock_guard<std::mutex> lock(mutex_);
    before = std::exchange(models_[name], std::move(loaded));
    return {};
}

bool SpeechEngine::unload(const std::string& name) {
    std::shared_ptr<Loaded> model;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = models_.find(name);
        if (found == models_.end()) return false;
        model = std::move(found->second);
        models_.erase(found);
    }
    const std::lock_guard<std::mutex> wait(model->busy);
    return true;
}

std::shared_ptr<SpeechEngine::Loaded> SpeechEngine::get(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = models_.find(name);
    return found == models_.end() ? nullptr : found->second;
}

std::vector<SpeechEngine::Model> SpeechEngine::models() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Model> list;
    for (const auto& [name, model] : models_) list.push_back({name, model->kind, model->placement});
    return list;
}

std::optional<SpeechKind> SpeechEngine::find(const std::string& name) const {
    const auto model = get(name);
    return model ? std::optional<SpeechKind>(model->kind) : std::nullopt;
}

// ============================================================================
// Speech to text
// ============================================================================

Result SpeechEngine::Loaded::transcribe_stretch(const float* samples, size_t count, const TranscriptionRequest& request,
                                                const std::function<bool(const std::string&)>& on_text,
                                                const std::function<bool()>& go_on, std::string& text, std::string& language) {
    Result result;
    const auto start = Clock::now();
    const std::string wanted = language_name(request.language);
    std::string prompt = "<|im_start|>system\n" + without_signs(request.prompt) + "<|im_end|>\n<|im_start|>user\n" +
                         mtmd_default_marker() + "<|im_end|>\n<|im_start|>assistant\n";
    if (!wanted.empty()) {
        prompt += "language " + wanted + kTextStart;
        prompt[prompt.size() - std::strlen(kTextStart) - wanted.size()] -= 32;  // "German"
    }
    const mtmd::bitmap_ptr recording(mtmd_bitmap_init_from_audio(count, samples));
    const mtmd::input_chunks_ptr chunks(mtmd_input_chunks_init());
    if (!recording || !chunks) return failed(500, "There is not enough memory");
    mtmd_input_text input{};
    input.text = prompt.c_str();
    input.text_len = prompt.size();
    input.add_special = true;
    input.parse_special = true;
    const mtmd_bitmap* recordings[] = {recording.get()};
    if (mtmd_tokenize(sound.get(), chunks.get(), &input, recordings, 1) != 0) return failed(400, "The recording cannot be used");

    // Nobody says more in this time. A model that repeats itself has to end
    const double seconds = static_cast<double>(count) / mtmd_get_audio_sample_rate(sound.get());
    const auto most = static_cast<size_t>(seconds * 15.0) + 48;
    result.input_tokens = mtmd_helper_get_n_tokens(chunks.get());
    if (result.input_tokens + most > llama_n_ctx(context.get())) return failed(400, "'prompt' is too long for this model");

    llama_memory_clear(llama_get_memory(context.get()), true);
    llama_pos position = 0;
    if (mtmd_helper_eval_chunks(sound.get(), context.get(), chunks.get(), 0, 0,
                                static_cast<int32_t>(llama_n_batch(context.get())), true, &position) != 0) {
        return failed(500, "The model could not read the recording");
    }
    result.read_ms = ms_since(start);

    const auto writing = Clock::now();
    const Sampler sampler(llama_sampler_chain_init(llama_sampler_chain_default_params()));
    if (request.temperature > 0.0) {
        llama_sampler_chain_add(sampler.get(), llama_sampler_init_temp(static_cast<float>(request.temperature)));
        llama_sampler_chain_add(sampler.get(), llama_sampler_init_dist(kSeed));
    } else {
        llama_sampler_chain_add(sampler.get(), llama_sampler_init_greedy());
    }
    const llama_token text_start = find_token(vocab(), kTextStart);
    std::string head;                   // "language German", before the text
    bool in_text = !wanted.empty();
    size_t sent = 0;
    language = wanted;
    while (true) {
        if (!go_on()) return stopped(std::move(result), 499, "The client has gone");
        llama_token token = llama_sampler_sample(sampler.get(), context.get(), -1);
        if (llama_vocab_is_eog(vocab(), token)) break;
        if (result.output_tokens++ >= most) {
            result.cut_off = true;
            break;
        }
        if (token == text_start) {
            in_text = true;
        } else if (!in_text) {
            head += piece_of(vocab(), token);
        } else if (!llama_vocab_is_control(vocab(), token)) {
            text += piece_of(vocab(), token);
            const size_t ready = text.size() - unfinished(text);
            if (ready > sent) {
                if (!on_text(text.substr(sent, ready - sent))) return stopped(std::move(result), 499, "The client has gone");
                sent = ready;
            }
        }
        if (llama_decode(context.get(), llama_batch_get_one(&token, 1)) != 0) return stopped(std::move(result), 500, "The model could not go on");
    }
    if (wanted.empty() && head.rfind("language ", 0) == 0) {
        language = lower(head.substr(9));
        language.erase(std::min(language.find_first_of(",\n"), language.size()));
        if (language == "none") language.clear();
    }
    result.write_ms = ms_since(writing);
    return result;
}

Result SpeechEngine::transcribe(const std::string& name, const std::string& file, const TranscriptionRequest& request,
                                const std::function<bool(const std::string&)>& on_text, const std::function<bool()>& go_on,
                                Transcript& transcript) {
    const auto model = get(name);
    if (!model || model->kind != SpeechKind::Listens) return failed(404, "The model '" + name + "' is not loaded");

    // The length is checked first: the library makes room for whatever the file claims
    const auto* bytes = reinterpret_cast<const unsigned char*>(file.data());
    mtmd_helper_media_meta about{};
    if (mtmd_helper_get_media_meta(bytes, file.size(), mtmd_helper_init_opt_default(), &about) != 0 ||
        about.type != MTMD_HELPER_MEDIA_TYPE_AUDIO) {
        return failed(400, "The recording must be a WAV, MP3 or FLAC file");
    }
    if (!(about.duration > 0.0f)) return failed(400, "The recording is empty or damaged");
    if (about.duration > kMaxSeconds) return failed(400, "A recording can have at most 60 minutes. Send it in parts");
    if (about.sample_rate < 4000 || about.sample_rate > 384000) return failed(400, "The sample rate of the recording is not usable");

    const std::lock_guard<std::mutex> lock(model->busy);
    if (!go_on()) return failed(499, "The client has gone");
    std::vector<float> samples;
    {
        const mtmd::bitmap_ptr recording(
            mtmd_helper_bitmap_init_from_buf(model->sound.get(), bytes, file.size(), false, mtmd_helper_init_opt_default()).bitmap);
        if (!recording || !mtmd_bitmap_is_audio(recording.get())) return failed(400, "The recording is damaged");
        samples.resize(mtmd_bitmap_get_n_bytes(recording.get()) / sizeof(float));
        std::memcpy(samples.data(), mtmd_bitmap_get_data(recording.get()), samples.size() * sizeof(float));
    }
    const int rate = mtmd_get_audio_sample_rate(model->sound.get());
    transcript.seconds = static_cast<double>(samples.size()) / rate;

    Result all;
    // Short ones say more precisely when something was said. Long ones have fewer mistakes
    const size_t longest = static_cast<size_t>(rate) * (request.needs_times() ? 10 : 30);
    for (const auto& stretch : split_at_pauses(samples, rate, longest)) {
        std::vector<float> part(samples.begin() + static_cast<std::ptrdiff_t>(stretch.begin),
                                samples.begin() + static_cast<std::ptrdiff_t>(stretch.end));
        if (part.size() < static_cast<size_t>(rate) / 10) continue;
        for (float& sample : part) sample = std::isfinite(sample) ? std::clamp(sample, -1.0f, 1.0f) : 0.0f;
        part.resize(std::max(part.size(), static_cast<size_t>(rate)), 0.0f);
        std::string text;
        std::string language;
        const auto pass_on = [&](const std::string& piece) {
            const bool first = text.size() == piece.size();
            return on_text(first && needs_space(transcript.text, piece) ? " " + piece : piece);
        };
        const Result one = model->transcribe_stretch(part.data(), part.size(), request, pass_on, go_on, text, language);
        all.input_tokens += one.input_tokens;
        all.output_tokens += one.output_tokens;
        all.read_ms += one.read_ms;
        all.write_ms += one.write_ms;
        all.cut_off = all.cut_off || one.cut_off;
        if (!one.error.empty()) {
            all.error = one.error;
            all.status = one.status;
            return all;
        }
        if (text.empty()) continue;
        if (transcript.language.empty()) transcript.language = language;
        if (needs_space(transcript.text, text)) transcript.text += ' ';
        transcript.text += text;
        transcript.parts.push_back({static_cast<double>(stretch.begin) / rate, static_cast<double>(stretch.end) / rate, text});
    }
    return all;
}

// ============================================================================
// Text to speech
// ============================================================================

Result SpeechEngine::Loaded::speak_piece(const std::string& text, const std::string& language,
                                         const std::function<bool()>& go_on, std::vector<float>& samples) {
    Result result;
    const auto start = Clock::now();
    llama_memory_clear(llama_get_memory(context.get()), true);
    auto input = mtmd_helper_gen_audio_inp_default();
    input.prompt = text.c_str();
    input.prompt_len = text.size();
    input.seed = kSeed;
    input.out_type = MTMD_HELPER_GEN_AUDIO_OUTTYPE_PCM;
    input.speaker_ref = voice.get();
    if (type == MTMD_GEN_AUDIO_TYPE_QWEN3TTS) input.lang = language.c_str();
    if (mtmd_helper_gen_audio_set_input(voice_maker.get(), &input) != 0) return failed(400, "The model cannot speak this text");
    result.input_tokens = text.size() / 4 + 1;
    for (int left = 1; left > 0;) {
        if (!go_on()) return stopped(std::move(result), 499, "The client has gone");
        left = mtmd_helper_gen_audio_step_prompt(voice_maker.get(), static_cast<int32_t>(llama_n_batch(context.get())));
        if (left < 0) return failed(500, "The model could not read the text");
    }
    result.read_ms = ms_since(start);

    const auto speaking = Clock::now();
    const Sampler sampler(llama_sampler_chain_init(llama_sampler_chain_default_params()));
    if (type == MTMD_GEN_AUDIO_TYPE_QWEN3TTS) {     // As its authors recommend
        llama_sampler_chain_add(sampler.get(), llama_sampler_init_top_k(50));
        llama_sampler_chain_add(sampler.get(), llama_sampler_init_temp(0.9f));
        llama_sampler_chain_add(sampler.get(), llama_sampler_init_dist(kSeed));
    } else {
        llama_sampler_chain_add(sampler.get(), llama_sampler_init_greedy());
    }
    // About 16 steps for a second. It has to end if the model does not find the end
    const size_t room = llama_n_ctx(context.get()) - static_cast<size_t>(std::max<llama_pos>(0, llama_memory_seq_pos_max(llama_get_memory(context.get()), 0) + 2));
    const size_t most = std::min(room, text.size() * 5 + 80);
    const float* state = llama_get_embeddings_ith(context.get(), -1);
    bool done = false;
    while (!done) {
        if (!go_on()) return stopped(std::move(result), 499, "The client has gone");
        if (result.output_tokens >= most) {
            result.cut_off = true;
            break;
        }
        const llama_token token = llama_sampler_sample(sampler.get(), context.get(), -1);
        const float* next = nullptr;
        if (mtmd_helper_gen_audio_step_gen(voice_maker.get(), token, state, &next, &done) != 0) return stopped(std::move(result), 500, "The model could not go on");
        if (next) state = next;
        ++result.output_tokens;
    }
    int32_t rate = 0;
    const char* data = nullptr;
    size_t length = 0;
    if (mtmd_helper_gen_audio_get_output(voice_maker.get(), &rate, &data, &length, nullptr) != 0) {
        return failed(500, "The model made no sound for this text");
    }
    samples.resize(length / sizeof(float));
    if (!samples.empty()) std::memcpy(samples.data(), data, samples.size() * sizeof(float));
    mtmd_helper_gen_audio_reset(voice_maker.get());
    result.write_ms = ms_since(speaking);
    return result;
}

Result SpeechEngine::speak(const std::string& name, const SpeechRequest& request, const std::function<bool()>& go_on,
                           std::vector<int16_t>& samples, int& rate) {
    const auto model = get(name);
    if (!model || model->kind != SpeechKind::Speaks) return failed(404, "The model '" + name + "' is not loaded");
    if (request.speed != 1.0) return failed(400, "The model '" + name + "' cannot change its speed. Leave out 'speed'");
    if (!request.format.empty() && request.format != "wav" && request.format != "pcm") {
        return failed(400, "Models on this computer only make wav and pcm. Set 'response_format' to one of them");
    }
    const bool english_only = model->type == MTMD_GEN_AUDIO_TYPE_SOPRANO;
    const std::string language = request.language.empty() ? language_code_of(request.input) : request.language;
    if (english_only && language != "en") return failed(400, "The model '" + name + "' only speaks English");
    static constexpr std::string_view kKnown[] = {"zh", "en", "de", "it", "pt", "es", "ja", "ko", "fr", "ru"};
    if (std::find(std::begin(kKnown), std::end(kKnown), language) == std::end(kKnown)) {
        return failed(400, "The model '" + name + "' does not speak '" + language + "'");
    }

    const std::lock_guard<std::mutex> lock(model->busy);
    rate = mtmd_gen_audio_get_info(model->sound.get()).sample_rate;
    Result all;
    for (const auto& piece : split_sentences(without_signs(request.input), english_only ? 250 : 600)) {
        std::vector<float> sound;
        const Result one = model->speak_piece(piece, language, go_on, sound);
        all.input_tokens += one.input_tokens;
        all.output_tokens += one.output_tokens;
        all.read_ms += one.read_ms;
        all.write_ms += one.write_ms;
        all.cut_off = all.cut_off || one.cut_off;
        if (!one.error.empty()) {
            all.error = one.error;
            all.status = one.status;
            return all;
        }
        if (!samples.empty()) samples.resize(samples.size() + static_cast<size_t>(rate) / 8, 0);  // A short pause
        for (const float sample : sound) {
            const float safe = std::isfinite(sample) ? std::clamp(sample, -1.0f, 1.0f) : 0.0f;
            samples.push_back(static_cast<int16_t>(std::lround(safe * 32767.0f)));
        }
    }
    return all;
}

}  // namespace snapllm

#else  // Built without mtmd

namespace snapllm {

struct SpeechEngine::Loaded {};
SpeechEngine::SpeechEngine() = default;
SpeechEngine::~SpeechEngine() = default;
std::string SpeechEngine::load(const std::string&, const std::string&, const std::string&, int, int) {
    return "This build of SnapLLM has no speech";
}
bool SpeechEngine::unload(const std::string&) { return false; }
std::shared_ptr<SpeechEngine::Loaded> SpeechEngine::get(const std::string&) const { return nullptr; }
std::vector<SpeechEngine::Model> SpeechEngine::models() const { return {}; }
std::optional<SpeechKind> SpeechEngine::find(const std::string&) const { return std::nullopt; }
SpeechEngine::Result SpeechEngine::transcribe(const std::string&, const std::string&, const TranscriptionRequest&,
                                              const std::function<bool(const std::string&)>&, const std::function<bool()>&, Transcript&) {
    Result result;
    result.error = "This build of SnapLLM has no speech";
    result.status = 501;
    return result;
}
SpeechEngine::Result SpeechEngine::speak(const std::string&, const SpeechRequest&, const std::function<bool()>&,
                                         std::vector<int16_t>&, int&) {
    Result result;
    result.error = "This build of SnapLLM has no speech";
    result.status = 501;
    return result;
}

}  // namespace snapllm

#endif
