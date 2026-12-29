#include "snapllm/reply_parser.h"

#include "snapllm/json_input.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <cstdio>

namespace snapllm {
namespace {

using json = nlohmann::json;

constexpr const char* kBlank = " \r\n\t";
constexpr const char* kFence = "```tool_call";
constexpr const char* kToolTag = "<tool_call>";

std::string closing_of(const std::string& open) {
    return open == kFence ? "```" : "</" + open.substr(1);
}

/// Length of the longest end of `text` that could be the start of `tag`.
size_t partial_match(const std::string& text, const std::string& tag) {
    for (size_t length = std::min(text.size(), tag.size() - 1); length > 0; --length) {
        if (text.compare(text.size() - length, length, tag, 0, length) == 0) return length;
    }
    return 0;
}

/// Finds the end of the JSON object at `begin`. `object` receives it with raw line
/// breaks inside strings escaped; models often forget that. Returns npos if the
/// object is not complete yet.
size_t read_object(const std::string& text, size_t begin, std::string& object) {
    int depth = 0;
    bool in_string = false;
    bool escaped = false;
    object.clear();
    for (size_t i = begin; i < text.size(); ++i) {
        const char c = text[i];
        if (in_string) {
            if (static_cast<unsigned char>(c) < 0x20) {
                char code[8];
                std::snprintf(code, sizeof(code), "\\u%04x", c);
                object += code;
                escaped = false;
                continue;
            }
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') in_string = false;
        } else if (c == '"') {
            in_string = true;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}' && --depth == 0) {
            object += c;
            return i + 1;
        }
        object += c;
    }
    return std::string::npos;
}

bool read_tool_call(const std::string& object, ReplyPart& part) {
    const json call = parse_json_input(object);
    if (!call.is_object() || !call.contains("name") || !call["name"].is_string()) return false;
    part.kind = ReplyPart::Kind::ToolCall;
    part.tool_name = call["name"].get<std::string>();
    json input = json::object();
    for (const char* field : {"input", "arguments", "parameters"}) {
        if (!call.contains(field)) continue;
        input = call[field];
        if (input.is_string()) input = parse_json_input(input.get<std::string>());
        break;
    }
    if (input.is_null()) input = json::object();
    if (part.tool_name.empty() || !input.is_object()) return false;
    part.tool_input = input.dump(-1, ' ', false, json::error_handler_t::replace);
    return true;
}

}  // namespace

void ReplyParser::add_text(std::vector<ReplyPart>& parts, ReplyPart::Kind kind, std::string text) {
    const size_t last = text.find_last_not_of(kBlank);
    if (last == std::string::npos) {
        blank_ += text;
        return;
    }
    if (in_text_) text = blank_ + text;
    else text.erase(0, text.find_first_not_of(kBlank));
    const size_t end = text.find_last_not_of(kBlank) + 1;
    blank_ = text.substr(end);
    text.resize(end);
    in_text_ = true;
    if (!parts.empty() && parts.back().kind == kind) parts.back().text += text;
    else parts.push_back({kind, std::move(text), {}, {}});
}

/// Handles the next decided part of `pending_`. Returns false if more text is needed.
bool ReplyParser::step(std::vector<ReplyPart>& parts, bool last) {
    if (complete_) pending_.clear();
    if (pending_.empty()) return false;

    if (state_ == State::Thinking) {
        const std::string close = closing_of(open_tag_);
        const size_t end = pending_.find(close);
        if (end != std::string::npos) {
            add_text(parts, ReplyPart::Kind::Thinking, pending_.substr(0, end));
            pending_.erase(0, end + close.size());
            state_ = State::Text;
            in_text_ = false;
            blank_.clear();
            return true;
        }
        const size_t keep = last ? 0 : partial_match(pending_, close);
        add_text(parts, ReplyPart::Kind::Thinking, pending_.substr(0, pending_.size() - keep));
        pending_.erase(0, pending_.size() - keep);
        return false;
    }

    if (state_ == State::ToolCall) {
        // pending_ still starts with the opening tag
        const size_t begin = pending_.find_first_not_of(kBlank, open_tag_.size());
        if (begin == std::string::npos && !last) return false;
        ReplyPart call;
        size_t end = open_tag_.size();
        if (begin != std::string::npos && pending_[begin] == '{') {
            std::string object;
            const size_t object_end = read_object(pending_, begin, object);
            if (object_end == std::string::npos && !last) return false;
            if (object_end != std::string::npos) {
                end = object_end;
                if (read_tool_call(object, call)) {
                    parts.push_back(std::move(call));
                    pending_.erase(0, end);
                    has_tool_calls_ = true;
                    state_ = State::AfterToolCall;
                    in_text_ = false;
                    blank_.clear();
                    return true;
                }
            }
        }
        add_text(parts, ReplyPart::Kind::Text, pending_.substr(0, end));
        pending_.erase(0, end);
        state_ = State::Text;
        return true;
    }

    if (state_ == State::AfterToolCall) {
        // Blank space, the closing tag, then only another tool call
        const size_t begin = pending_.find_first_not_of(kBlank);
        pending_.erase(0, begin);
        if (pending_.empty()) return false;
        for (const std::string open : {kFence, kToolTag}) {
            if (pending_.compare(0, open.size(), open) == 0) {
                open_tag_ = open;
                state_ = State::ToolCall;
                return true;
            }
        }
        const std::string close = closing_of(open_tag_);
        const auto starts = [&](const std::string& tag) {
            return pending_.size() < tag.size() && tag.compare(0, pending_.size(), pending_) == 0;
        };
        if (!last && (starts(kFence) || starts(kToolTag) || starts(close))) return false;
        if (pending_.compare(0, close.size(), close) == 0) {
            pending_.erase(0, close.size());
            return true;
        }
        complete_ = true;
        pending_.clear();
        return false;
    }

    std::vector<std::string> tags;
    if (find_tools_) tags.insert(tags.end(), {kFence, kToolTag});
    if (find_thinking_) tags.insert(tags.end(), {"<think>", "<thinking>"});
    size_t start = std::string::npos;
    size_t keep = 0;
    for (const auto& tag : tags) {
        const size_t found = pending_.find(tag);
        if (found < start) {
            start = found;
            open_tag_ = tag;
        }
        keep = std::max(keep, partial_match(pending_, tag));
    }
    if (start == std::string::npos) {
        if (last) keep = 0;
        add_text(parts, ReplyPart::Kind::Text, pending_.substr(0, pending_.size() - keep));
        pending_.erase(0, pending_.size() - keep);
        return false;
    }
    add_text(parts, ReplyPart::Kind::Text, pending_.substr(0, start));
    pending_.erase(0, start);
    if (open_tag_ == kFence || open_tag_ == kToolTag) {
        state_ = State::ToolCall;
    } else {
        pending_.erase(0, open_tag_.size());
        state_ = State::Thinking;
        in_text_ = false;
        blank_.clear();
    }
    return true;
}

std::vector<ReplyPart> ReplyParser::push(const std::string& text) {
    std::vector<ReplyPart> parts;
    pending_ += text;
    while (step(parts, false)) {}
    return parts;
}

std::vector<ReplyPart> ReplyParser::finish() {
    std::vector<ReplyPart> parts;
    while (step(parts, true)) {}
    return parts;
}

std::string StopFilter::push(const std::string& text, bool last) {
    if (complete_) return {};
    if (stops_.empty()) return text;
    pending_ += text;
    std::string decided;
    const auto release = [&](size_t count) {
        decided.append(pending_, 0, count);
        pending_.erase(0, count);
    };

    while (state_ != State::Answer) {
        if (state_ == State::Thinking) {
            const size_t end = pending_.find(close_tag_);
            if (end == std::string::npos) {
                release(pending_.size() - (last ? 0 : partial_match(pending_, close_tag_)));
                return decided;
            }
            release(end + close_tag_.size());
            state_ = State::Start;
        }
        release(std::min(pending_.find_first_not_of(kBlank), pending_.size()));
        if (pending_.empty()) return decided;
        state_ = State::Answer;
        for (const std::string open : {"<think>", "<thinking>"}) {
            if (pending_.compare(0, open.size(), open) == 0) {
                close_tag_ = closing_of(open);
                state_ = State::Thinking;
            } else if (!last && open.compare(0, pending_.size(), pending_) == 0) {
                state_ = State::Start;
                return decided;
            }
        }
    }

    // The sequence that is complete first counts, however the text was cut into pieces
    size_t begin = std::string::npos;
    size_t end = std::string::npos;
    size_t keep = 0;
    for (const auto& stop : stops_) {
        const size_t found = pending_.find(stop);
        if (found != std::string::npos && (found + stop.size() < end ||
                                           (found + stop.size() == end && found < begin))) {
            begin = found;
            end = found + stop.size();
        }
        if (!last) keep = std::max(keep, partial_match(pending_, stop));
    }
    if (begin == std::string::npos) {
        release(pending_.size() - keep);
    } else {
        found_ = pending_.substr(begin, end - begin);
        release(begin);
        pending_.clear();
        complete_ = true;
    }
    return decided;
}

std::vector<ReplyPart> StopFilter::push(std::vector<ReplyPart> parts, bool last) {
    std::vector<ReplyPart> result;
    const auto add_text = [&](const std::string& text, bool flush) {
        std::string decided = push(text, flush);
        if (!decided.empty()) result.push_back({ReplyPart::Kind::Text, std::move(decided), {}, {}});
    };
    for (auto& part : parts) {
        if (part.kind == ReplyPart::Kind::Text) {
            add_text(part.text, false);
        } else {
            add_text({}, true);  // Keep the order
            if (!complete_) result.push_back(std::move(part));
        }
    }
    if (last) add_text({}, true);
    return result;
}

}  // namespace snapllm
