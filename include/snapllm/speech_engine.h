/**
 * @file speech_engine.h
 * @brief Speech to text and text to speech on this computer
 *
 * Uses the mtmd library of llama.cpp. It can run more models; only those that were tried
 * with SnapLLM are accepted: Qwen3-ASR for listening, Soprano and Qwen3-TTS for speaking.
 */

#pragma once

#include "snapllm/gpu_offload.h"
#include "snapllm/audio_request.h"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace snapllm {

enum class SpeechKind { Listens, Speaks };

class SpeechEngine {
public:
    static constexpr double kMaxSeconds = 3600.0;      ///< Of a recording. It is held in memory

    struct Model {
        std::string name;
        SpeechKind kind = SpeechKind::Listens;
        ModelPlacement placement;
    };
    struct Result {
        std::string error;                              ///< Empty on success
        int status = 500;
        size_t input_tokens = 0;
        size_t output_tokens = 0;
        double read_ms = 0.0;
        double write_ms = 0.0;
        bool cut_off = false;                           ///< It would have gone on for too long
    };

    SpeechEngine();
    ~SpeechEngine();
    SpeechEngine(const SpeechEngine&) = delete;
    SpeechEngine& operator=(const SpeechEngine&) = delete;

    /// What the second file of a model says. Nothing if it is for pictures, or cannot be read.
    static std::optional<SpeechKind> kind_of(const std::string& projector_path);

    /// Replaces a model with the same name. Returns why it did not work, or an empty text.
    std::string load(const std::string& name, const std::string& path, const std::string& projector_path,
                     int gpu_layers, int threads);
    /// Waits for the request that uses it. Returns false if there is no such model.
    bool unload(const std::string& name);
    std::vector<Model> models() const;
    std::optional<SpeechKind> find(const std::string& name) const;

    /// `file` is a WAV, MP3 or FLAC file. `on_text` gets the text as it is written, and returns
    /// false to stop, as does `go_on`, which is also asked while nothing is written.
    Result transcribe(const std::string& name, const std::string& file, const TranscriptionRequest& request,
                      const std::function<bool(const std::string&)>& on_text, const std::function<bool()>& go_on,
                      Transcript& transcript);
    Result speak(const std::string& name, const SpeechRequest& request, const std::function<bool()>& go_on,
                 std::vector<int16_t>& samples, int& rate);

private:
    struct Loaded;
    std::shared_ptr<Loaded> get(const std::string& name) const;

    mutable std::mutex mutex_;
    std::map<std::string, std::shared_ptr<Loaded>> models_;
};

}  // namespace snapllm
