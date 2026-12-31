/**
 * @file chat_markup.h
 * @brief Keeps the markup of a chat format apart from what people write
 *
 * A model knows who speaks by special tokens, for example <|im_end|>. If these characters are in a message
 * or a document, they must stay characters: otherwise a document could end the message of the user and go on
 * as somebody else. The text is cut inside of them, and the parts are turned into tokens separately.
 */

#pragma once

#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace snapllm {

class ChatMarkup {
public:
    /// `marks` are the special tokens as text. `seam` marks a cut; no text can have it by chance.
    ChatMarkup(const std::vector<std::string>& marks, std::string seam) : seam_(std::move(seam)) {
        for (const auto& mark : marks) {
            if (mark.size() > first_character(mark)) marks_[mark.front()].push_back(mark);
        }
    }

    /// The text with a seam after the first character of every mark in it.
    std::string protect(const std::string& text) const {
        std::string result;
        size_t copied = 0;
        for (size_t i = 0; i < text.size(); ++i) {
            const auto found = marks_.find(text[i]);
            if (found == marks_.end()) continue;
            for (const auto& mark : found->second) {
                if (text.compare(i, mark.size(), mark) != 0) continue;
                const size_t end = i + first_character(mark);
                result.append(text, copied, end - copied).append(seam_);
                copied = end;
                break;
            }
        }
        return copied == 0 ? text : result.append(text, copied, std::string::npos);
    }

    /// What is between the seams, in order. At least one part.
    static std::vector<std::string> parts(const std::string& text, const std::string& seam) {
        std::vector<std::string> result;
        size_t start = 0;
        for (size_t end; (end = text.find(seam, start)) != std::string::npos; start = end + seam.size()) {
            result.push_back(text.substr(start, end - start));
        }
        result.push_back(text.substr(start));
        return result;
    }

private:
    /// Bytes of it, which can be more than one.
    static size_t first_character(std::string_view text) {
        size_t size = (std::min<size_t>)(text.size(), 1);
        while (size < text.size() && (static_cast<unsigned char>(text[size]) & 0xc0) == 0x80) ++size;
        return size;
    }

    std::map<char, std::vector<std::string>> marks_;
    const std::string seam_;
};

}  // namespace snapllm
