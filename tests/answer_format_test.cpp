#include "snapllm/answer_format.h"

#include "llama-grammar.h"

#include <chrono>
#include <iostream>
#include <memory>

using namespace snapllm;
using json = nlohmann::ordered_json;

namespace {
int failures = 0;

void check(bool ok, const std::string& what, const std::string& detail = "") {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << ": " << detail << "\n";
}

struct Deleter {
    void operator()(llama_grammar* grammar) const { llama_grammar_free_impl(grammar); }
};
using Grammar = std::unique_ptr<llama_grammar, Deleter>;

/// As llama.cpp reads it; null if it does not accept it.
Grammar load(const std::string& text) {
    return Grammar(llama_grammar_init_impl(nullptr, text.c_str(), "root", false, nullptr, 0, nullptr, 0));
}

enum class Fit { No, Unfinished, Complete };

Fit fit(const std::string& grammar_text, const std::string& answer, size_t* ways = nullptr) {
    const Grammar grammar = load(grammar_text);
    check(grammar != nullptr, "grammar is valid", grammar_text);
    if (!grammar) return Fit::No;
    try {
        for (const char c : answer) {
            llama_grammar_accept_str(*grammar, std::string(1, c));
            if (ways) *ways = std::max(*ways, llama_grammar_get_stacks(grammar.get()).size());
        }
    } catch (const std::exception&) {
        return Fit::No;
    }
    for (const auto& stack : llama_grammar_get_stacks(grammar.get())) {
        if (stack.empty()) return Fit::Complete;
    }
    return Fit::Unfinished;
}

void test_answers(const std::string& schema, const std::vector<std::string>& good, const std::vector<std::string>& bad) {
    std::string error;
    const auto grammar = schema_grammar(json::parse(schema), true, error);
    check(grammar.has_value(), "schema " + schema, error);
    if (!grammar) return;
    for (const auto& answer : good) {
        check(json::accept(answer), "test answer is JSON", answer);
        check(fit(*grammar, answer) == Fit::Complete, "allows " + answer, schema);
    }
    for (const auto& answer : bad) check(fit(*grammar, answer) != Fit::Complete, "refuses " + answer, schema);
}

void test_refused(const std::string& schema, const std::string& reason, bool strict = true) {
    std::string error;
    check(!schema_grammar(json::parse(schema), strict, error), "refuses the schema " + schema.substr(0, 200));
    check(error.find(reason) != std::string::npos, "says why", error);
}

AnswerFormat format_of(const std::string& body, const std::string& expected_error = "") {
    AnswerFormat format;
    ToolRequest tools;
    std::string error;
    check(read_openai_tools(nlohmann::json::parse(body), tools, error), "tools", error);
    const bool ok = read_openai_format(json::parse(body), tools, format, error);
    check(ok == expected_error.empty() && error.find(expected_error) != std::string::npos, "format " + body, error);
    return format;
}
}  // namespace

int main() {
    test_answers(R"({"type": "object", "properties": {"zeta": {"type": "string"}, "age": {"type": "integer"},
                     "tags": {"type": "array", "items": {"type": "string"}}},
                     "required": ["zeta", "age"], "additionalProperties": false})",
                 {R"({"zeta":"a","age":3})", R"({ "zeta": "é\n\u00e9\"", "age": -10, "tags": ["x", "y"] })",
                  "{\n  \"zeta\": \"\",\n  \"age\": 0,\n  \"tags\": []\n}"},
                 {R"({"age":3,"zeta":"a"})", R"({"zeta":"a"})", R"({"zeta":"a","age":3.5})", R"({"zeta":"a","age":03})",
                  R"({"zeta":"a","age":3,"more":1})", R"({"zeta":"a","age":3,})", R"({"zeta":"a","age":3} ok)",
                  "{\"zeta\":\"\n\",\"age\":3}", R"({"zeta":"\ud800","age":3})", R"(Sure: {"zeta":"a","age":3})", ""});
    test_answers(R"({"type": "object", "properties": {"a": {"type": "null"}, "b": {"type": "boolean"}, "c": {"type": "number"}}})",
                 {"{}", R"({"a":null})", R"({"b":true})", R"({"c":1.5e-3})", R"({"a":null,"c":2})", R"({"b":false,"c":0})"},
                 {R"({"c":1,"a":null})", R"({"c":1e999})", R"({,"c":1})", R"({"a":null "c":1})"});
    test_answers(R"({"enum": ["red", "dark \"blue\"", 5, null]})", {R"("red")", R"("dark \"blue\"")", "5", "null"},
                 {R"("green")", "red", "50"});
    test_answers(R"({"type": "string", "enum": ["a", 5]})", {R"("a")"}, {"5"});
    test_answers(R"({"const": {"a": [1, "é"]}})", {R"({"a":[1,"é"]})"}, {R"({"a":[1]})"});
    test_answers(R"({"type": "array", "items": {"type": "integer"}, "minItems": 2, "maxItems": 3})",
                 {"[1,2]", "[1, 2, 3]"}, {"[]", "[1]", "[1,2,3,4]"});
    test_answers(R"({"type": "array", "items": {"type": "integer"}, "maxItems": 1})", {"[]", "[1]"}, {"[1,2]"});
    test_answers(R"({"type": "array", "maxItems": 0})", {"[]"}, {"[1]"});
    test_answers(R"({"type": "string", "minLength": 2, "maxLength": 3})", {R"("ab")", R"("éöü")"}, {R"("a")", R"("abcd")"});
    test_answers(R"({"type": ["string", "null"]})", {R"("a")", "null"}, {"1"});
    test_answers(R"({"type": "string", "format": "date-time"})", {R"("2026-01-30T09:12:44Z")", R"("2026-01-30T09:12:44.5+02:00")"},
                 {R"("2026-13-30T09:12:44Z")", R"("today")"});
    test_answers(R"({"type": "string", "format": "uuid"})", {R"("123e4567-e89b-12d3-a456-426614174000")"}, {R"("123")"});
    test_answers(R"({"type": "object", "additionalProperties": {"type": "integer"}})", {"{}", R"({"a":1,"b":2})"}, {R"({"a":"b"})"});
    test_answers(R"({"type": "object", "required": ["a"]})", {R"({"a":[1]})"}, {"{}"});
    test_answers(R"({})", {"{}", "[1,{\"a\":[true]}]", "3"}, {"x"});
    // References, also to itself: a list and a tree
    test_answers(R"({"$ref": "#/$defs/a~1b", "$defs": {"a/b": {"type": "object", "properties": {"v": {"type": "integer"},
                     "next": {"anyOf": [{"$ref": "#/$defs/a~1b"}, {"type": "null"}]}}, "required": ["v", "next"]}}})",
                 {R"({"v":1,"next":{"v":2,"next":null}})"}, {R"({"v":1,"next":{"v":2}})"});
    test_answers(R"({"anyOf": [{"type": "object", "properties": {"kind": {"const": "leaf"}}, "required": ["kind"]},
                     {"type": "object", "properties": {"kind": {"const": "node"}, "left": {"$ref": "#"}, "right": {"$ref": "#"}},
                      "required": ["kind", "left", "right"]}]})",
                 {R"({"kind":"node","left":{"kind":"leaf"},"right":{"kind":"leaf"}})"}, {R"({"kind":"node"})"});

    // What cannot be guaranteed is refused, or left to the model
    for (const char* rule : {R"("pattern": "^a")", R"("format": "email")", R"("maxLength": 5000)"}) {
        const std::string schema = std::string(R"({"type": "string", )") + rule + "}";
        test_refused(schema, "cannot guarantee");
        std::string error;
        const auto grammar = schema_grammar(json::parse(schema), false, error);
        check(grammar && fit(*grammar, R"("b")") == Fit::Complete, "not strict", error);
    }
    test_refused(R"({"type": "integer", "minimum": 3})", "'minimum'");
    test_refused(R"({"oneOf": [{"type": "string"}, {"type": "null"}]})", "'oneOf'");
    for (const bool strict : {true, false}) {
        test_refused(R"({"type": "text"})", "unknown 'type'", strict);
        test_refused(R"({"$ref": "https://example.com/schema.json"})", "same JSON schema", strict);
        test_refused(R"({"$ref": "#/$defs/none"})", "has no '#/$defs/none'", strict);
        test_refused(R"({"type": "object", "required": ["a"], "additionalProperties": false})", "'required'", strict);
        test_refused(R"({"type": "array", "minItems": 3, "maxItems": 2})", "must not be below", strict);
        test_refused(R"({"anyOf": []})", "'anyOf'", strict);
        test_refused(R"({"properties": {"a": false}})", "must be an object", strict);
    }

    // Made to take long
    json deep = json::object();
    for (int i = 0; i < 100; ++i) deep = {{"type", "array"}, {"items", deep}};
    test_refused(deep.dump(), "too deeply");
    json wide = {{"type", "object"}};
    for (int i = 0; i < 101; ++i) wide["properties"]["p" + std::to_string(i)] = {{"type", "string"}};
    test_refused(wide.dump(), "more than 100");
    test_refused(R"({"anyOf": [{"type": "array", "items": {"$ref": "#"}},
                               {"type": "array", "items": {"$ref": "#"}, "minItems": 1}]})", "begin alike");
    json doubling = {{"$ref", "#/$defs/d0"}};
    for (int i = 0; i < 10; ++i) {
        const json next = {{"$ref", "#/$defs/d" + std::to_string(i + 1)}};
        doubling["$defs"]["d" + std::to_string(i)] = {{"anyOf", {{{"type", "array"}, {"items", next}},
                                                                 {{"type", "array"}, {"items", next}, {"minItems", 1}}}}};
    }
    doubling["$defs"]["d10"] = {{"type", "string"}};
    test_refused(doubling.dump(), "begin alike");
    json lengths = {{"type", "object"}};
    for (int i = 0; i < 50; ++i) lengths["properties"]["p" + std::to_string(i)] = {{"type", "string"}, {"maxLength", 1000}};
    test_refused(lengths.dump(), "add up");
    std::string error;
    // llama.cpp refuses what contains only itself; that must not end the program
    if (const auto circle = schema_grammar(json::parse(R"({"$ref": "#"})"), true, error)) {
        check(!load(*circle), "a circle is refused by llama.cpp");
    }

    // The largest allowed ones stay quick
    json large = {{"type", "object"}};
    for (int i = 0; i < 100; ++i) {
        json choices = json::array();
        for (int k = 0; k < 9; ++k) choices.push_back("value " + std::to_string(k));
        large["properties"]["p" + std::to_string(i)] = {{"enum", choices}};
    }
    const auto large_grammar = schema_grammar(large, true, error);
    check(large_grammar.has_value(), "large schema", error);
    const auto start = std::chrono::steady_clock::now();
    size_t ways = 0;
    if (large_grammar) check(fit(*large_grammar, R"({"p99":"value 8"})", &ways) == Fit::Complete, "large answer");
    const auto took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    check(ways < 300, "ways", std::to_string(ways));
    check(took < 2000, "time", std::to_string(took) + " ms");

    // Requests
    check(format_of(R"({"response_format": {"type": "text"}})").grammar.empty(), "text");
    check(format_of(R"({"response_format": null})").grammar.empty(), "null");
    const auto object = format_of(R"({"response_format": {"type": "json_object"}})");
    check(fit(object.grammar, R"({"a": [1, {"b": null}]})") == Fit::Complete && fit(object.grammar, "[1]") == Fit::No, "json_object");
    check(object.instructions.find("only with JSON") != std::string::npos && !object.forwarded.empty(), "json_object details");
    const auto schema = format_of(R"({"response_format": {"type": "json_schema", "json_schema": {"name": "n", "strict": true,
        "schema": {"type": "object", "properties": {"z": {"type": "integer"}, "a": {"type": "integer"}}, "required": ["z", "a"]}}}})");
    check(fit(schema.grammar, R"({"z":1,"a":2})") == Fit::Complete, "json_schema");
    check(schema.instructions.find(R"("z":{"type":"integer"},"a")") != std::string::npos, "order of the properties", schema.instructions);
    check(schema.forwarded.find(R"("strict":true)") != std::string::npos, "forwarded", schema.forwarded);
    format_of(R"({"response_format": "json"})", "'response_format'");
    format_of(R"({"response_format": {"type": "json_schema", "json_schema": {"name": "n"}}})", "'schema'");

    // Tools
    const std::string tools = R"("tools": [{"type": "function", "function": {"name": "weather", "parameters":
        {"type": "object", "properties": {"city": {"type": "string"}}, "required": ["city"]}}},
        {"type": "function", "function": {"name": "time"}}])";
    const std::string call = "```tool_call\n{\"name\": \"weather\", \"input\": {\"city\": \"Rome\"}}\n```";
    const auto required = format_of("{" + tools + R"(, "tool_choice": "required"})");
    check(fit(required.grammar, call) == Fit::Complete && fit(required.grammar, call + "\n" + call) == Fit::Complete, "required");
    check(fit(required.grammar, "I think") == Fit::No, "no other text");
    check(fit(required.grammar, "```tool_call\n{\"name\": \"weather\", \"input\": {}}\n```") == Fit::No, "arguments are needed");
    const auto single = format_of("{" + tools + R"(, "tool_choice": "required", "parallel_tool_calls": false})");
    check(fit(single.grammar, call) == Fit::Complete && fit(single.grammar, call + "\n" + call) == Fit::No, "one call");
    const auto both = format_of("{" + tools + R"(, "response_format": {"type": "json_object"}})");
    check(fit(both.grammar, call) == Fit::Complete && fit(both.grammar, "{}") == Fit::Complete &&
          fit(both.grammar, "Hi") == Fit::No && both.forwarded.empty(), "tools and a format");
    check(format_of("{" + tools + "}").grammar.empty(), "tools alone");

    if (failures == 0) std::cout << "All answer format tests passed\n";
    return failures == 0 ? 0 : 1;
}
