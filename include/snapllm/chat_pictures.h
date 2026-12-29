/**
 * @file chat_pictures.h
 * @brief Pictures in chat messages, in the formats of OpenAI and Anthropic
 *
 * Works without a model and without HTTP.
 */

#pragma once

#include "snapllm/chat_message.h"

#include "nlohmann/json.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace snapllm {

/// Of all messages of a request together.
constexpr size_t kMaximumChatPictures = 16;

/// Removes what stands for a picture from a text of a client.
std::string without_marks(std::string text);

/// "image/png", "image/jpeg", "image/webp" or "image/gif" by the first bytes, or empty.
std::string picture_type(std::string_view bytes);

/// Adds a picture and its mark to a message. `encoded` is base64.
bool add_picture(std::string_view encoded, ChatMessageData& message, std::string& error);
/// The same for the `image_url` of an OpenAI part, which has to be a data URL.
bool add_picture_url(const nlohmann::json& part, ChatMessageData& message, std::string& error);
/// The same for a block of the type `image` of Anthropic.
bool add_picture_block(const nlohmann::json& block, ChatMessageData& message, std::string& error);

/// Text, or a list of texts and pictures in the formats of OpenAI or Anthropic. Replaces the content.
bool read_content(const nlohmann::json& value, ChatMessageData& message, std::string& error);

size_t count_pictures(const std::vector<ChatMessageData>& messages);

/// The `content` of an OpenAI message: a text, or parts if there are pictures.
nlohmann::json openai_content(const ChatMessageData& message);

}  // namespace snapllm
