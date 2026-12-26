/**
 * @file chat_message.h
 * @brief One message of a conversation
 */

#pragma once

#include <string>

namespace snapllm {

struct ChatMessageData {
    std::string role;
    std::string content;
};

}  // namespace snapllm
