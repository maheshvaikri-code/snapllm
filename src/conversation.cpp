#include "snapllm/conversation.h"

#include "snapllm/load_balancing.h"
#include "snapllm/reply_parser.h"

#include <iterator>

namespace snapllm {
namespace {

std::string without_blanks(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    for (const char c : text) {
        if (c != ' ' && c != '\n' && c != '\r' && c != '\t') result += c;
    }
    return result;
}

/// The text and the first tool call: apps may get only one, and nothing after it.
void add_reply(TextHash& hash, const std::string& reply, const std::vector<std::string>& stops) {
    ReplyParser parser(true, true);
    StopFilter filter(stops);
    auto parts = filter.push(parser.push(reply));
    auto rest = filter.push(parser.finish(), true);
    parts.insert(parts.end(), std::make_move_iterator(rest.begin()), std::make_move_iterator(rest.end()));
    std::string text;
    std::string call;
    for (const auto& part : parts) {
        if (part.kind == ReplyPart::Kind::Text) text += part.text;
        if (part.kind != ReplyPart::Kind::ToolCall) continue;
        call = part.tool_name + " " + part.tool_input;
        break;
    }
    hash.add("assistant");
    hash.add(without_blanks(text));
    hash.add(without_blanks(call));
}

}  // namespace

std::vector<uint64_t> conversation_beginnings(const std::string& owner, const std::vector<ChatMessageData>& messages) {
    size_t count = messages.size();
    while (count > 0 && messages[count - 1].role != "user") --count;
    TextHash hash;
    hash.add(owner);
    std::vector<uint64_t> hashes;
    for (size_t i = 0; i < count; ++i) {
        const auto& message = messages[i];
        if (message.role == "system") continue;
        if (message.role == "assistant") {
            add_reply(hash, message.content, {});
        } else {
            hash.add(message.role);
            hash.add(message.content);
            hash.add_pictures(message);
        }
        hashes.push_back(hash.value);
    }
    return hashes;
}

uint64_t conversation_with_reply(uint64_t before, const std::string& reply, const std::vector<std::string>& stops) {
    TextHash hash{before};
    add_reply(hash, reply, stops);
    return hash.value;
}

}  // namespace snapllm
