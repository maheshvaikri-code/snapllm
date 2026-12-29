#include "snapllm/responses_api.h"

#include "snapllm/server_limits.h"

#include <algorithm>
#include <utility>

namespace snapllm {
namespace {

using json = nlohmann::ordered_json;

struct RequestError {
    std::string message;
};

/// Clients often send null for a field they do not use.
bool has(const json& object, const char* field) {
    return object.is_object() && object.contains(field) && !object[field].is_null();
}

std::string text_of(const json& object, const char* field) {
    return has(object, field) && object[field].is_string() ? object[field].get<std::string>() : std::string();
}

/// Text given as a string or as a list of parts.
std::string read_text(const json& content, const std::string& where) {
    if (content.is_string()) return content.get<std::string>();
    if (!content.is_array()) throw RequestError{where + " must be a string or an array of text parts"};
    std::string text;
    for (const auto& part : content) {
        const std::string type = text_of(part, "type");
        if (type == "input_image" || type == "input_file" || type == "input_audio") {
            throw RequestError{where + ": SnapLLM does not take '" + type + "' here"};
        }
        const char* field = type == "refusal" ? "refusal" : "text";
        const bool known = type == "input_text" || type == "output_text" || type == "text" || type == "refusal";
        if (!known || !has(part, field) || !part[field].is_string()) {
            throw RequestError{where + " has a part that is not text"};
        }
        if (!text.empty()) text += "\n\n";
        text += part[field].get<std::string>();
    }
    return text;
}

/// The content of a message or a result: a text, or parts for a chat if there are pictures.
json read_parts(const json& content, const std::string& where) {
    const auto is_picture = [](const json& part) { return text_of(part, "type") == "input_image"; };
    if (!content.is_array() || std::none_of(content.begin(), content.end(), is_picture)) return read_text(content, where);
    json parts = json::array();
    for (const auto& part : content) {
        if (!is_picture(part)) {
            parts.push_back({{"type", "text"}, {"text", read_text(json::array({part}), where)}});
        } else if (!text_of(part, "image_url").empty()) {
            parts.push_back({{"type", "image_url"}, {"image_url", {{"url", part["image_url"]}}}});
        } else {
            throw RequestError{where + " has a picture without 'image_url'. SnapLLM does not store files, so send the picture itself"};
        }
    }
    return parts;
}

/// The messages of a chat. Text and calls of one reply become one message, as the model wrote them.
json read_input(const json& input) {
    if (input.is_string()) return json::array({{{"role", "user"}, {"content", input}}});
    if (!input.is_array() || input.empty()) throw RequestError{"'input' must be a string or a list of items"};
    if (input.size() > 4 * limits::kMaximumMessages) throw RequestError{"'input' has too many items"};
    json messages = json::array();
    bool same_reply = false;        // The last message is a reply that can go on
    for (size_t i = 0; i < input.size(); ++i) {
        const json& item = input[i];
        const std::string where = "'input[" + std::to_string(i) + "]'";
        if (!item.is_object()) throw RequestError{where + " must be an object"};
        const std::string type = has(item, "type") ? text_of(item, "type") : "message";
        if (type == "reasoning") continue;  // Models do not need what they thought before
        if (type == "message") {
            const std::string role = text_of(item, "role");
            if (role != "user" && role != "assistant" && role != "system" && role != "developer") {
                throw RequestError{where + " must have the role 'user', 'assistant', 'system' or 'developer'"};
            }
            if (!has(item, "content")) throw RequestError{where + " must have 'content'"};
            json text = role == "user" ? read_parts(item["content"], where) : json(read_text(item["content"], where));
            if (role == "assistant" && same_reply && !messages.back().contains("tool_calls")) {
                messages.back()["content"] = messages.back()["content"].get<std::string>() + "\n\n" + text.get<std::string>();
                continue;
            }
            messages.push_back({{"role", role}, {"content", std::move(text)}});
            same_reply = role == "assistant";
        } else if (type == "function_call") {
            const std::string name = text_of(item, "name");
            const std::string id = text_of(item, "call_id");
            if (name.empty() || id.empty()) throw RequestError{where + " must have a 'name' and a 'call_id'"};
            if (!same_reply) messages.push_back({{"role", "assistant"}, {"content", ""}});
            same_reply = true;
            json& calls = messages.back()["tool_calls"];
            calls.push_back({{"id", id}, {"type", "function"},
                             {"function", {{"name", name}, {"arguments", text_of(item, "arguments")}}}});
        } else if (type == "function_call_output") {
            if (!has(item, "output")) throw RequestError{where + " must have an 'output'"};
            messages.push_back({{"role", "tool"}, {"tool_call_id", text_of(item, "call_id")},
                                {"content", read_parts(item["output"], where)}});
            same_reply = false;
        } else if (type == "item_reference") {
            throw RequestError{where + " refers to an earlier reply, but SnapLLM does not store replies. "
                               "Send the item itself"};
        } else {
            throw RequestError{where + " has the type '" + type + "', which SnapLLM does not support"};
        }
    }
    if (messages.empty()) throw RequestError{"'input' has no message"};
    return messages;
}

json read_tool_choice(const json& choice) {
    if (choice.is_string()) return choice;
    if (text_of(choice, "type") == "function" && !text_of(choice, "name").empty()) {
        return {{"type", "function"}, {"function", {{"name", choice["name"]}}}};
    }
    throw RequestError{"'tool_choice' must be 'auto', 'none', 'required' or a function with a 'name'"};
}

json read_format(const json& format) {
    const std::string type = text_of(format, "type");
    if (type != "json_schema") return {{"type", type}};
    json schema = json::object();
    for (const char* field : {"name", "description", "schema", "strict"}) {
        if (has(format, field)) schema[field] = format[field];
    }
    return {{"type", type}, {"json_schema", std::move(schema)}};
}

}  // namespace

std::optional<ResponsesRequest> read_responses_request(const json& body, std::string& error) {
    try {
        if (!body.is_object()) throw RequestError{"Request body must be a JSON object"};
        // Better than an answer without the conversation
        for (const char* field : {"previous_response_id", "conversation"}) {
            if (has(body, field)) {
                throw RequestError{"SnapLLM does not store chats, so '" + std::string(field) + "' cannot be used. "
                                   "Send the whole conversation in 'input'"};
            }
        }
        if (has(body, "prompt")) throw RequestError{"SnapLLM has no stored prompts. Use 'instructions' and 'input'"};
        if (has(body, "background") && body["background"] != false) {
            throw RequestError{"'background' is not supported, because SnapLLM does not store replies"};
        }
        if (!has(body, "input")) throw RequestError{"Missing 'input' in request body"};

        ResponsesRequest request;
        json& chat = request.chat;
        chat = json::object();
        // Also the settings that only SnapLLM has
        for (const char* field : {"model", "stream", "temperature", "top_p", "parallel_tool_calls", "top_k",
                                  "repeat_penalty", "stop", "routing", "collection", "use_context_cache",
                                  "context_compaction", "chat_template_kwargs"}) {
            if (has(body, field)) chat[field] = body[field];
        }
        int64_t most = 4096;
        if (has(body, "max_output_tokens")) {
            const json& value = body["max_output_tokens"];
            if (!value.is_number_integer() || value < limits::kMinimumMaxTokens || value > limits::kMaximumMaxTokens) {
                throw RequestError{"'max_output_tokens' must be a whole number from " +
                                   std::to_string(limits::kMinimumMaxTokens) + " to " +
                                   std::to_string(limits::kMaximumMaxTokens)};
            }
            most = value.get<int64_t>();
        }
        chat["max_completion_tokens"] = most;

        chat["messages"] = read_input(body["input"]);
        const bool instructed = has(body, "instructions");
        if (instructed) {
            if (!body["instructions"].is_string()) throw RequestError{"'instructions' must be a string"};
            chat["messages"].insert(chat["messages"].begin(),
                                    json{{"role", "system"}, {"content", body["instructions"]}});
        }

        json used_tools = json::array();
        if (has(body, "tools")) {
            if (!body["tools"].is_array()) throw RequestError{"'tools' must be an array"};
            chat["tools"] = json::array();
            for (const auto& tool : body["tools"]) {
                const std::string type = text_of(tool, "type");
                if (type.empty()) throw RequestError{"Each tool must have a 'type'"};
                if (type != "function") {
                    // Clients such as Codex always offer them; the model can do without
                    request.left_out.push_back(type);
                    continue;
                }
                json function = json::object();
                for (const char* field : {"name", "description", "parameters", "strict"}) {
                    if (has(tool, field)) function[field] = tool[field];
                }
                chat["tools"].push_back({{"type", "function"}, {"function", std::move(function)}});
                used_tools.push_back(tool);
                for (const char* field : {"parameters", "strict"}) {
                    if (!tool.contains(field)) used_tools.back()[field] = nullptr;
                }
            }
        }
        if (has(body, "tool_choice")) chat["tool_choice"] = read_tool_choice(body["tool_choice"]);

        json format = {{"type", "text"}};
        if (has(body, "text")) {
            if (!body["text"].is_object()) throw RequestError{"'text' must be an object"};
            if (has(body["text"], "format")) {
                format = body["text"]["format"];
                const std::string type = text_of(format, "type");
                if (type != "text" && type != "json_object" && type != "json_schema") {
                    throw RequestError{"'text.format' must have the type 'text', 'json_object' or 'json_schema'"};
                }
                if (type != "text") chat["response_format"] = read_format(format);
            }
        }

        json effort = nullptr;
        if (has(body, "reasoning")) {
            if (!body["reasoning"].is_object()) throw RequestError{"'reasoning' must be an object"};
            if (has(body["reasoning"], "effort")) effort = body["reasoning"]["effort"];
        }
        // Local models can only be told to think or not to
        if ((effort == "none" || effort == "minimal") && !chat.contains("chat_template_kwargs")) {
            chat["chat_template_kwargs"] = {{"enable_thinking", false}};
        }

        const auto sent = [&](const char* field, json otherwise) {
            return has(body, field) ? body[field] : std::move(otherwise);
        };
        request.repeated = {
            {"instructions", instructed ? body["instructions"] : json(nullptr)},
            {"max_output_tokens", has(body, "max_output_tokens") ? json(most) : json(nullptr)},
            {"metadata", sent("metadata", json::object())},
            {"parallel_tool_calls", sent("parallel_tool_calls", true)},
            {"previous_response_id", nullptr},
            {"reasoning", {{"effort", effort}, {"summary", nullptr}}},
            {"store", false},
            {"temperature", sent("temperature", 0.8)},
            {"text", {{"format", format}}},
            {"tool_choice", sent("tool_choice", "auto")},
            {"tools", std::move(used_tools)},
            {"top_p", sent("top_p", 0.95)},
            {"truncation", "disabled"}};
        return request;
    } catch (const RequestError& problem) {
        error = problem.message;
        return std::nullopt;
    }
}

ResponsesWriter::ResponsesWriter(const ResponsesRequest& request, int64_t created_at, NewId new_id, Send send)
    : new_id_(std::move(new_id)), send_(std::move(send)) {
    response_ = {{"id", new_id_("resp_")}, {"object", "response"}, {"created_at", created_at},
                 {"status", nullptr}, {"background", false}, {"completed_at", nullptr}, {"error", nullptr},
                 {"incomplete_details", nullptr}, {"model", nullptr}, {"output", json::array()}, {"usage", nullptr}};
    response_.update(request.repeated);
}

void ResponsesWriter::send(const char* event, json data) {
    if (!send_) return;
    json complete = {{"type", event}, {"sequence_number", sequence_++}};
    complete.update(data);
    send_(event, complete);
}

json ResponsesWriter::response(const char* status) const {
    json copy = response_;
    copy["status"] = status;
    return copy;
}

void ResponsesWriter::start(const std::string& model) {
    response_["model"] = model;
    if (!send_) return;
    send("response.created", {{"response", response("in_progress")}});
    send("response.in_progress", {{"response", response("in_progress")}});
}

void ResponsesWriter::open(ReplyPart::Kind kind) {
    const bool thinking = kind == ReplyPart::Kind::Thinking;
    json item = thinking
        ? json{{"id", new_id_("rs_")}, {"type", "reasoning"}, {"summary", json::array()},
               {"content", json::array()}, {"status", "in_progress"}}
        : json{{"id", new_id_("msg_")}, {"type", "message"}, {"role", "assistant"},
               {"content", json::array()}, {"status", "in_progress"}};
    open_ = kind;
    text_.clear();
    send("response.output_item.added", {{"output_index", output_.size()}, {"item", item}});
    json part = thinking ? json{{"type", "reasoning_text"}, {"text", ""}}
                         : json{{"type", "output_text"}, {"text", ""}, {"annotations", json::array()},
                                {"logprobs", json::array()}};
    send("response.content_part.added", {{"item_id", item["id"]}, {"output_index", output_.size()},
                                         {"content_index", 0}, {"part", part}});
    item["content"].push_back(std::move(part));
    output_.push_back(std::move(item));
}

void ResponsesWriter::close(const char* status) {
    if (!open_) return;
    const bool thinking = *open_ == ReplyPart::Kind::Thinking;
    open_.reset();
    json& item = output_.back();
    const size_t index = output_.size() - 1;
    item["content"][0]["text"] = text_;
    item["status"] = status;
    json done = {{"item_id", item["id"]}, {"output_index", index}, {"content_index", 0}, {"text", text_}};
    if (!thinking) done["logprobs"] = json::array();
    send(thinking ? "response.reasoning_text.done" : "response.output_text.done", std::move(done));
    send("response.content_part.done", {{"item_id", item["id"]}, {"output_index", index},
                                        {"content_index", 0}, {"part", item["content"][0]}});
    send("response.output_item.done", {{"output_index", index}, {"item", item}});
}

void ResponsesWriter::add_call(const ReplyPart& part) {
    ++calls_;
    json item = {{"id", new_id_("fc_")}, {"type", "function_call"}, {"call_id", new_id_("call_")},
                 {"name", part.tool_name}, {"arguments", ""}, {"status", "in_progress"}};
    const size_t index = output_.size();
    send("response.output_item.added", {{"output_index", index}, {"item", item}});
    // In one piece, so that clients never get half of a call
    send("response.function_call_arguments.delta",
         {{"item_id", item["id"]}, {"output_index", index}, {"delta", part.tool_input}});
    send("response.function_call_arguments.done",
         {{"item_id", item["id"]}, {"output_index", index}, {"name", part.tool_name}, {"arguments", part.tool_input}});
    item["arguments"] = part.tool_input;
    item["status"] = "completed";
    send("response.output_item.done", {{"output_index", index}, {"item", item}});
    output_.push_back(std::move(item));
}

void ResponsesWriter::add(const std::vector<ReplyPart>& parts, uint64_t tokens_so_far, bool one_call) {
    for (const auto& part : parts) {
        if (part.kind == ReplyPart::Kind::ToolCall) {
            if (one_call && calls_ > 0) continue;
            close("completed");
            add_call(part);
            continue;
        }
        if (part.text.empty()) continue;
        if (open_ != part.kind) {
            close("completed");
            open(part.kind);
        }
        text_ += part.text;
        const bool thinking = part.kind == ReplyPart::Kind::Thinking;
        if (thinking) reasoning_tokens_ = tokens_so_far;
        json delta = {{"item_id", output_.back()["id"]}, {"output_index", output_.size() - 1},
                      {"content_index", 0}, {"delta", part.text}};
        if (!thinking) delta["logprobs"] = json::array();
        send(thinking ? "response.reasoning_text.delta" : "response.output_text.delta", std::move(delta));
    }
}

json ResponsesWriter::finish(const ResponsesResult& result) {
    const bool failed = !result.error.empty();
    close(failed || result.cut_off ? "incomplete" : "completed");
    response_["model"] = result.model;
    response_["output"] = output_;
    if (failed) {
        response_["error"] = {{"code", result.busy ? "rate_limit_exceeded" : "server_error"},
                              {"message", result.error}};
    } else {
        if (result.cut_off) response_["incomplete_details"] = {{"reason", "max_output_tokens"}};
        else response_["completed_at"] = result.completed_at;
        response_["usage"] = {
            {"input_tokens", result.input_tokens},
            {"input_tokens_details", {{"cached_tokens", result.cached_tokens}, {"cache_write_tokens", 0}}},
            {"output_tokens", result.output_tokens},
            {"output_tokens_details", {{"reasoning_tokens", std::min(reasoning_tokens_, result.output_tokens)}}},
            {"total_tokens", result.input_tokens + result.output_tokens}};
    }
    const char* status = failed ? "failed" : result.cut_off ? "incomplete" : "completed";
    response_["status"] = status;
    send((std::string("response.") + status).c_str(), {{"response", response_}});
    return response_;
}

}  // namespace snapllm
