#include "snapllm/audio_request.h"

#include "snapllm/json_input.h"
#include "snapllm/server_limits.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <locale>
#include <sstream>

namespace snapllm {
namespace {

using nlohmann::json;
using Format = TranscriptionRequest::Format;

constexpr std::pair<std::string_view, Format> kFormats[] = {
    {"json", Format::Json}, {"text", Format::Text}, {"srt", Format::Srt}, {"vtt", Format::Vtt},
    {"verbose_json", Format::VerboseJson}};

constexpr std::pair<std::string_view, std::string_view> kLanguages[] = {
    {"zh", "chinese"}, {"en", "english"}, {"yue", "cantonese"}, {"ar", "arabic"}, {"de", "german"}, {"fr", "french"},
    {"es", "spanish"}, {"pt", "portuguese"}, {"id", "indonesian"}, {"it", "italian"}, {"ko", "korean"}, {"ru", "russian"},
    {"th", "thai"}, {"vi", "vietnamese"}, {"ja", "japanese"}, {"tr", "turkish"}, {"hi", "hindi"}, {"ms", "malay"},
    {"nl", "dutch"}, {"sv", "swedish"}, {"da", "danish"}, {"fi", "finnish"}, {"pl", "polish"}, {"cs", "czech"},
    {"tl", "filipino"}, {"fa", "persian"}, {"el", "greek"}, {"ro", "romanian"}, {"hu", "hungarian"}, {"mk", "macedonian"}};

std::string dump(const json& value) { return value.dump(-1, ' ', false, json::error_handler_t::replace); }

/// 00:01:02,500
std::string clock(double seconds, char point) {
    const auto all = static_cast<long long>(std::llround(std::max(0.0, seconds) * 1000.0));
    char text[40];
    std::snprintf(text, sizeof(text), "%02lld:%02lld:%02lld%c%03lld", all / 3600000, all / 60000 % 60, all / 1000 % 60, point, all % 1000);
    return text;
}

/// A blank line would end the subtitle.
std::string one_line(const std::string& text) {
    std::string line;
    for (const char c : text) {
        const bool space = c == '\n' || c == '\r' || c == ' ' || c == '\t';
        if (!space) line += c;
        else if (!line.empty() && line.back() != ' ') line += ' ';
    }
    while (!line.empty() && line.back() == ' ') line.pop_back();
    // In subtitles for the web, "-->" separates times
    for (size_t at; (at = line.find("-->")) != std::string::npos;) line.replace(at, 3, "->");
    return line;
}

std::optional<double> read_number(const std::string& text) {
    std::istringstream input(text);
    input.imbue(std::locale::classic());
    double value = 0.0;
    if (!(input >> value) || input.peek() != std::istringstream::traits_type::eof() || !std::isfinite(value)) return std::nullopt;
    return value;
}

bool is_code(const std::string& text) {
    return text.size() >= 2 && text.size() <= 3 &&
           std::all_of(text.begin(), text.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

size_t read_count(const json& usage, const char* name) {
    const auto field = usage.find(name);
    return field != usage.end() && field->is_number_unsigned() ? static_cast<size_t>(std::min<uint64_t>(field->get<uint64_t>(), 1u << 30)) : 0;
}

double read_time(const json& object, const char* name) {
    const auto field = object.find(name);
    if (field == object.end() || !field->is_number()) return 0.0;
    const double value = field->get<double>();
    return std::isfinite(value) ? std::clamp(value, 0.0, 1e7) : 0.0;
}

}  // namespace

// ============================================================================
// Transcriptions
// ============================================================================

bool read_transcription_request(const std::vector<std::pair<std::string, std::string>>& fields,
                                TranscriptionRequest& request, std::string& error) {
    const auto fail = [&](const std::string& text) {
        error = text;
        return false;
    };
    for (const auto& [name, value] : fields) {
        if (value.size() > 16384 || (name == "model" && value.size() > limits::kMaximumStringBytes)) {
            return fail("'" + name.substr(0, 100) + "' is too long");
        }
        if (name == "model") {
            request.model = value;
        } else if (name == "language" || name == "languages[]" || name == "languages") {
            if (value.empty() || !request.language.empty()) continue;  // The first one is the most likely
            if (!is_code(value)) return fail("'language' must be a code such as 'en'");
            request.language = value;
        } else if (name == "prompt") {
            request.prompt = value;
        } else if (name == "keywords[]" || name == "keywords") {
            request.prompt += (request.prompt.empty() ? "" : ", ") + value;
            if (request.prompt.size() > 16384) return fail("The keywords are too long together");
        } else if (name == "response_format") {
            const auto format = std::find_if(std::begin(kFormats), std::end(kFormats), [&, wanted = std::string_view(value)](const auto& known) {
                return known.first == wanted;
            });
            if (format == std::end(kFormats)) return fail("'response_format' must be json, text, srt, vtt or verbose_json");
            request.format = format->second;
        } else if (name == "temperature") {
            const auto number = read_number(value);
            if (!number || *number < 0.0 || *number > 1.0) return fail("'temperature' must be a number from 0 to 1");
            request.temperature = *number;
        } else if (name == "stream") {
            if (value != "true" && value != "false" && value != "True" && value != "False") return fail("'stream' must be true or false");
            request.stream = value == "true" || value == "True";
        } else if (name == "timestamp_granularities[]" || name == "timestamp_granularities") {
            if (value == "word") return fail("Times of single words are not available. Use 'segment'");
        } else if (name == "file") {
            return fail("'file' must be a file, not a text");
        }
        // Others, such as chunking_strategy, only tune how OpenAI does it
    }
    if (request.model.empty()) return fail("'model' is required");
    if (request.stream && request.format != Format::Json && request.format != Format::Text) {
        return fail("'stream' needs the 'response_format' json or text");
    }
    return true;
}

const char* content_type_of(Format format) {
    switch (format) {
        case Format::Text: return "text/plain; charset=utf-8";
        case Format::Srt: return "application/x-subrip; charset=utf-8";
        case Format::Vtt: return "text/vtt; charset=utf-8";
        default: return "application/json";
    }
}

std::string transcription_reply(const Transcript& transcript, Format format, size_t input_tokens, size_t output_tokens) {
    if (format == Format::Text) return transcript.text + "\n";
    if (format == Format::Srt || format == Format::Vtt) {
        const bool web = format == Format::Vtt;
        std::string text = web ? "WEBVTT\n\n" : "";
        size_t number = 0;
        for (const auto& part : transcript.parts) {
            const std::string line = one_line(part.text);
            if (line.empty()) continue;
            if (!web) text += std::to_string(++number) + "\n";
            text += clock(part.start, web ? '.' : ',') + " --> " + clock(part.end, web ? '.' : ',') + "\n" + line + "\n\n";
        }
        return text;
    }
    json reply = {{"text", transcript.text}};
    if (format == Format::VerboseJson) {
        reply["task"] = "transcribe";
        reply["language"] = transcript.language;
        reply["duration"] = transcript.seconds;
        reply["segments"] = json::array();
        for (const auto& part : transcript.parts) {
            reply["segments"].push_back({{"id", reply["segments"].size()}, {"start", part.start}, {"end", part.end}, {"text", part.text}});
        }
        reply["usage"] = {{"type", "duration"}, {"seconds", static_cast<int64_t>(std::ceil(transcript.seconds))}};
    } else {
        reply["usage"] = {{"type", "tokens"}, {"input_tokens", input_tokens}, {"output_tokens", output_tokens},
                          {"total_tokens", input_tokens + output_tokens}};
    }
    return dump(reply);
}

bool read_transcription_reply(const std::string& text, bool needs_times, Transcript& transcript,
                              size_t& input_tokens, size_t& output_tokens, std::string& error) {
    const json reply = parse_json_input(text);
    if (!reply.is_object() || !reply.contains("text") || !reply["text"].is_string()) {
        error = "sent something that is not a transcript";
        return false;
    }
    transcript.text = reply["text"].get<std::string>();
    if (reply.contains("language") && reply["language"].is_string()) transcript.language = reply["language"].get<std::string>();
    transcript.seconds = read_time(reply, "duration");
    if (reply.contains("segments") && reply["segments"].is_array()) {
        for (const auto& segment : reply["segments"]) {
            if (!segment.is_object() || !segment.contains("text") || !segment["text"].is_string()) continue;
            transcript.parts.push_back({read_time(segment, "start"), read_time(segment, "end"), segment["text"].get<std::string>()});
        }
    }
    if (reply.contains("usage") && reply["usage"].is_object()) {
        input_tokens = read_count(reply["usage"], "input_tokens");
        output_tokens = read_count(reply["usage"], "output_tokens");
    }
    if (needs_times && transcript.parts.empty() && !transcript.text.empty()) {
        error = "does not say when something was said. Use the 'response_format' json or text";
        return false;
    }
    return true;
}

// ============================================================================
// Speech
// ============================================================================

bool read_speech_request(const json& body, SpeechRequest& request, std::string& error) {
    const auto fail = [&](const std::string& text) {
        error = text;
        return false;
    };
    if (!body.is_object()) return fail("Request body must be a JSON object");
    const auto read = [&](const char* name, std::string& value, size_t most) {
        const auto field = body.find(name);
        if (field == body.end() || field->is_null()) return true;
        if (!field->is_string()) return fail("'" + std::string(name) + "' must be a text");
        value = field->get<std::string>();
        return value.size() <= most || fail("'" + std::string(name) + "' can have at most " + std::to_string(most) + " bytes");
    };
    // The voice can also be {"id": "..."}
    if (const auto voice = body.find("voice"); voice != body.end() && voice->is_object()) {
        if (!voice->contains("id") || !(*voice)["id"].is_string() || (*voice)["id"].get_ref<const std::string&>().size() > 200) {
            return fail("'voice' must be a text");
        }
        request.voice = (*voice)["id"].get<std::string>();
    } else if (!read("voice", request.voice, 200)) {
        return false;
    }
    if (!read("model", request.model, limits::kMaximumStringBytes) || !read("input", request.input, SpeechRequest::kMaxBytes) ||
        !read("instructions", request.instructions, SpeechRequest::kMaxBytes) || !read("language", request.language, 3) ||
        !read("response_format", request.format, 20)) return false;
    if (request.model.empty()) return fail("'model' is required");
    const bool empty = std::all_of(request.input.begin(), request.input.end(), [](unsigned char c) { return std::isspace(c) != 0; });
    if (empty) return fail("'input' must have a text to speak");
    const auto characters = std::count_if(request.input.begin(), request.input.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; });
    if (characters > 4096) return fail("'input' can have at most 4096 characters");
    if (!request.language.empty() && !is_code(request.language)) return fail("'language' must be a code such as 'en'");
    static constexpr std::string_view kKnown[] = {"mp3", "opus", "aac", "flac", "wav", "pcm"};
    if (!request.format.empty() && std::find(std::begin(kKnown), std::end(kKnown), request.format) == std::end(kKnown)) {
        return fail("'response_format' must be mp3, opus, aac, flac, wav or pcm");
    }
    if (const auto speed = body.find("speed"); speed != body.end() && !speed->is_null()) {
        if (!speed->is_number() || !(speed->get<double>() >= 0.25 && speed->get<double>() <= 4.0)) return fail("'speed' must be a number from 0.25 to 4");
        request.speed = speed->get<double>();
    }
    if (const auto events = body.find("stream_format"); events != body.end() && !events->is_null() && *events != "audio") {
        return fail("'stream_format' must be 'audio'");
    }
    return true;
}

std::string sound_type(std::string_view content_type) {
    const bool sound = content_type.substr(0, 6) == "audio/" && content_type.size() > 6 && content_type.size() <= 100 &&
        std::all_of(content_type.begin(), content_type.end(), [](unsigned char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || std::string_view("/.+-_;= ").find(static_cast<char>(c)) != std::string_view::npos;
        });
    return sound ? std::string(content_type) : std::string();
}

std::string language_name(std::string_view code) {
    for (const auto& [known, name] : kLanguages) if (code == known) return std::string(name);
    return {};
}

std::string language_code_of(std::string_view text) {
    size_t kana = 0, hangul = 0, han = 0, cyrillic = 0, all = 0;
    for (size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        const size_t length = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        uint32_t letter = length == 1 ? c : c & (0xFFu >> (length + 1));
        for (size_t k = 1; k < length && i + k < text.size(); ++k) letter = letter << 6 | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
        i += length;
        if (letter < 0x80 && !std::isalpha(static_cast<int>(letter))) continue;
        ++all;
        if (letter >= 0x3040 && letter < 0x3100) ++kana;
        else if (letter >= 0xAC00 && letter < 0xD7B0) ++hangul;
        else if (letter >= 0x4E00 && letter < 0xA000) ++han;
        else if (letter >= 0x0400 && letter < 0x0500) ++cyrillic;
    }
    if (kana * 10 > all) return "ja";
    if (hangul * 3 > all) return "ko";
    if (han * 3 > all) return "zh";
    return cyrillic * 2 > all ? "ru" : "en";
}

std::string pcm_bytes(const std::vector<int16_t>& samples) {
    std::string bytes;
    bytes.reserve(samples.size() * 2);
    for (const int16_t sample : samples) {
        const auto value = static_cast<uint16_t>(sample);
        bytes += static_cast<char>(value & 0xFF);
        bytes += static_cast<char>(value >> 8);
    }
    return bytes;
}

std::string wav_file(const std::vector<int16_t>& samples, int rate) {
    const std::string sound = pcm_bytes(samples);
    std::string file;
    const auto number = [&](uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) file += static_cast<char>(value >> (8 * i) & 0xFF);
    };
    file += "RIFF";
    number(static_cast<uint32_t>(36 + sound.size()), 4);
    file += "WAVEfmt ";
    number(16, 4);
    number(1, 2);  // PCM
    number(1, 2);  // Mono
    number(static_cast<uint32_t>(rate), 4);
    number(static_cast<uint32_t>(rate) * 2, 4);
    number(2, 2);
    number(16, 2);
    file += "data";
    number(static_cast<uint32_t>(sound.size()), 4);
    return file + sound;
}

// ============================================================================
// Cutting
// ============================================================================

std::vector<Stretch> split_at_pauses(const std::vector<float>& samples, int rate, size_t longest) {
    std::vector<Stretch> stretches;
    const size_t window = static_cast<size_t>(std::max(1, rate / 20));  // 50 ms
    if (samples.empty() || longest < window * 4) return stretches;
    std::vector<double> loudness;
    for (size_t begin = 0; begin < samples.size(); begin += window) {
        const size_t end = std::min(samples.size(), begin + window);
        double sum = 0.0;
        for (size_t i = begin; i < end; ++i) sum += std::isfinite(samples[i]) ? static_cast<double>(samples[i]) * samples[i] : 0.0;
        loudness.push_back(std::sqrt(sum / static_cast<double>(end - begin)));
    }
    constexpr double kSilence = 0.001;  // -60 dB
    const size_t most = longest / window;
    for (size_t begin = 0; begin < loudness.size();) {
        if (loudness[begin] < kSilence) {
            ++begin;
            continue;
        }
        size_t end = std::min(loudness.size(), begin + most);
        if (end < loudness.size()) {
            // The quietest 100 ms in the last half
            size_t best = end;
            double quietest = 1e9;
            for (size_t i = begin + most / 2; i + 1 < end; ++i) {
                const double here = loudness[i] + loudness[i + 1];
                if (here <= quietest) {
                    quietest = here;
                    best = i + 1;
                }
            }
            end = best;
        }
        size_t last = end;
        while (last > begin && loudness[last - 1] < kSilence) --last;
        // A little before and after, so that no sound is cut off
        const size_t first = begin > 0 ? begin - 1 : 0;
        stretches.push_back({(stretches.empty() ? first * window : std::max(first * window, stretches.back().end)),
                             std::min(samples.size(), std::min(end, last + 2) * window)});
        begin = end;
    }
    return stretches;
}

std::vector<std::string> split_sentences(const std::string& text, size_t longest) {
    std::vector<std::string> pieces;
    const auto add = [&](std::string piece) {
        const auto space = [](unsigned char c) { return std::isspace(c) != 0; };
        while (!piece.empty() && space(static_cast<unsigned char>(piece.back()))) piece.pop_back();
        size_t begin = 0;
        while (begin < piece.size() && space(static_cast<unsigned char>(piece[begin]))) ++begin;
        if (begin < piece.size()) pieces.push_back(piece.substr(begin));
    };
    longest = std::max<size_t>(longest, 4);
    size_t begin = 0;
    while (text.size() - begin > longest) {
        size_t sentence = 0;
        size_t word = 0;
        for (size_t i = begin; i < begin + longest; ++i) {
            const char c = text[i];
            const bool ends = text[i + 1] == ' ' || text[i + 1] == '\n';
            if (c == '\n' || ((c == '.' || c == '!' || c == '?') && ends)) sentence = i + 1;
            if (i >= begin + 2 && (text.compare(i - 2, 3, "\u3002") == 0 || text.compare(i - 2, 3, "\uFF01") == 0 || text.compare(i - 2, 3, "\uFF1F") == 0)) sentence = i + 1;
            if (c == ' ') word = i + 1;
        }
        size_t end = sentence > begin ? sentence : word > begin ? word : begin + longest;
        while (end > begin + 1 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;  // Not inside a letter
        add(text.substr(begin, end - begin));
        begin = end;
    }
    add(text.substr(begin));
    return pieces;
}

}  // namespace snapllm
