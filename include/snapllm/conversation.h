/**
 * @file conversation.h
 * @brief Recognises a conversation when its next message arrives
 */

#pragma once

#include "snapllm/chat_message.h"

#include <cstdint>
#include <string>
#include <vector>

namespace snapllm {

/// One hash for each beginning of a conversation, the shortest first, as the app of `owner` sees it. Left
/// out is what changes although the conversation goes on: system messages (also the instructions
/// for tools that SnapLLM adds there), reasoning, and blank space. The start of a reply that
/// the model shall go on with does not count either. Empty if nobody has asked anything.
std::vector<uint64_t> conversation_beginnings(const std::string& owner, const std::vector<ChatMessageData>& messages);

/// The hash after the model has replied. `reply` is its raw text, and `stops` are the stop sequences.
uint64_t conversation_with_reply(uint64_t before, const std::string& reply, const std::vector<std::string>& stops);

}  // namespace snapllm
