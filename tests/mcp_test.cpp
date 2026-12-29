#include "snapllm/mcp.h"
#include "snapllm/tool_servers_file.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>

using namespace snapllm;
using json = nlohmann::json;

namespace {
int failures = 0;
void check(bool passed, const std::string& what, const std::string& detail = "") {
    if (passed) return;
    ++failures;
    std::cerr << "FAIL " << what << " " << detail << "\n";
}

void test_replies() {
    const std::string json_reply = "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"a\":1}}";
    mcp::ReplyReader whole(2);
    check(!whole.read(json_reply) && whole.read(json_reply, true) && (*whole.reply())["result"]["a"] == 1, "one object");

    // In pieces of every size, with other messages before it and Windows line ends
    const std::string stream = ": hello\r\n\r\nevent: message\r\ndata: {\"jsonrpc\":\"2.0\",\"method\":\"notifications/progress\"}\r\n\r\n"
        "data: {\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"sampling/createMessage\"}\n\n"
        "data: {\"jsonrpc\":\"2.0\",\"id\":7,\"result\":{}}\n\n"
        "data:{\"jsonrpc\":\"2.0\",\ndata: \"id\":2,\"result\":{\"b\":2}}\n\ndata: {\"id\":2,\"result\":{\"b\":3}}\n\n";
    for (size_t step = 1; step < stream.size(); ++step) {
        mcp::ReplyReader reader(2);
        size_t end = 0;
        while (end < stream.size() && !reader.read(stream.substr(0, end = std::min(end + step, stream.size())))) {}
        check(reader.reply() && (*reader.reply())["result"]["b"] == 2, "a stream", std::to_string(step));
    }
    mcp::ReplyReader cut(2);
    check(!cut.read("data: {\"id\":2,\"res", true) && !cut.read("", true), "cut off");
    mcp::ReplyReader last(2);
    check(last.read("data: {\"id\":2,\"error\":{\"code\":1}}\n", true), "without an empty line at the end");
    mcp::ReplyReader list(2);
    check(list.read("[{\"method\":\"x\"},{\"id\":2,\"result\":{\"c\":4}}]", true) && (*list.reply())["result"]["c"] == 4, "in a list");

    // One byte at a time must not take longer and longer
    for (const std::string& begin : {std::string("data: "), std::string()}) {
        const auto start = std::chrono::steady_clock::now();
        mcp::ReplyReader slow(2);
        std::string body = begin;
        for (int i = 0; i < 1000000; ++i) {
            body += begin.empty() ? ' ' : 'x';
            slow.read(body);
        }
        check(std::chrono::steady_clock::now() - start < std::chrono::seconds(5), "a million pieces", begin);
    }
}

void test_tools() {
    std::vector<mcp::OfferedTool> tools;
    const json schema = {{"type", "object"}};
    check(mcp::read_tools({{"tools", {{{"name", "a.b"}, {"description", "A"}, {"inputSchema", schema}}, {{"name", "a_b"}, {"inputSchema", schema}},
                                      {{"name", std::string(60, 'x')}, {"inputSchema", schema}}, {{"name", "two words"}, {"inputSchema", schema}},
                                      {{"name", "none"}}, {{"name", "long"}, {"description", std::string(9000, 'x')}, {"inputSchema", schema}},
                                      {{"name", "head"}, {"inputSchema", {{"properties", {{"x", {{"x-mcp-header", "X"}}}}}}}}, 5}}}, "srv", tools) &&
              tools.size() == 7, "a list", std::to_string(tools.size()));
    check(tools[0].problem.empty() && tools[0].tool.description == "A" && tools[0].tool.parameters == schema, "a tool");
    for (size_t i = 1; i < tools.size(); ++i) check(!tools[i].problem.empty(), "a tool that cannot be used", tools[i].tool.name);
    check(!mcp::read_tools(json::array(), "srv", tools) && !mcp::read_tools({{"tools", 1}}, "srv", tools), "no list");
    check(mcp::shown_name("srv", "a.b/c") == "srv__a_b_c" && mcp::shown_name(std::string(32, 'a'), std::string(31, 'b')).empty(), "names");

    std::vector<mcp::OfferedTool> many;
    json big = json::array();
    for (int i = 0; i < 50; ++i) big.push_back({{"name", "t" + std::to_string(i)}, {"inputSchema", {{"x", std::string(60000, 'x')}}}});
    check(mcp::read_tools({{"tools", big}}, "srv", many) && many.size() == 50 && many[0].problem.empty() && !many[49].problem.empty(), "too much in all");

    const json clean = mcp::clean_result({{"content", {{{"type", "text"}, {"text", "x"}, {"_meta", 1}}, 5, {{"text", "no type"}}}},
                                          {"_meta", 1}, {"structuredContent", {{"y", 2}}}});
    check(clean == json{{"content", {{{"type", "text"}, {"text", "x"}}}}, {"isError", false}, {"structuredContent", {{"y", 2}}}}, "a result", clean.dump());
    check(mcp::clean_result({{"resultType", "input_required"}})["isError"] == true && mcp::clean_result(json())["isError"] == true, "no result");
}

void test_requests() {
    const json old = mcp::request(2, "tools/call", {{"name", "x"}}, "2025-06-18");
    check(!old["params"].contains("_meta") && mcp::headers(old, "2025-06-18", "s").size() == 3, "older version");
    const json now = mcp::request(2, "tools/call", {{"name", "x"}}, mcp::kNewVersion);
    const auto headers = mcp::headers(now, mcp::kNewVersion, "");
    check(now["params"]["_meta"]["io.modelcontextprotocol/protocolVersion"] == mcp::kNewVersion && headers.size() == 4 &&
              headers[3].second == "x", "new version");
    check(!mcp::request(1, "notifications/initialized", json::object(), "2025-06-18").contains("id"), "a notification");

    // What SnapLLM sends, SnapLLM understands
    std::map<std::string, std::string> sent(headers.begin(), headers.end());
    const auto header = [&](const char* name) { return sent.count(name) ? sent[name] : std::string(); };
    json id;
    mcp::Problem problem;
    const auto read = mcp::read_request(now.dump(), header, id, problem);
    check(read && read->new_version && read->method == "tools/call" && id == 2, "read again", problem.message);
    sent["Mcp-Name"] = "y";
    check(!mcp::read_request(now.dump(), header, id, problem) && problem.code == -32020, "another name in the header");
    sent.clear();
    const auto code = [&](const std::string& body) { return mcp::read_request(body, header, id, problem) ? 0 : problem.code; };
    check(code("{") == -32700 && code("[]") == -32600 && code("{}") == -32600 && code("5") == -32600, "not a request");
    check(code("{\"jsonrpc\":\"2.0\",\"id\":null,\"method\":\"x\"}") == -32600 && code("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"x\",\"params\":[]}") == -32602 &&
              code("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"x\",\"params\":{\"_meta\":5}}") == 0, "strange requests");
    sent["MCP-Protocol-Version"] = "1999-01-01";
    check(code(old.dump()) == -32022 && problem.data["supported"].size() == 3, "an unknown version");
    check(mcp::greeting({{"protocolVersion", "2025-06-18"}})["protocolVersion"] == "2025-06-18" &&
              mcp::greeting({{"protocolVersion", "x"}})["protocolVersion"] == "2025-11-25" &&
              mcp::greeting({{"protocolVersion", "2025-03-26"}})["protocolVersion"] == "2025-11-25", "the greeting");
}

void test_file() {
    const auto folder = std::filesystem::temp_directory_path() / "snapllm-mcp-test";
    std::filesystem::create_directories(folder);
    encryption::SecretBox secrets(folder);
    ToolServer server;
    server.name = "files";
    server.url = "http://127.0.0.1:9/mcp";
    server.api_key = "very-secret";
    server.allowed.push_back({"read", "Reads", {{"type", "object"}}});
    std::string error;
    const auto text = tool_servers_file::write({server}, secrets, error);
    check(text && text->find("very-secret") == std::string::npos, "the key is encrypted", error);
    if (text) {
        const auto read = tool_servers_file::read(*text, secrets);
        check(read.size() == 1 && read[0].api_key == "very-secret" && read[0].allowed == server.allowed, "read again");
        // With another address the key does not open
        std::string moved = *text;
        moved.replace(moved.find("127.0.0.1"), 9, "127.0.0.2");
        const auto other = tool_servers_file::read(moved, secrets);
        check(other[0].api_key.empty() && !other[0].unreadable_key.empty(), "the key belongs to its address");
    }
    check(tool_servers_file::read(tool_servers_file::write_plain({server}), secrets)[0].api_key == "very-secret", "for a backup");
    for (const char* wrong : {"", "{}", "{\"version\":2,\"tool_servers\":[]}", "{\"version\":1,\"tool_servers\":[{}]}"}) {
        bool refused = false;
        try { tool_servers_file::read(wrong, secrets); } catch (const std::exception&) { refused = true; }
        check(refused, "a wrong file", wrong);
    }
    server.allowed.assign(mcp::kMaxTools + 1, {"read", "Reads", {{"type", "object"}}});
    check(!tool_servers_file::check(server).empty(), "too many tools");
    server.allowed.assign(40, {"read", "", {{"x", std::string(60000, 'x')}}});
    check(!tool_servers_file::check(server).empty(), "too long tools");
    server.allowed.clear();
    check(tool_servers_file::check(server).empty(), "a good server");
    for (const char* name : {"", "a b", "a_b", "a/b"}) {
        server.name = name;
        check(!tool_servers_file::check(server).empty(), "a wrong name", name);
    }
}
}  // namespace

int main() {
    test_replies();
    test_tools();
    test_requests();
    test_file();
    std::cout << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
