/**
 * @file chat_message.h
 * @brief A chat message as the engines get it
 */

#pragma once

#include <memory>
#include <string>
#include <vector>

namespace snapllm {

/// Stands for the next picture in the text of a message, so that it stays at its place when the
/// text around it is changed. Clients cannot write it: `without_marks` removes it from their texts.
inline constexpr const char* kPictureMark = "\x1F\x1E\x1F";

/// The file of a picture, as the client sent it.
struct ChatPicture {
    std::string type;              ///< Such as "image/png"
    std::string bytes;
};

struct ChatMessageData {
    std::string role;
    std::string content;
    std::vector<std::shared_ptr<const ChatPicture>> pictures = {};  ///< One for each mark in the content
};

}  // namespace snapllm
