#include "snapllm/tool_messages.h"

#include "snapllm/json_input.h"
#include "snapllm/chat_pictures.h"
#include "snapllm/server_limits.h"

#include <algorithm>
#include <map>

namespace snapllm {
namespace {

using json = nlohmann::json;

std::string dump(const json& value) {
    return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

/// Clients often send null for a field they do not use.
bool has(const json& object, const char* field) {
    return object.contains(field) && !object[field].is_null();
}

bool read_function_name(const json& holder, std::string& name) {
    if (!holder.is_object() || !holder.contains("function") || !holder["function"].is_object()) return false;
    const json& function = holder["function"];
    if (!function.contains("name") || !function["name"].is_string()) return false;
    name = function["name"].get<std::string>();
    return !name.empty() && name.size() <= limits::kMaximumStringBytes;
}

/// Adds the tool calls of an assistant message to its text. `order` receives the
/// position of each call.
bool add_tool_calls(const json& calls, std::string& text, std::map<std::string, size_t>& order,
                    std::string& error) {
    if (!calls.is_array() || calls.size() > limits::kMaximumBatchItems) {
        error = "'tool_calls' must be an array of at most " +
                std::to_string(limits::kMaximumBatchItems) + " entries";
        return false;
    }
    for (const auto& call : calls) {
        std::string name;
        if (!read_function_name(call, name)) {
            error = "Each entry of 'tool_calls' must have a 'function' with a 'name'";
            return false;
        }
        json input = json::object();
        const json& function = call["function"];
        if (has(function, "arguments")) {
            input = function["arguments"];
            if (input.is_string()) {
                const std::string arguments = input.get<std::string>();
                input = arguments.empty() ? json::object() : parse_json_input(arguments);
            }
        }
        if (!input.is_object()) {
            error = "The 'arguments' of a tool call must be a JSON object";
            return false;
        }
        text += tool_call_text(name, input);
        if (call.contains("id") && call["id"].is_string()) order.emplace(call["id"].get<std::string>(), order.size());
    }
    return true;
}

/// The model has to call a tool; the one with this name if it is not empty.
bool require_tool(const std::string& name, ToolRequest& request, std::string& error) {
    if (!name.empty()) {
        // The model only learns about the tool it has to call
        request.tools.erase(std::remove_if(request.tools.begin(), request.tools.end(),
                                           [&](const ToolDefinition& tool) { return tool.name != name; }),
                            request.tools.end());
    }
    if (request.tools.empty()) {
        error = name.empty() ? "'tool_choice' demands a tool but there are none"
                             : "'tool_choice' names a tool that is not in 'tools'";
        return false;
    }
    request.required = true;
    return true;
}

}  // namespace

bool read_text_content(const json& value, std::string& text) {
    if (value.is_string()) {
        text = without_marks(value.get<std::string>());
        return true;
    }
    if (!value.is_array()) return false;
    text.clear();
    for (const auto& block : value) {
        if (!block.is_object() || block.value("type", json()) != "text" ||
            !block.contains("text") || !block["text"].is_string()) {
            return false;
        }
        if (!text.empty()) text += "\n\n";
        text += without_marks(block["text"].get<std::string>());
    }
    return true;
}

std::string tool_instructions(const std::vector<ToolDefinition>& tools, bool required) {
    if (tools.empty()) return "";
    std::string text = "You have access to the following tools:\n\n";
    for (const auto& tool : tools) {
        text += "Tool: " + tool.name + "\n";
        text += "Description: " + tool.description + "\n";
        if (!tool.parameters.empty()) text += "Parameters: " + tool.parameters + "\n";
        text += "\n";
    }
    text += "To use a tool, respond with a JSON object in this exact format:\n";
    text += "```tool_call\n{\"name\": \"tool_name\", \"input\": {\"param1\": \"value1\"}}\n```\n\n";
    text += required
        ? "You must use a tool now. Respond only with the tool call, without any other text.\n\n"
        : "Only use tools when necessary. If you can answer without tools, do so directly.\n\n";
    return without_marks(std::move(text));
}

std::string tool_call_text(const std::string& name, const json& input) {
    return "\n```tool_call\n{\"name\": " + dump(name) + ", \"input\": " + dump(input) + "}\n```\n";
}

std::string tool_result_text(const std::string& result) {
    return "\nTool Result: " + result + "\n";
}

bool read_openai_tools(const json& body, ToolRequest& request, std::string& error) {
    request = {};
    if (has(body, "tools")) {
        const json& tools = body["tools"];
        if (!tools.is_array() || tools.size() > limits::kMaximumBatchItems) {
            error = "'tools' must be an array of at most " +
                    std::to_string(limits::kMaximumBatchItems) + " entries";
            return false;
        }
        for (const auto& tool : tools) {
            ToolDefinition definition;
            if (!read_function_name(tool, definition.name) || tool.value("type", json("function")) != "function") {
                error = "Each tool must have the type 'function' and a 'function' with a 'name'";
                return false;
            }
            const json& function = tool["function"];
            if (has(function, "description")) {
                if (!function["description"].is_string()) {
                    error = "The 'description' of a tool must be a string";
                    return false;
                }
                definition.description = function["description"].get<std::string>();
            }
            if (has(function, "parameters")) {
                if (!function["parameters"].is_object()) {
                    error = "The 'parameters' of a tool must be a JSON schema object";
                    return false;
                }
                definition.parameters = dump(function["parameters"]);
            }
            if (std::max(definition.description.size(), definition.parameters.size()) > limits::kMaximumMessageBytes) {
                error = "A tool definition exceeds the request limits";
                return false;
            }
            request.tools.push_back(std::move(definition));
        }
    }

    if (has(body, "parallel_tool_calls")) {
        if (!body["parallel_tool_calls"].is_boolean()) {
            error = "'parallel_tool_calls' must be a boolean";
            return false;
        }
        request.parallel = body["parallel_tool_calls"].get<bool>();
    }

    if (!has(body, "tool_choice")) return true;
    const json& choice = body["tool_choice"];
    if (choice == "auto") return true;
    if (choice == "none") {
        request.tools.clear();
        return true;
    }
    std::string name;
    if (choice != "required" && !read_function_name(choice, name)) {
        error = "'tool_choice' must be 'auto', 'none', 'required' or a function";
        return false;
    }
    return require_tool(name, request, error);
}

bool read_anthropic_tool_choice(const json& body, ToolRequest& request, std::string& error) {
    if (!has(body, "tool_choice")) return true;
    const json& choice = body["tool_choice"];
    const json type = choice.is_object() ? choice.value("type", json()) : json();
    const json name = choice.is_object() ? choice.value("name", json()) : json();
    if (type == "auto" || type == "none" || type == "any" || (type == "tool" && name.is_string() && name != "")) {
        if (type == "none") request.tools.clear();
        request.parallel = choice.value("disable_parallel_tool_use", json()) != true;
        if (type == "auto" || type == "none") return true;
        return require_tool(type == "tool" ? name.get<std::string>() : "", request, error);
    }
    error = "'tool_choice' must have the type 'auto', 'any', 'none', or 'tool' with a 'name'";
    return false;
}

bool read_stop_sequences(const json& body, std::vector<std::string>& stops, std::string& error,
                         const char* field) {
    stops.clear();
    if (!has(body, field)) return true;
    const json list = body[field].is_array() ? body[field] : json::array({body[field]});
    bool valid = list.size() <= limits::kMaximumBatchItems;
    for (const auto& stop : list) {
        if (!valid || !stop.is_string() ||
            stop.get_ref<const std::string&>().size() > limits::kMaximumStringBytes) {
            valid = false;
            break;
        }
        if (!stop.get_ref<const std::string&>().empty()) stops.push_back(stop.get<std::string>());
    }
    if (!valid) {
        error = "'" + std::string(field) + "' must be a string or an array of at most " +
                std::to_string(limits::kMaximumBatchItems) + " strings";
    }
    return valid;
}

bool is_known_role(const std::string& role) {
    return role == "system" || role == "developer" || role == "user" || role == "assistant" || role == "tool";
}

bool read_openai_messages(const json& messages, const std::string& instructions,
                          std::vector<ChatMessageData>& result, std::string& error) {
    result.clear();
    if (!messages.is_array() || !limits::is_valid_message_count(messages.size())) {
        error = "'messages' must contain between 1 and " +
                std::to_string(limits::kMaximumMessages) + " entries";
        return false;
    }

    std::map<std::string, size_t> call_order;
    std::vector<std::pair<size_t, ChatMessageData>> tool_results;
    // The results of parallel calls become one message, in the order of the calls:
    // clients may send them in any order, and the model does not see their ids
    const auto add_tool_results = [&] {
        if (tool_results.empty()) return;
        std::stable_sort(tool_results.begin(), tool_results.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        ChatMessageData all{"user", "", {}};
        for (auto& [position, one] : tool_results) {
            all.content += tool_result_text(one.content);
            all.pictures.insert(all.pictures.end(), one.pictures.begin(), one.pictures.end());
        }
        result.push_back(std::move(all));
        tool_results.clear();
    };

    size_t total = instructions.size();
    size_t pictures = 0;
    for (const auto& message : messages) {
        if (!message.is_object()) {
            error = "Each message must be an object";
            return false;
        }
        if (message.contains("role") && !message["role"].is_string()) {
            error = "Each message 'role' must be a string";
            return false;
        }
        std::string role = message.value("role", "user");
        if (!is_known_role(role)) {
            error = "The 'role' of a message must be system, developer, user, assistant or tool";
            return false;
        }
        if (role == "developer") role = "system";
        const bool calls_tools = role == "assistant" && has(message, "tool_calls");

        ChatMessageData read;
        std::string& text = read.content;
        if (has(message, "content")) {
            if (!read_content(message["content"], read, error)) return false;
            if (!read.pictures.empty() && role != "user" && role != "tool") {
                error = "Only messages of the user and results of tools can have pictures";
                return false;
            }
            pictures += read.pictures.size();
            if (pictures > kMaximumChatPictures) {
                error = "A request can have at most " + std::to_string(kMaximumChatPictures) + " pictures";
                return false;
            }
        } else if (!calls_tools) {
            error = "Each message must have 'content'";
            return false;
        }
        if (calls_tools) {
            call_order.clear();
            if (!add_tool_calls(message["tool_calls"], text, call_order, error)) return false;
        }
        if (!limits::is_valid_message_size(text.size(), true) || total > limits::kMaximumPromptBytes ||
            text.size() > limits::kMaximumPromptBytes - total) {
            error = "Message content exceeds the request limits";
            return false;
        }
        total += text.size();

        if (role == "tool") {
            const json id = message.value("tool_call_id", json());
            const auto call = id.is_string() ? call_order.find(id.get<std::string>()) : call_order.end();
            tool_results.emplace_back(call == call_order.end() ? call_order.size() : call->second, std::move(read));
            continue;
        }
        add_tool_results();
        read.role = std::move(role);
        result.push_back(std::move(read));
    }
    add_tool_results();

    if (!instructions.empty()) {
        if (result.front().role == "system") {
            std::string& system = result.front().content;
            system += (system.empty() ? "" : "\n\n") + instructions;
        } else {
            result.insert(result.begin(), {"system", instructions, {}});
        }
    }
    return true;
}

}  // namespace snapllm
