/**
 * @file json_input.h
 * @brief Reads JSON that comes from outside
 *
 * Some code calls itself once for each level of a value, such as the conversion between json and
 * ordered_json in the JSON library. Without a limit, a small text with many thousand brackets uses up
 * the stack of a thread, which ends the whole server.
 */

#pragma once

#include "nlohmann/json.hpp"

#include <cstddef>
#include <string_view>

namespace snapllm {

/// Much more than real requests have, and far less than a thread can hold.
constexpr std::size_t kMaxJsonLevels = 128;

/// Whether the text has more than `most` levels of lists and objects. It does not have to be valid JSON:
/// up to its first mistake, this sees the same levels as the parser.
inline bool is_nested_too_deeply(std::string_view text, std::size_t most = kMaxJsonLevels) noexcept {
    std::size_t levels = 0;
    bool in_string = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (in_string) {
            if (c == '\\') ++i;
            else if (c == '"') in_string = false;
        } else if (c == '"') {
            in_string = true;
        } else if (c == '[' || c == '{') {
            if (++levels > most) return true;
        } else if ((c == ']' || c == '}') && levels > 0) {
            --levels;
        }
    }
    return false;
}

/// Each value takes about 50 times the memory of its text, so a small request could use up all of it.
constexpr std::size_t kMaxJsonValues = 200'000;
/// ordered_json compares each name with all others of its object.
constexpr std::size_t kMaxJsonNames = 5'000;

/// Why a request should not be parsed, or an empty text. It does not have to be valid JSON.
inline std::string_view json_size_problem(std::string_view text) noexcept {
    std::size_t names[kMaxJsonLevels + 1] = {};
    std::size_t levels = 0, values = 0;
    bool in_string = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (in_string) {
            if (c == '\\') ++i;
            else if (c == '"') in_string = false;
        } else if (c == '"') {
            in_string = true;
        } else if (c == '[' || c == '{') {
            if (++levels > kMaxJsonLevels) return "more than 128 levels of lists and objects";
            names[levels] = 0;
            if (++values > kMaxJsonValues) return "more than 200000 values";
        } else if (c == ',') {
            if (++values > kMaxJsonValues) return "more than 200000 values";
        } else if (c == ':') {
            if (++names[levels] > kMaxJsonNames) return "an object with more than 5000 fields";
        } else if ((c == ']' || c == '}') && levels > 0) {
            --levels;
        }
    }
    return {};
}

/// Lists and objects in a reply. An empty one takes far more memory than its two characters.
constexpr std::size_t kMaxJsonBrackets = 200'000;

/// How often one of the characters is in the text, outside of strings. Stops above `most`.
inline std::size_t count_json(std::string_view text, std::string_view characters, std::size_t most) noexcept {
    std::size_t count = 0;
    bool in_string = false;
    for (std::size_t i = 0; i < text.size() && count <= most; ++i) {
        const char c = text[i];
        if (in_string) {
            if (c == '\\') ++i;
            else if (c == '"') in_string = false;
        } else if (c == '"') {
            in_string = true;
        } else if (characters.find(c) != std::string_view::npos) {
            ++count;
        }
    }
    return count;
}

/// Like Json::parse without exceptions: the result is_discarded() if the text is not valid, is nested too deeply,
/// or has too many lists and objects.
template <typename Json = nlohmann::json>
Json parse_json_input(std::string_view text) {
    if (is_nested_too_deeply(text) || count_json(text, "[{", kMaxJsonBrackets) > kMaxJsonBrackets) return Json(nlohmann::json::value_t::discarded);
    return Json::parse(text.begin(), text.end(), nullptr, false);
}

}  // namespace snapllm
