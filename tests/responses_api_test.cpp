#include "snapllm/responses_api.h"

#include <iostream>
#include <map>

using namespace snapllm;
using json = nlohmann::ordered_json;

namespace {
int failures = 0;

void check(bool ok, const std::string& what, const std::string& detail = "") {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << ": " << detail << "\n";
}

json chat_of(const char* body) {
    std::string error;
    const auto request = read_responses_request(json::parse(body), error);
    check(request && error.empty(), std::string("accepted ") + body, error);
    return request ? request->chat : json();
}

void refused(const char* body, const std::string& reason) {
    std::string error;
    check(!read_responses_request(json::parse(body), error) && error.find(reason) != std::string::npos,
          std::string("refused ") + body, error);
}

void check_requests() {
    json chat = chat_of(R"({"model": "m", "input": "Hi", "instructions": "Be brief", "stream": null, "top_k": 3})");
    check(chat["messages"] == json::parse(R"([{"role": "system", "content": "Be brief"}, {"role": "user", "content": "Hi"}])") &&
              chat["max_completion_tokens"] == 4096 && chat["top_k"] == 3 && !chat.contains("stream") &&
              !chat.contains("tools"), "text", chat.dump());

    // The text and calls of a reply are one message, as the model wrote them
    chat = chat_of(R"({"input": [
        {"role": "developer", "content": [{"type": "input_text", "text": "a"}, {"type": "input_text", "text": "b"}]},
        {"type": "message", "role": "user", "content": "Weather?"},
        {"type": "reasoning", "id": "rs_1", "summary": []},
        {"type": "message", "role": "assistant", "content": [{"type": "output_text", "text": "I look", "annotations": []}]},
        {"type": "function_call", "call_id": "c1", "name": "weather", "arguments": "{\"city\":\"Graz\"}"},
        {"type": "function_call", "call_id": "c2", "name": "time", "arguments": ""},
        {"type": "function_call_output", "call_id": "c1", "output": "Sunny"},
        {"type": "function_call_output", "call_id": "c2", "output": [{"type": "input_text", "text": "Noon"}]},
        {"type": "function_call", "call_id": "c3", "name": "time", "arguments": "{}"}]})");
    const json& messages = chat["messages"];
    check(messages.size() == 6 && messages[0]["content"] == "a\n\nb" && messages[2]["content"] == "I look" &&
              messages[2]["tool_calls"].size() == 2 && messages[2]["tool_calls"][0]["id"] == "c1" &&
              messages[2]["tool_calls"][0]["function"]["arguments"] == "{\"city\":\"Graz\"}" &&
              messages[3]["role"] == "tool" && messages[4]["content"] == "Noon" && messages[4]["tool_call_id"] == "c2" &&
              messages[5]["role"] == "assistant" && messages[5]["tool_calls"].size() == 1, "conversation", messages.dump());

    std::string error;
    const auto request = read_responses_request(json::parse(R"({"input": "x", "reasoning": {"effort": "none"},
        "tools": [{"type": "web_search"}, {"type": "function", "name": "f", "parameters": {"type": "object"}, "strict": true}],
        "tool_choice": {"type": "function", "name": "f"}, "temperature": 0,
        "text": {"format": {"type": "json_schema", "name": "n", "strict": true,
                            "schema": {"type": "object", "properties": {"z": {}, "a": {}}}}}})"), error);
    check(request && request->left_out == std::vector<std::string>{"web_search"} && request->chat["tools"].size() == 1 &&
              request->chat["tools"][0]["function"]["name"] == "f" &&
              request->chat["tool_choice"]["function"]["name"] == "f" &&
              request->chat["chat_template_kwargs"]["enable_thinking"] == false &&
              request->chat["response_format"]["json_schema"]["schema"]["properties"].dump() == R"({"z":{},"a":{}})" &&
              request->repeated["tools"].size() == 1 && request->repeated["temperature"] == 0 &&
              request->repeated["store"] == false, "settings", request ? request->chat.dump() : error);

    refused(R"({"input": "x", "previous_response_id": "resp_1"})", "does not store");
    refused(R"({"input": "x", "conversation": "c"})", "does not store");
    refused(R"({"input": "x", "background": true})", "background");
    refused(R"({"input": [{"type": "item_reference", "id": "x"}]})", "does not store");
    refused(R"({"input": [{"role": "user", "content": [{"type": "input_image", "file_id": "x"}]}]})", "does not store files");
    refused(R"({"input": [{"type": "computer_call"}]})", "computer_call");
    for (const char* body : {R"([])", R"({})", R"({"input": []})", R"({"input": 5})", R"({"input": [5]})",
                             R"({"input": [{"role": "robot", "content": "x"}]})", R"({"input": [{"role": "user"}]})",
                             R"({"input": [{"role": "user", "content": [{"type": "input_text"}]}]})",
                             R"({"input": [{"type": 5, "role": "user", "content": 5}]})",
                             R"({"input": [{"type": "reasoning"}]})", R"({"input": [{"type": "function_call"}]})",
                             R"({"input": "x", "tools": 5})", R"({"input": "x", "tools": [5]})",
                             R"({"input": "x", "tool_choice": {"type": "file_search"}})",
                             R"({"input": "x", "text": 5})", R"({"input": "x", "text": {"format": {"type": "xml"}}})",
                             R"({"input": "x", "reasoning": "high"})", R"({"input": "x", "instructions": 5})",
                             R"({"input": "x", "max_output_tokens": 0})", R"({"input": "x", "max_output_tokens": 1.5})"}) {
        refused(body, "");
    }
}

using Kind = ReplyPart::Kind;

void check_replies() {
    std::string error;
    const auto request = *read_responses_request(json::parse(R"({"input": "x"})"), error);
    std::vector<std::pair<std::string, json>> events;
    std::map<std::string, int> ids;
    const auto new_id = [&](const char* prefix) { return prefix + std::to_string(++ids[prefix]); };
    const auto send = [&](const std::string& event, const json& data) { events.emplace_back(event, data); };
    ResponsesResult result;
    result.model = "used";
    result.input_tokens = 10;
    result.cached_tokens = 4;
    result.output_tokens = 9;
    result.completed_at = 77;
    {
        ResponsesWriter writer(request, 55, new_id, send);
        writer.start("asked");
        writer.add({{Kind::Thinking, "Let ", "", ""}}, 1, false);
        writer.add({{Kind::Thinking, "me", "", ""}, {Kind::Text, "Hel", "", ""}}, 5, false);
        writer.add({{Kind::Text, "lo", "", ""}, {Kind::ToolCall, "", "f", R"({"a":1})"}}, 8, false);
        writer.add({{Kind::ToolCall, "", "g", "{}"}}, 9, false);
        const json reply = writer.finish(result);
        check(reply["status"] == "completed" && reply["model"] == "used" && reply["output"].size() == 4 &&
                  reply["output"][0]["content"][0]["text"] == "Let me" && reply["output"][1]["content"][0]["text"] == "Hello" &&
                  reply["output"][2]["arguments"] == R"({"a":1})" && reply["output"][3]["call_id"] == "call_2" &&
                  reply["usage"]["total_tokens"] == 19 && reply["completed_at"] == 77 &&
                  reply["usage"]["output_tokens_details"]["reasoning_tokens"] == 5, "whole reply", reply.dump());

        // What a client puts together from the events is the reply
        json built = json::array();
        for (size_t i = 0; i < events.size(); ++i) {
            const auto& [event, data] = events[i];
            check(data["type"] == event && data["sequence_number"] == i, "numbered events", data.dump());
            if (event == "response.output_item.added") {
                check(data["output_index"] == built.size() && data["item"]["status"] == "in_progress", "new item", data.dump());
                built.push_back(data["item"]);
                continue;
            }
            if (!data.contains("output_index")) continue;
            json& item = built[data["output_index"].get<size_t>()];
            if (event == "response.output_item.done") {
                item["status"] = "completed";
                check(item == data["item"], "finished item", item.dump() + " / " + data.dump());
                continue;
            }
            check(data["item_id"] == item["id"], "event for an item", data.dump());
            if (event == "response.content_part.added") {
                item["content"].push_back(data["part"]);
            } else if (event == "response.output_text.delta" || event == "response.reasoning_text.delta") {
                item["content"][0]["text"] = item["content"][0]["text"].get<std::string>() + data["delta"].get<std::string>();
            } else if (event == "response.function_call_arguments.delta") {
                item["arguments"] = item["arguments"].get<std::string>() + data["delta"].get<std::string>();
            }
        }
        check(built == reply["output"], "events give the reply", built.dump());
        check(events[0].first == "response.created" && events[0].second["response"]["model"] == "asked" &&
                  events[1].first == "response.in_progress" && events.back().first == "response.completed" &&
                  events.back().second["response"] == reply, "first and last events");
    }
    events.clear();
    {
        ResponsesWriter writer(request, 55, new_id, send);
        writer.start("asked");
        writer.add({{Kind::ToolCall, "", "f", "{}"}, {Kind::ToolCall, "", "g", "{}"}}, 1, true);
        check(writer.calls() == 1 && writer.finish(result)["output"].size() == 1, "only one call");
    }
    {
        ResponsesWriter writer(request, 55, new_id, {});
        writer.start("asked");
        writer.add({{Kind::Text, "Half", "", ""}}, 1, false);
        result.cut_off = true;
        const json reply = writer.finish(result);
        check(reply["status"] == "incomplete" && reply["incomplete_details"]["reason"] == "max_output_tokens" &&
                  reply["output"][0]["status"] == "incomplete" && reply["completed_at"].is_null(), "cut off", reply.dump());
    }
    events.clear();
    {
        ResponsesWriter writer(request, 55, new_id, send);
        writer.start("asked");
        result.error = "It broke";
        const json reply = writer.finish(result);
        check(reply["status"] == "failed" && reply["error"]["message"] == "It broke" && reply["usage"].is_null() &&
                  reply["output"].empty() && events.back().first == "response.failed", "failed", reply.dump());
    }
}
}  // namespace

int main() {
    check_requests();
    check_replies();
    std::cout << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
