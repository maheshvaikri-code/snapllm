#include "snapllm/tool_messages.h"

#include "snapllm/reply_parser.h"
#include "snapllm/server_limits.h"

#include <iostream>

using namespace snapllm;
using json = nlohmann::json;

namespace {
int failures = 0;

void check(bool ok, const std::string& what, const std::string& detail = "") {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << ": " << detail << "\n";
}

const json kWeather = json::parse(R"({"type": "function", "function": {"name": "weather",
    "description": "Weather of a city", "parameters": {"type": "object"}}})");
const json kTime = json::parse(R"({"type": "function", "function": {"name": "time"}})");

ToolRequest tools_of(json body, bool expected = true) {
    ToolRequest request;
    std::string error;
    const bool ok = read_openai_tools(body, request, error);
    check(ok == expected && error.empty() == expected, "tools " + body.dump(), error);
    return request;
}

/// "role:content" of each message, or the error.
std::string messages_of(const char* text, const std::string& instructions = "") {
    std::vector<ChatMessageData> messages;
    std::string error;
    if (!read_openai_messages(json::parse(text), instructions, messages, error)) return "error: " + error;
    std::string result;
    for (const auto& message : messages) result += "[" + message.role + ":" + message.content + "]";
    return result;
}

void check_messages(const char* text, const std::string& expected, const std::string& instructions = "") {
    const std::string actual = messages_of(text, instructions);
    check(actual == expected, text, actual);
}

void check_rejected(const char* text) {
    check(messages_of(text).rfind("error: ", 0) == 0, text, "was accepted");
}
}  // namespace

int main() {
    // Tools
    check(tools_of(json::object()).tools.empty(), "no tools");
    check(tools_of({{"tools", nullptr}, {"tool_choice", nullptr}}).tools.empty(), "null");
    const auto two = tools_of({{"tools", {kWeather, kTime}}, {"tool_choice", "auto"}});
    check(two.tools.size() == 2 && !two.required && two.parallel, "two tools");
    check(two.tools[0].description == "Weather of a city" && two.tools[0].parameters == R"({"type":"object"})", "definition");
    check(tools_of({{"tools", {kWeather}}, {"tool_choice", "none"}}).tools.empty(), "none");
    check(tools_of({{"tools", {kWeather}}, {"tool_choice", "required"}}).required, "required");
    check(!tools_of({{"tools", {kWeather}}, {"parallel_tool_calls", false}}).parallel, "one call");
    const auto named = tools_of({{"tools", {kWeather, kTime}}, {"tool_choice", kTime}});
    check(named.required && named.tools.size() == 1 && named.tools[0].name == "time", "named");
    tools_of({{"tools", "weather"}}, false);
    tools_of({{"tools", {"weather"}}}, false);
    tools_of({{"tools", {{{"type", "web_search"}}}}}, false);
    tools_of({{"tools", {{{"type", "function"}, {"function", {{"name", ""}}}}}}}, false);
    tools_of({{"tools", {{{"type", "function"}, {"function", {{"name", "a"}, {"parameters", "x"}}}}}}}, false);
    tools_of({{"tools", json(limits::kMaximumBatchItems + 1, kTime)}}, false);
    tools_of({{"tools", {kWeather}}, {"tool_choice", "always"}}, false);
    tools_of({{"tools", {kWeather}}, {"tool_choice", kTime}}, false);
    tools_of({{"tool_choice", "required"}}, false);
    tools_of({{"tools", {kWeather}}, {"parallel_tool_calls", "no"}}, false);

    // Stop sequences
    for (const auto& [body, expected] : std::vector<std::pair<std::string, std::string>>{
             {"{}", ""}, {R"({"stop": null})", ""}, {R"({"stop": "a b"})", "a b|"},
             {R"({"stop": ["a", "", "b"]})", "a|b|"}, {R"({"stop": []})", ""},
             {R"({"stop": 1})", "error"}, {R"({"stop": ["a", null]})", "error"}, {R"({"stop": {"a": "b"}})", "error"}}) {
        std::vector<std::string> stops;
        std::string error, actual;
        if (read_stop_sequences(json::parse(body), stops, error)) for (const auto& stop : stops) actual += stop + "|";
        else actual = error.empty() ? "no message" : "error";
        check(actual == expected, body + " gives " + actual);
    }

    // Messages
    check_messages(R"([{"content": "a"}, {"role": "assistant", "content": ""}])", "[user:a][assistant:]");
    check_messages(R"([{"role": "developer", "content": [{"type": "text", "text": "a"}, {"type": "text", "text": "b"}]}])",
                   "[system:a\n\nb]");
    check_messages(R"([{"role": "system", "content": "a"}, {"role": "user", "content": "b"}])",
                   "[system:a\n\nTOOLS][user:b]", "TOOLS");
    check_messages(R"([{"role": "user", "content": "b"}])", "[system:TOOLS][user:b]", "TOOLS");
    // Results follow the order of the calls, whatever order they are sent in
    check_messages(R"([{"role": "user", "content": "q"},
        {"role": "assistant", "content": null, "tool_calls": [
            {"id": "1", "type": "function", "function": {"name": "w", "arguments": "{\"c\": \"Oslo\"}"}},
            {"id": "2", "type": "function", "function": {"name": "w", "arguments": ""}}]},
        {"role": "tool", "tool_call_id": "2", "content": "warm"},
        {"role": "tool", "tool_call_id": "1", "content": [{"type": "text", "text": "cold"}]},
        {"role": "user", "content": "thanks"}])",
        "[user:q][assistant:\n```tool_call\n{\"name\": \"w\", \"input\": {\"c\":\"Oslo\"}}\n```\n"
        "\n```tool_call\n{\"name\": \"w\", \"input\": {}}\n```\n]"
        "[user:\nTool Result: cold\n\nTool Result: warm\n][user:thanks]");
    check_messages(R"([{"role": "tool", "content": "lost"}])", "[user:\nTool Result: lost\n]");
    for (const char* bad : {
             "[]", "{}", R"(["a"])", R"([{"role": "user"}])", R"([{"role": "assistant", "content": null}])",
             R"([{"role": 1, "content": "a"}])", R"([{"content": 1}])",
             R"([{"content": [{"type": "image_url", "image_url": {"url": "x"}}]}])",
             R"([{"role": "assistant", "tool_calls": "x"}])",
             R"([{"role": "assistant", "tool_calls": [{"id": "1"}]}])",
             R"([{"role": "assistant", "tool_calls": [{"function": {"name": "a", "arguments": "{"}}]}])",
             R"([{"role": "assistant", "tool_calls": [{"function": {"name": "a", "arguments": "[1]"}}]}])"}) {
        check_rejected(bad);
    }
    const std::string big(limits::kMaximumMessageBytes + 1, 'a');
    check_rejected(json::array({{{"content", big}}}).dump().c_str());

    // The parser reads back what the model is shown
    ReplyParser parser(false, true);
    const auto parts = parser.push(tool_call_text("say \"hi\"", {{"text", "```\nline\n```"}}));
    check(parts.size() == 1 && parts[0].tool_name == "say \"hi\"" &&
              json::parse(parts[0].tool_input)["text"] == "```\nline\n```", "round trip");
    check(tool_instructions({}).empty(), "no instructions");
    check(tool_instructions({{"look", "a\x1F\x1E\x1F picture", "{}"}}).find('\x1E') == std::string::npos, "tools bring no pictures");

    std::cout << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
