/**
 * @file audio_request.h
 * @brief What /v1/audio/transcriptions and /v1/audio/speech receive and return, as in the OpenAI API
 *
 * Works without a model and without HTTP.
 */

#pragma once

#include "nlohmann/json.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace snapllm {

/// A part of a transcript with its place in the recording, in seconds.
struct SpokenPart {
    double start = 0.0;
    double end = 0.0;
    std::string text;
};

struct Transcript {
    std::string text;
    std::string language;               ///< In English, such as "german", or empty if unknown
    double seconds = 0.0;               ///< Length of the recording, 0 if unknown
    std::vector<SpokenPart> parts;
};

struct TranscriptionRequest {
    enum class Format { Json, Text, Srt, Vtt, VerboseJson };
    std::string model;
    std::string language;               ///< ISO 639-1 code such as "de", or empty
    std::string prompt;                 ///< Names and words that can occur
    Format format = Format::Json;
    double temperature = 0.0;
    bool stream = false;

    bool needs_times() const { return format == Format::Srt || format == Format::Vtt || format == Format::VerboseJson; }
};

/// The text fields of the form. Returns false and explains why if one cannot be used.
bool read_transcription_request(const std::vector<std::pair<std::string, std::string>>& fields,
                                TranscriptionRequest& request, std::string& error);
const char* content_type_of(TranscriptionRequest::Format format);
std::string transcription_reply(const Transcript& transcript, TranscriptionRequest::Format format,
                                size_t input_tokens, size_t output_tokens);
/// Reads the reply of another server to `json` or `verbose_json`.
bool read_transcription_reply(const std::string& reply, bool needs_times, Transcript& transcript,
                              size_t& input_tokens, size_t& output_tokens, std::string& error);

struct SpeechRequest {
    static constexpr size_t kMaxBytes = 4096 * 4;   ///< 4096 characters
    std::string model;
    std::string input;
    std::string voice;
    std::string language;               ///< Not in the OpenAI API. ISO 639-1 code, or empty
    std::string instructions;
    std::string format;                 ///< Empty if the client leaves it to the server
    double speed = 1.0;
};
bool read_speech_request(const nlohmann::json& body, SpeechRequest& request, std::string& error);

/// The media type of a sound from another server, or empty if it is something else.
std::string sound_type(std::string_view content_type);

/// "german" for "de", or empty for languages that are not known here.
std::string language_name(std::string_view code);
/// A guess from the letters. Those that several languages share count as English.
std::string language_code_of(std::string_view text);

/// Mono samples as a WAV file.
std::string wav_file(const std::vector<int16_t>& samples, int rate);
/// Little endian, as in a WAV file but without its header.
std::string pcm_bytes(const std::vector<int16_t>& samples);

struct Stretch {
    size_t begin = 0;
    size_t end = 0;
};
/// Cuts a recording into stretches of at most `longest` samples, at quiet moments if there are
/// some. Leaves out stretches that are silent, for which models invent text.
std::vector<Stretch> split_at_pauses(const std::vector<float>& samples, int rate, size_t longest);

/// Cuts a text into pieces of at most `longest` bytes, after sentences if possible, else between words.
std::vector<std::string> split_sentences(const std::string& text, size_t longest);

}  // namespace snapllm
