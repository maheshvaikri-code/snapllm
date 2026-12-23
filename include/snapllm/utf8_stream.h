/**
 * @file utf8_stream.h
 * @brief Reassembles UTF-8 characters that a model splits across tokens
 */

#pragma once

#include <cstddef>
#include <string>

namespace snapllm {

/**
 * Tokens are byte sequences, so one character (most emoji, for example) can
 * arrive over several tokens. JSON needs whole characters: push() returns the
 * text that is complete so far and keeps an unfinished trailing character for
 * the next call. Bytes that can never form a character become U+FFFD.
 */
class Utf8StreamBuffer {
public:
    std::string push(const std::string& bytes) {
        pending_ += bytes;
        std::string text;
        std::size_t pos = 0;
        while (pos < pending_.size()) {
            const unsigned char lead = byte_at(pos);
            const std::size_t length = sequence_length(lead);
            std::size_t matched = 1;
            while (matched < length && pos + matched < pending_.size() &&
                   is_valid_continuation(lead, matched, byte_at(pos + matched))) {
                ++matched;
            }
            if (length != 0 && matched == length) {
                text.append(pending_, pos, length);
            } else if (length != 0 && pos + matched == pending_.size()) {
                break;  // Valid so far; the rest may be in the next token
            } else {
                text += kReplacement;
            }
            pos += matched;
        }
        pending_.erase(0, pos);
        return text;
    }

    /// Call when the stream ends: an unfinished character becomes U+FFFD.
    std::string finish() {
        if (pending_.empty()) {
            return {};
        }
        pending_.clear();
        return kReplacement;
    }

private:
    static constexpr const char* kReplacement = "\xEF\xBF\xBD";

    unsigned char byte_at(std::size_t index) const {
        return static_cast<unsigned char>(pending_[index]);
    }

    /// 0 for a byte that cannot start a character.
    static std::size_t sequence_length(unsigned char lead) {
        if (lead < 0x80) return 1;
        if (lead >= 0xC2 && lead <= 0xDF) return 2;
        if (lead >= 0xE0 && lead <= 0xEF) return 3;
        if (lead >= 0xF0 && lead <= 0xF4) return 4;
        return 0;
    }

    static bool is_valid_continuation(unsigned char lead, std::size_t index, unsigned char value) {
        unsigned char low = 0x80;
        unsigned char high = 0xBF;
        if (index == 1) {
            // Exclude overlong forms, surrogates and values above U+10FFFF
            if (lead == 0xE0) low = 0xA0;
            else if (lead == 0xED) high = 0x9F;
            else if (lead == 0xF0) low = 0x90;
            else if (lead == 0xF4) high = 0x8F;
        }
        return value >= low && value <= high;
    }

    std::string pending_;
};

} // namespace snapllm
