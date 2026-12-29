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

/// Like Json::parse without exceptions: the result is_discarded() if the text is not valid or nested too deeply.
template <typename Json = nlohmann::json>
Json parse_json_input(std::string_view text) {
    if (is_nested_too_deeply(text)) return Json(nlohmann::json::value_t::discarded);
    return Json::parse(text.begin(), text.end(), nullptr, false);
}

}  // namespace snapllm
