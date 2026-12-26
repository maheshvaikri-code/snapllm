#include "snapllm/reply_parser.h"

#include <iostream>
#include <string>
#include <vector>

using namespace snapllm;

namespace {
int failures = 0;

/// "T:" text, "R:" reasoning, "C:" call; pieces of one kind are joined.
std::string parse(const std::string& reply, size_t step, bool thinking = true, bool tools = true) {
    ReplyParser parser(thinking, tools);
    std::vector<ReplyPart> parts;
    const auto add = [&](std::vector<ReplyPart> more) {
        for (auto& part : more) {
            if (!parts.empty() && parts.back().kind == part.kind && part.kind != ReplyPart::Kind::ToolCall) {
                parts.back().text += part.text;
            } else {
                parts.push_back(std::move(part));
            }
        }
    };
    for (size_t i = 0; i < reply.size() && !parser.complete(); i += step) add(parser.push(reply.substr(i, step)));
    add(parser.finish());
    std::string result;
    for (const auto& part : parts) {
        if (!result.empty()) result += "|";
        result += part.kind == ReplyPart::Kind::Text ? "T:" + part.text
                : part.kind == ReplyPart::Kind::Thinking ? "R:" + part.text
                : "C:" + part.tool_name + part.tool_input;
    }
    return result;
}

/// The result must not depend on how the reply is cut into pieces.
void check(const std::string& reply, const std::string& expected, bool thinking = true, bool tools = true) {
    for (const size_t step : {size_t{1}, size_t{2}, size_t{3}, size_t{7}, size_t{1000}}) {
        const std::string actual = parse(reply, step, thinking, tools);
        if (actual == expected) continue;
        ++failures;
        std::cerr << "FAIL step " << step << "\n  reply    " << reply << "\n  expected " << expected
                  << "\n  actual   " << actual << "\n";
    }
}

/// The answer up to the stop sequence, whatever the pieces are. "." marks a found one.
void check_stop(const std::string& reply, const std::vector<std::string>& stops, const std::string& expected) {
    for (const size_t step : {size_t{1}, size_t{2}, size_t{3}, size_t{7}, size_t{1000}}) {
        StopFilter filter(stops);
        std::string actual;
        for (size_t i = 0; i < reply.size(); i += step) actual += filter.push(reply.substr(i, step));
        actual += filter.push(std::string(), true);
        if (filter.complete()) actual += ".";
        if (actual == expected) continue;
        ++failures;
        std::cerr << "FAIL stop, step " << step << "\n  reply    " << reply << "\n  expected " << expected
                  << "\n  actual   " << actual << "\n";
    }
}

/// The same behind the parser, as for requests with tools.
void check_stop_parts(const std::string& reply, const std::string& stop, const std::string& expected) {
    for (const size_t step : {size_t{1}, size_t{4}, size_t{1000}}) {
        ReplyParser parser(true, true);
        StopFilter filter({stop});
        std::string actual;
        const auto add = [&](const std::vector<ReplyPart>& parts) {
            for (const auto& part : parts) {
                actual += part.kind == ReplyPart::Kind::ToolCall ? "[" + part.tool_name + part.tool_input + "]"
                        : part.kind == ReplyPart::Kind::Thinking ? "(" + part.text + ")" : part.text;
            }
        };
        for (size_t i = 0; i < reply.size(); i += step) add(filter.push(parser.push(reply.substr(i, step))));
        add(filter.push(parser.finish(), true));
        if (step < 1000) {  // Reasoning may arrive in several pieces
            for (size_t at; (at = actual.find(")(")) != std::string::npos;) actual.erase(at, 2);
        }
        if (actual == expected) continue;
        ++failures;
        std::cerr << "FAIL stop parts, step " << step << "\n  expected " << expected << "\n  actual   " << actual << "\n";
    }
}
}  // namespace

int main() {
    check_stop("one two three", {}, "one two three");
    check_stop("one two three", {"two"}, "one .");
    check_stop("one two three", {"four", "three", " two"}, "one.");
    check_stop("one tw", {"two"}, "one tw");
    check_stop("aab aaab", {"aaab"}, "aab .");
    check_stop("xabcd", {"abcd", "bc"}, "xa.");
    check_stop("END of it", {"END"}, ".");
    check_stop("\n\nHello\n\nworld", {"\n\n"}, "\n\nHello.");
    check_stop("Gr\xc3\xbc\xc3\x9f" "e", {"\xc3\x9f"}, "Gr\xc3\xbc.");
    check_stop("<think>\na STOP b\n</think>\n\nyes STOP no", {"STOP"}, "<think>\na STOP b\n</think>\n\nyes .");
    check_stop("<think>\na\n\nb\n</think>\n\nyes\n\nno", {"\n\n"}, "<think>\na\n\nb\n</think>\n\nyes.");
    check_stop("<think>\ncut o", {"cut"}, "<think>\ncut o");
    check_stop("<thin> x", {"x"}, "<thin> .");
    check_stop("<th", {"x"}, "<th");

    check_stop_parts("Look at END this", "END", "Look at ");
    check_stop_parts("Look E\n```tool_call\n{\"name\":\"f\",\"input\":{\"a\":\"END\"}}\n```", "END",
                     "Look E[f{\"a\":\"END\"}]");
    check_stop_parts("Look END\n```tool_call\n{\"name\":\"f\"}\n```", "END", "Look ");
    check_stop_parts("<think>END</think>So END", "END", "(END)So ");

    check("", "");
    check("  Hello\n\nworld \n", "T:Hello\n\nworld");
    check("a < b and `x` ``` code ``` <thin", "T:a < b and `x` ``` code ``` <thin");
    check("```python\nprint(1)\n```", "T:```python\nprint(1)\n```");

    check("```tool_call\n{\"name\": \"f\", \"input\": {\"a\": 1}}\n```", "C:f{\"a\":1}");
    check("Let me look.\n\n```tool_call\n{\"name\":\"f\",\"input\":{}}\n```\n", "T:Let me look.|C:f{}");
    check("<tool_call>\n{\"name\":\"f\",\"arguments\":{\"a\":\"b\"}}\n</tool_call>", "C:f{\"a\":\"b\"}");
    check("<tool_call>{\"name\":\"f\",\"arguments\":\"{\\\"a\\\":2}\"}</tool_call>", "C:f{\"a\":2}");
    check("```tool_call\n{\"name\":\"f\"}\n```\n```tool_call\n{\"name\":\"g\",\"input\":null}\n```", "C:f{}|C:g{}");
    check("```tool_call\n{\"name\":\"f\"}\n{\"name\":\"g\"}\n```", "C:f{}");

    // Code blocks, braces and raw line breaks inside the input
    check("```tool_call\n{\"name\":\"w\",\"input\":{\"t\":\"```js\\n{ \\\"x\\\"\\n```\"}}\n```",
          "C:w{\"t\":\"```js\\n{ \\\"x\\\"\\n```\"}");
    check("```tool_call\n{\"name\":\"w\",\"input\":{\"t\":\"a\nb\"}}\n```", "C:w{\"t\":\"a\\nb\"}");

    // What the model makes up after a call is dropped
    check("```tool_call\n{\"name\":\"f\"}\n```\nTool Result: 7", "C:f{}");

    // Broken or cut-off calls stay visible
    check("Hi ```tool_call\n{\"name\":\"f\",\"inp", "T:Hi ```tool_call\n{\"name\":\"f\",\"inp");
    check("```tool_call\n{\"nam\":\"f\"}\n```", "T:```tool_call\n{\"nam\":\"f\"}\n```");
    check("```tool_call", "T:```tool_call");
    check("<tool_call>none</tool_call>", "T:<tool_call>none</tool_call>");
    check("```tool_call\n{\"name\":\"f\",\"input\":[1]}\n```", "T:```tool_call\n{\"name\":\"f\",\"input\":[1]}\n```");

    check("<think>\nhm\n\nok\n</think>\n\nYes.", "R:hm\n\nok|T:Yes.");
    check("<thinking> a </thinking><tool_call>{\"name\":\"f\"}</tool_call>", "R:a|C:f{}");
    check("<think>\n\n</think>\n\nYes.", "T:Yes.");
    check("<think>cut off", "R:cut off");
    check("<think>a <tool_call> b</think>c", "R:a <tool_call> b|T:c");

    check("<think>a</think>b", "T:<think>a</think>b", false, true);
    check("```tool_call\n{\"name\":\"f\"}\n```", "T:```tool_call\n{\"name\":\"f\"}\n```", true, false);

    std::cout << (failures ? "Reply parser tests failed" : "All reply parser tests passed") << std::endl;
    return failures ? 1 : 0;
}
