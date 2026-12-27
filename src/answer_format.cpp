#include "snapllm/answer_format.h"

#include "snapllm/server_limits.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

namespace snapllm {
namespace {

using json = nlohmann::ordered_json;  // The model writes properties in the order of the schema

// Schemas come from clients. These limits keep one from slowing down everybody's chats.
constexpr int kMaxDepth = 32;
constexpr size_t kMaxParts = 1000;
constexpr size_t kMaxProperties = 100;     // Of one object; llama.cpp chains at most 256 rules
constexpr size_t kMaxChoices = 250;        // Of one enum or anyOf
constexpr size_t kMaxGrammarBytes = 256 * 1024;
constexpr int64_t kMaxRepetitions = 1000;  // llama.cpp allows 2000
constexpr int64_t kMaxAllRepetitions = 10000;
constexpr size_t kMaxWays = 250;           // To read what is written so far
constexpr int kMaxToolCalls = 8;

/// Does not end the blank space with a line break: small models would go on forever.
constexpr const char* kCommonRules = R"(ws ::= " "? | "\n" [ \t]{0,20}
char ::= [^"\\\x7F\x00-\x1F] | "\\" (["\\/bfnrt] | "u" ([0-9a-cA-CeEfF] [0-9a-fA-F]{3} | [dD] [0-7] [0-9a-fA-F]{2}))
string ::= "\"" char* "\""
integer ::= "-"? ("0" | [1-9] [0-9]{0,15})
number ::= integer ("." [0-9]{1,15})? ([eE] [-+]? [0-9]{1,2})?
boolean ::= "true" | "false"
null ::= "null"
value ::= object | array | string | number | boolean | null
object ::= "{" ws (string ws ":" ws value ws ("," ws string ws ":" ws value ws)*)? "}"
array ::= "[" ws (value ws ("," ws value ws)*)? "]"
date ::= [0-9]{4} "-" ("0" [1-9] | "1" [0-2]) "-" ("0" [1-9] | [12] [0-9] | "3" [01])
time ::= ([01] [0-9] | "2" [0-3]) ":" [0-5] [0-9] ":" [0-5] [0-9] ("." [0-9]{1,6})? ("Z" | [-+] ([01] [0-9] | "2" [0-3]) ":" [0-5] [0-9])
uuid ::= [0-9a-fA-F]{8} "-" [0-9a-fA-F]{4} "-" [0-9a-fA-F]{4} "-" [0-9a-fA-F]{4} "-" [0-9a-fA-F]{12}
)";

const std::map<std::string, std::string> kFormats = {
    {"date", R"("\"" date "\"")"},
    {"time", R"("\"" time "\"")"},
    {"date-time", R"("\"" date "T" time "\"")"},
    {"uuid", R"("\"" uuid "\"")"},
};

std::string dump(const json& value) {
    return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

/// Text that the model has to write exactly like this.
std::string literal(const std::string& text) {
    std::string result = "\"";
    for (const char c : text) {
        if (c == '\n') result += "\\n";
        else if (c == '"' || c == '\\') (result += '\\') += c;
        else result += c;
    }
    return result + "\"";
}

bool has(const json& object, const char* field) {
    return object.is_object() && object.contains(field) && !object[field].is_null();
}

bool has_type(const json& value, const std::string& type) {
    if (type == "integer") {
        return value.is_number_integer();
    }
    return type == "null" ? value.is_null() : type == "boolean" ? value.is_boolean()
         : type == "number" ? value.is_number() : type == "string" ? value.is_string()
         : type == "array" ? value.is_array() : value.is_object();
}

/// Its message is for the client.
struct SchemaError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/**
 * llama.cpp follows every way to read what is written so far. Choices that begin alike
 * add up, and in a schema that contains itself they would double with each level, so
 * such a schema is refused.
 */
class GrammarBuilder {
public:
    /// The name of a rule for `schema`. References are looked up in `schema` as well.
    std::string add_schema(const json& schema, bool strict) {
        root_ = &schema;
        strict_ = strict;
        references_.clear();
        repeats_itself_ = false;
        unclear_ = false;
        const Rule rule = visit(schema, 0);
        if ((repeats_itself_ && unclear_) || rule.ways > kMaxWays) {
            throw SchemaError("The JSON schema has choices that begin alike. Give each a first property "
                              "that is required and has another name or a 'const'");
        }
        return rule.name;
    }

    std::string add(const std::string& body) {
        const std::string name = "r" + std::to_string(++count_);
        define(name, body);
        return name;
    }

    std::string grammar(const std::string& root) const {
        return "root ::= " + root + "\n" + rules_ + kCommonRules;
    }

private:
    struct Rule {
        std::string name;
        size_t ways = 1;           ///< At most this many ways to read a beginning of it
    };

    void define(const std::string& name, const std::string& body) {
        rules_ += name + " ::= " + body + "\n";
        if (rules_.size() > kMaxGrammarBytes) throw SchemaError("The JSON schema is too large");
    }

    void cannot_enforce(const std::string& what) const {
        if (strict_) {
            throw SchemaError("The JSON schema uses " + what + ", which SnapLLM cannot guarantee. "
                              "Remove it, or set 'strict' to false");
        }
    }

    void check_keywords(const json& schema, const std::set<std::string>& known) const {
        static const std::set<std::string> kNotes = {
            "title", "description", "default", "examples", "$schema", "$id", "$comment", "$defs",
            "definitions", "deprecated", "readOnly", "writeOnly", "discriminator"};
        for (const auto& [name, value] : schema.items()) {
            if (known.count(name) == 0 && kNotes.count(name) == 0) cannot_enforce("'" + name + "'");
        }
    }

    Rule visit(const json& schema, int depth) {
        if (++parts_ > kMaxParts) throw SchemaError("The JSON schema has too many parts");
        if (depth > kMaxDepth) throw SchemaError("The JSON schema is nested too deeply");
        if (schema.is_boolean() && schema.get<bool>()) return {"value"};
        if (!schema.is_object()) throw SchemaError("Each part of a JSON schema must be an object");

        if (schema.contains("$ref")) {
            check_keywords(schema, {"$ref"});
            return visit_reference(schema["$ref"], depth);
        }
        if (schema.contains("const")) {
            check_keywords(schema, {"const", "type"});
            return {add(literal(dump(schema["const"])))};
        }
        if (schema.contains("enum")) {
            check_keywords(schema, {"enum", "type"});
            return visit_enum(schema);
        }
        for (const char* field : {"anyOf", "oneOf", "allOf"}) {
            if (!schema.contains(field)) continue;
            check_keywords(schema, {field, "type"});
            const json& options = schema[field];
            if (!options.is_array() || options.empty() || options.size() > kMaxChoices) {
                throw SchemaError("'" + std::string(field) + "' must be an array of 1 to " +
                                  std::to_string(kMaxChoices) + " schemas");
            }
            if (options.size() > 1 && std::string(field) != "anyOf") {
                cannot_enforce("'" + std::string(field) + "' with several schemas");
                if (std::string(field) == "allOf") return {typed(schema)};
            }
            const bool alike = begin_alike(options);
            std::string body;
            size_t ways = 0;
            for (const auto& option : options) {
                const Rule rule = visit(option, depth + 1);
                body += (body.empty() ? "" : " | ") + rule.name;
                ways = alike ? ways + rule.ways : std::max(ways, rule.ways);
                if (ways > kMaxWays) break;  // Refused in the end
            }
            return {add(body), ways};
        }

        std::vector<std::string> types;
        if (schema.contains("type")) {
            const json list = schema["type"].is_array() ? schema["type"] : json::array({schema["type"]});
            std::set<std::string> seen;
            for (const auto& type : list) {
                static const std::set<std::string> kTypes = {
                    "object", "array", "string", "number", "integer", "boolean", "null"};
                if (!type.is_string() || kTypes.count(type.get<std::string>()) == 0) {
                    throw SchemaError("The JSON schema has an unknown 'type'");
                }
                if (seen.insert(type.get<std::string>()).second) types.push_back(type.get<std::string>());
            }
            if (types.empty()) throw SchemaError("The JSON schema has an unknown 'type'");
        } else if (schema.contains("properties") || schema.contains("required") ||
                   schema.contains("additionalProperties")) {
            types = {"object"};
        } else if (schema.contains("items")) {
            types = {"array"};
        } else {
            check_keywords(schema, {});
            return {"value"};
        }
        check_keywords(schema, {"type", "properties", "required", "additionalProperties", "items", "minItems",
                                "maxItems", "minLength", "maxLength", "format"});
        std::string body;
        size_t ways = 2;  // A number may be an integer
        for (const auto& type : types) {
            const Rule rule = type == "object" ? visit_object(schema, depth)
                            : type == "array" ? visit_array(schema, depth)
                            : type == "string" ? Rule{visit_string(schema)} : Rule{type};
            body += (body.empty() ? "" : " | ") + rule.name;
            ways = std::max(ways, rule.ways);
        }
        return {types.size() == 1 ? body : add(body), ways};
    }

    /// The rule for the type alone, if the rest cannot be used.
    static std::string typed(const json& schema) {
        return has(schema, "type") && schema["type"] == "object" ? "object" : "value";
    }

    const json& find(const std::string& path) const {
        // Never from another place: that would let clients make this server fetch addresses
        if (path.empty() || path[0] != '#') {
            throw SchemaError("'$ref' must point into the same JSON schema, as in '#/$defs/name'");
        }
        const json* found = root_;
        for (size_t begin = 1; begin < path.size();) {
            const size_t end = std::min(path.find('/', begin + 1), path.size());
            std::string name = path[begin] == '/' ? path.substr(begin + 1, end - begin - 1) : "";
            for (const auto& [code, character] : {std::pair("~1", "/"), std::pair("~0", "~")}) {
                for (size_t at = 0; (at = name.find(code, at)) != std::string::npos; ++at) name.replace(at, 2, character);
            }
            if (path[begin] != '/' || !found->is_object() || !found->contains(name)) {
                throw SchemaError("The JSON schema has no '" + path.substr(0, 200) + "'");
            }
            found = &(*found)[name];
            begin = end;
        }
        return *found;
    }

    /// How text for `schema` can begin, as far as that is easy to tell. Text with one of
    /// two beginnings can only be mistaken for the other if one contains the other.
    void beginnings(const json& schema, std::set<std::string>& found, int depth) {
        if (++parts_ > kMaxParts * 10) throw SchemaError("The JSON schema has too many parts");
        if (!schema.is_object() || depth > 8) {
            found.insert("");
        } else if (has(schema, "$ref") && schema["$ref"].is_string()) {
            beginnings(find(schema["$ref"]), found, depth + 1);
        } else if (schema.contains("const")) {
            found.insert(dump(schema["const"]));
        } else if (has(schema, "enum") && schema["enum"].is_array()) {
            for (const auto& value : schema["enum"]) found.insert(dump(value));
        } else if (has(schema, "anyOf") && schema["anyOf"].is_array()) {
            for (const auto& option : schema["anyOf"]) beginnings(option, found, depth + 1);
        } else if (has(schema, "type") && schema["type"] == "object") {
            const json properties = schema.value("properties", json::object());
            const json required = schema.value("required", json::array());
            if (!properties.is_object() || properties.empty() || !required.is_array() ||
                std::find(required.begin(), required.end(), json(properties.begin().key())) == required.end()) {
                found.insert("{");
                return;
            }
            const std::string name = "{" + dump(json(properties.begin().key())) + ":";
            const json& value = properties.begin().value();
            if (value.is_object() && value.contains("const")) found.insert(name + dump(value["const"]));
            else if (has(value, "enum") && value["enum"].is_array()) {
                for (const auto& entry : value["enum"]) found.insert(name + dump(entry));
            } else found.insert(name);
        } else if (has(schema, "type") && schema["type"].is_string()) {
            const std::string type = schema["type"];
            found.insert(type == "array" ? "[" : type == "string" ? "\"" : type == "null" ? "null"
                         : type == "boolean" ? "bool" : "0");
        } else {
            found.insert("");
        }
    }

    bool begin_alike(const json& options) {
        std::vector<std::string> all;
        for (const auto& option : options) {
            std::set<std::string> found;
            beginnings(option, found, 0);
            all.insert(all.end(), found.begin(), found.end());
        }
        std::sort(all.begin(), all.end());
        bool alike = false;
        for (size_t i = 1; i < all.size(); ++i) {
            const std::string& before = all[i - 1];
            if (all[i].compare(0, before.size(), before) != 0) continue;
            alike = true;
            // Only these can contain the whole schema again
            if (before.empty() || before[0] == '{' || before[0] == '[') unclear_ = true;
        }
        return alike;
    }

    Rule visit_reference(const json& reference, int depth) {
        const std::string path = reference.is_string() ? reference.get<std::string>() : "";
        const auto known = references_.find(path);
        if (known != references_.end()) {
            if (known->second.ways == 0) repeats_itself_ = true;  // Not finished yet
            return {known->second.name, std::max<size_t>(known->second.ways, 1)};
        }
        const json& target = find(path);
        const std::string name = "r" + std::to_string(++count_);
        references_[path] = {name, 0};
        const Rule rule = visit(target, depth + 1);
        define(name, rule.name);
        return references_[path] = {name, rule.ways};
    }

    Rule visit_enum(const json& schema) {
        const json& values = schema["enum"];
        if (!values.is_array() || values.empty() || values.size() > kMaxChoices) {
            throw SchemaError("'enum' must be an array of 1 to " + std::to_string(kMaxChoices) + " values");
        }
        const json types = !has(schema, "type") ? json::array()
            : schema["type"].is_array() ? schema["type"] : json::array({schema["type"]});
        std::string body;
        size_t ways = 0;
        for (const auto& value : values) {
            bool fits = types.empty();
            for (const auto& type : types) fits = fits || (type.is_string() && has_type(value, type));
            if (!fits) continue;
            body += (body.empty() ? "" : " | ") + literal(dump(value));
            ++ways;
        }
        if (body.empty()) throw SchemaError("No value of an 'enum' has the right 'type'");
        return {add(body), ways};
    }

    /// "{2,5}" from two keywords, or "*".
    std::string repetitions(const json& schema, const char* least, const char* most, int64_t offset = 0) {
        const auto read = [&](const char* field, int64_t otherwise) {
            if (!schema.contains(field)) return otherwise;
            if (!schema[field].is_number_integer() || schema[field].get<int64_t>() < 0) {
                throw SchemaError("'" + std::string(field) + "' must be a whole number");
            }
            if (schema[field].get<int64_t>() <= kMaxRepetitions) return schema[field].get<int64_t>();
            cannot_enforce("a '" + std::string(field) + "' above " + std::to_string(kMaxRepetitions));
            return otherwise;
        };
        const int64_t low = read(least, 0);
        const int64_t high = read(most, -1);
        if (high >= 0 && high < low) {
            throw SchemaError("'" + std::string(most) + "' must not be below '" + std::string(least) + "'");
        }
        repetitions_ += std::max(low, high);
        if (repetitions_ > kMaxAllRepetitions) throw SchemaError("The lengths in the JSON schema add up to too much");
        const auto text = [&](int64_t value) { return std::to_string(std::max<int64_t>(value - offset, 0)); };
        return "{" + text(low) + "," + (high < 0 ? "" : text(high)) + "}";
    }

    std::string visit_string(const json& schema) {
        const bool sized = schema.contains("minLength") || schema.contains("maxLength");
        if (has(schema, "format")) {
            const auto format = schema["format"].is_string() ? kFormats.find(schema["format"]) : kFormats.end();
            if (format == kFormats.end()) cannot_enforce("the 'format' " + dump(schema["format"]).substr(0, 100));
            else if (sized) cannot_enforce("a length together with a 'format'");
            if (format != kFormats.end()) return add(format->second);
        }
        if (!sized) return "string";
        return add("\"\\\"\" char" + repetitions(schema, "minLength", "maxLength") + " \"\\\"\"");
    }

    Rule visit_array(const json& schema, int depth) {
        const Rule rule = schema.contains("items") ? visit(schema["items"], depth + 1) : Rule{"value"};
        const std::string& item = rule.name;
        const std::string more = "(\",\" ws " + item + " ws)" + repetitions(schema, "minItems", "maxItems", 1);
        const bool may_be_empty = !schema.contains("minItems") || schema["minItems"] == 0;
        if (schema.contains("maxItems") && schema["maxItems"] == 0) return {add("\"[\" ws \"]\"")};
        const std::string items = item + " ws " + more;
        return {add("\"[\" ws " + (may_be_empty ? "(" + items + ")?" : items) + " \"]\""), rule.ways};
    }

    Rule visit_object(const json& schema, int depth) {
        size_t ways = 1;
        struct Property {
            std::string rule;      // Name and value
            bool required;
        };
        std::vector<Property> properties;
        std::set<std::string> required;
        if (schema.contains("required")) {
            if (!schema["required"].is_array()) throw SchemaError("'required' must be an array of names");
            for (const auto& name : schema["required"]) {
                if (!name.is_string()) throw SchemaError("'required' must be an array of names");
                required.insert(name.get<std::string>());
            }
        }
        const auto add_property = [&](const std::string& name, const Rule& value) {
            ways = std::max(ways, value.ways);
            if (properties.size() >= kMaxProperties) {
                throw SchemaError("An object in the JSON schema has more than " +
                                  std::to_string(kMaxProperties) + " properties");
            }
            properties.push_back({add(literal(dump(json(name))) + " ws \":\" ws " + value.name + " ws"),
                                  required.erase(name) > 0});
        };
        if (schema.contains("properties")) {
            if (!schema["properties"].is_object()) throw SchemaError("'properties' must be an object");
            for (const auto& [name, value] : schema["properties"].items()) add_property(name, visit(value, depth + 1));
        }

        const bool closed = schema.contains("additionalProperties") && schema["additionalProperties"] == false;
        const Rule other = schema.contains("additionalProperties") && !closed
            ? visit(schema["additionalProperties"], depth + 1) : Rule{"value"};
        const auto missing = required;
        for (const auto& name : missing) {
            if (closed) throw SchemaError("'required' has a name that is not in 'properties'");
            add_property(name, other);
        }
        if (properties.empty()) {
            if (closed) return {add("\"{\" ws \"}\"")};
            if (other.name == "value") return {"object"};
            const std::string pair = add("string ws \":\" ws " + other.name + " ws");
            return {add("\"{\" ws (" + pair + " (\",\" ws " + pair + ")*)? \"}\""), other.ways};
        }

        // In their order, and nothing else, which every such schema allows. Two rules for
        // each property, built from the last: with and without another one before it.
        std::string first = "\"}\"";
        std::string next = "\"}\"";
        for (size_t i = properties.size(); i-- > 0;) {
            const auto& [rule, needed] = properties[i];
            first = add(rule + " " + next + (needed ? "" : " | " + first));
            next = add("\",\" ws " + rule + " " + next + (needed ? "" : " | " + next));
        }
        return {add("\"{\" ws " + first), ways};
    }

    const json* root_ = nullptr;
    bool strict_ = false;
    std::string rules_;
    std::map<std::string, Rule> references_;
    bool repeats_itself_ = false;  ///< The schema contains itself
    bool unclear_ = false;         ///< Some objects or arrays begin alike
    int64_t repetitions_ = 0;
    size_t parts_ = 0;
    int count_ = 0;
};

/// A rule for one or more calls, written as the prompt asks for.
std::string tool_calls_rule(GrammarBuilder& builder, const ToolRequest& request) {
    std::string calls;
    for (const auto& tool : request.tools) {
        std::string input = "object";
        json schema = json::parse(tool.parameters, nullptr, false);
        if (schema.is_object() && !schema.empty()) {
            if (!schema.contains("type") && !schema.contains("$ref") && !schema.contains("anyOf")) schema["type"] = "object";
            GrammarBuilder with_input = builder;
            try {
                input = with_input.add_schema(schema, false);
                builder = with_input;
            } catch (const SchemaError&) {
                // Such tools worked before; any object is still better than free text
            }
        }
        calls += (calls.empty() ? "" : " | ") +
            builder.add(literal("```tool_call\n") + " \"{\" ws \"\\\"name\\\"\" ws \":\" ws " +
                        literal(dump(json(tool.name))) + " ws \",\" ws \"\\\"input\\\"\" ws \":\" ws " + input +
                        " ws \"}\" " + literal("\n```"));
    }
    const std::string call = builder.add(calls);
    return request.parallel
        ? builder.add(call + " (\"\\n\" " + call + "){0," + std::to_string(kMaxToolCalls - 1) + "}") : call;
}

/// What the client asked for, however it wrote it.
struct Wanted {
    bool json_only = false;
    std::optional<json> schema;
    bool strict = false;
};

bool make_format(const Wanted& wanted, const ToolRequest& tools, AnswerFormat& format, std::string& error) {
    if (!wanted.json_only && !tools.required) return true;
    try {
        GrammarBuilder builder;
        std::string root;
        if (tools.required) {
            root = tool_calls_rule(builder, tools);
        } else {
            root = wanted.schema ? builder.add_schema(*wanted.schema, wanted.strict) : "object";
            format.instructions = tools.tools.empty() ? "Answer" : "Unless you call a tool, answer";
            format.instructions += " only with JSON, without any other text.";
            if (wanted.schema) format.instructions += " It must match this JSON schema:\n" + dump(*wanted.schema);
            if (!tools.tools.empty()) root += " | " + tool_calls_rule(builder, tools);
        }
        format.grammar = builder.grammar(root);
    } catch (const SchemaError& problem) {
        error = problem.what();
        return false;
    }
    return true;
}

bool read_schema(const json& holder, Wanted& wanted, std::string& error) {
    if (!has(holder, "schema") || !holder["schema"].is_object()) {
        error = "A format of the type 'json_schema' needs a 'schema' object";
        return false;
    }
    if (dump(holder["schema"]).size() > limits::kMaximumStringBytes) {
        error = "The JSON schema is too large";
        return false;
    }
    wanted.json_only = true;
    wanted.schema = holder["schema"];
    return true;
}

std::string forwarded_schema(const json& name, const Wanted& wanted) {
    return dump({{"type", "json_schema"},
                 {"json_schema", {{"name", name}, {"strict", wanted.strict}, {"schema", *wanted.schema}}}});
}

}  // namespace

std::optional<std::string> schema_grammar(const json& schema, bool strict, std::string& error) {
    AnswerFormat format;
    Wanted wanted;
    wanted.json_only = true;
    wanted.schema = schema;
    wanted.strict = strict;
    if (!make_format(wanted, {}, format, error)) return std::nullopt;
    return format.grammar;
}

bool read_openai_format(const json& body, const ToolRequest& tools, AnswerFormat& format, std::string& error) {
    format = {};
    Wanted wanted;
    if (has(body, "response_format")) {
        const json& asked = body["response_format"];
        const json type = asked.is_object() ? asked.value("type", json()) : json();
        if (type == "json_object") {
            wanted.json_only = true;
            format.forwarded = R"({"type":"json_object"})";
        } else if (type == "json_schema") {
            const json holder = asked.value("json_schema", json());
            if (has(holder, "strict") && !holder["strict"].is_boolean()) {
                error = "'strict' must be a boolean";
                return false;
            }
            if (!read_schema(holder, wanted, error)) return false;
            wanted.strict = has(holder, "strict") && holder["strict"].get<bool>();
            const bool named = has(holder, "name") && holder["name"].is_string();
            format.forwarded = forwarded_schema(named ? holder["name"] : json("answer"), wanted);
        } else if (type != "text") {
            error = "'response_format' must have the type 'text', 'json_object' or 'json_schema'";
            return false;
        }
    }
    // Tool calls are text for other servers, and would not fit
    if (!tools.tools.empty()) format.forwarded.clear();
    return make_format(wanted, tools, format, error);
}

bool read_anthropic_format(const json& body, const ToolRequest& tools, AnswerFormat& format, std::string& error) {
    format = {};
    Wanted wanted;
    if (has(body, "output_config") && has(body["output_config"], "format")) {
        const json& asked = body["output_config"]["format"];
        if (!asked.is_object() || asked.value("type", json()) != "json_schema") {
            error = "'output_config.format' must have the type 'json_schema'";
            return false;
        }
        if (!read_schema(asked, wanted, error)) return false;
        wanted.strict = true;
        if (tools.tools.empty()) format.forwarded = forwarded_schema("answer", wanted);
    }
    return make_format(wanted, tools, format, error);
}

}  // namespace snapllm
