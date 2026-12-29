/**
 * @file reply_parser.h
 * @brief Splits a reply into text, reasoning and tool calls while it is written
 */

#pragma once

#include <string>
#include <utility>
#include <vector>

namespace snapllm {

struct ReplyPart {
    enum class Kind { Text, Thinking, ToolCall };
    Kind kind = Kind::Text;
    std::string text;          ///< Text or reasoning; may be a piece of a longer one
    std::string tool_name;
    std::string tool_input;    ///< JSON object
};

/**
 * Tool calls are ```tool_call blocks, as the prompt asks for, or the <tool_call>
 * tags that many models are trained to write. Reasoning is in <think> or
 * <thinking> tags. Blank space around the parts is dropped. A tool call that is
 * incomplete or not valid JSON is returned as text, so nothing gets lost.
 */
class ReplyParser {
public:
    ReplyParser(bool find_thinking, bool find_tools)
        : find_thinking_(find_thinking), find_tools_(find_tools) {}

    std::vector<ReplyPart> push(const std::string& text);
    /// Call once after the last text.
    std::vector<ReplyPart> finish();

    /// True once something other than another tool call follows a tool call. The
    /// model would only make up the result, so the reply can be stopped.
    bool complete() const { return complete_; }
    bool has_tool_calls() const { return has_tool_calls_; }

private:
    enum class State { Text, Thinking, ToolCall, AfterToolCall };

    bool step(std::vector<ReplyPart>& parts, bool last);
    void add_text(std::vector<ReplyPart>& parts, ReplyPart::Kind kind, std::string text);

    bool find_thinking_;
    bool find_tools_;
    State state_ = State::Text;
    std::string pending_;      ///< Not decided yet
    std::string blank_;        ///< Blank space that is dropped unless text follows
    std::string open_tag_;     ///< Of the current block
    bool in_text_ = false;     ///< The current text or reasoning has begun
    bool has_tool_calls_ = false;
    bool complete_ = false;
};

/**
 * Ends a reply where one of the stop sequences begins; the sequence itself is left
 * out. Reasoning, blank space before the answer, and tool calls are not searched, so
 * that a sequence such as a line break cannot end a reply before the answer starts.
 */
class StopFilter {
public:
    /// `plain` text has no reasoning, and its first line break already counts.
    explicit StopFilter(std::vector<std::string> stops, bool plain = false)
        : stops_(std::move(stops)), state_(plain ? State::Answer : State::Start) {}

    /// Returns the text that is decided. Pass `last` once after the last text.
    std::string push(const std::string& text, bool last = false);
    /// The same for the parts that ReplyParser returns.
    std::vector<ReplyPart> push(std::vector<ReplyPart> parts, bool last = false);

    /// True once a stop sequence was found; the rest of the reply is dropped.
    bool complete() const { return complete_; }
    /// The stop sequence that ended the reply.
    const std::string& found() const { return found_; }

private:
    enum class State { Start, Thinking, Answer };

    std::vector<std::string> stops_;
    State state_;
    std::string pending_;      ///< Not decided yet
    std::string close_tag_;    ///< Of the reasoning
    std::string found_;
    bool complete_ = false;
};

}  // namespace snapllm
