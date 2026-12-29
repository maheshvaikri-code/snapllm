#include "snapllm/trace_format.h"

#include <filesystem>
#include <iostream>

using namespace snapllm;
using namespace snapllm::traces;
using nlohmann::json;

namespace {
int failures = 0;

void check_that(bool ok, const std::string& what, const std::string& detail = "") {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << ": " << detail << "\n";
}

void test_parents() {
    const std::string good = "00-0af7651916cd43dd8448eb211c80319c-b7ad6b7169203331-01";
    const auto parent = parse_parent(good);
    check_that(parent && parent->trace == "0af7651916cd43dd8448eb211c80319c" && parent->span == "b7ad6b7169203331" && parent->sampled, "parent");
    check_that(parse_parent(good.substr(0, 53) + "00") && !parse_parent(good.substr(0, 53) + "00")->sampled, "not sampled");
    check_that(parse_parent(good.substr(0, 53) + "0b")->sampled, "other flags");
    check_that(parse_parent("cc" + good.substr(2) + "-what-comes-later").has_value(), "a later version");
    for (const std::string& bad : std::vector<std::string>{std::string(), good.substr(1), good + "-01", good + "0", "ff" + good.substr(2), "0G" + good.substr(2),
                                   "cc" + good.substr(2) + "x", "00-0AF7651916cd43dd8448eb211c80319c-b7ad6b7169203331-01",
                                   "00-00000000000000000000000000000000-b7ad6b7169203331-01",
                                   "00-0af7651916cd43dd8448eb211c80319c-0000000000000000-01",
                                   "00-0af7651916cd43dd8448eb211c80319c-b7ad6b7169203331-0x", std::string(5000, '0')}) {
        check_that(!parse_parent(bad), "no parent", bad.substr(0, 80));
    }
    const auto id = new_trace_id();
    check_that(id.size() == 32 && new_span_id().size() == 16 && id != new_trace_id(), "ids", id);
    check_that(parse_parent("00-" + id + "-" + new_span_id() + "-01").has_value(), "own ids are valid");
}

void test_body() {
    Trace trace;
    trace.id = std::string(32, 'a');
    trace.parent = std::string(16, 'b');
    const auto now = Clock::now();
    trace.request = {std::string(16, 'c'), "POST /v1/x", Kind::Server, now - std::chrono::milliseconds(1500), now, true,
                     {{"n", 5}, {"big", UINT64_MAX}, {"d", 0.5}, {"yes", true}, {"list", {"a", "b"}}, {"text", "caf\xC3\xA9 \xFF"}}};
    Span model;
    model.id = std::string(16, 'd');
    model.start = now;
    model.end = now - std::chrono::seconds(1);  // Must not end before it starts
    trace.models.push_back(model);
    const json body = json::parse(body_of({trace, trace}, {{"service.name", "snapllm"}}));
    const auto& group = body["resourceSpans"][0];
    check_that(group["resource"]["attributes"][0]["value"]["stringValue"] == "snapllm", "resource");
    const auto& spans = group["scopeSpans"][0]["spans"];
    check_that(spans.size() == 4, "spans", body.dump());
    const auto& first = spans[0];
    check_that(first["parentSpanId"] == trace.parent && first["kind"] == 2 && first["status"]["code"] == 2, "request", first.dump());
    check_that(std::stoll(first["endTimeUnixNano"].get<std::string>()) - std::stoll(first["startTimeUnixNano"].get<std::string>()) == 1500000000, "times", first.dump());
    json values;
    for (const auto& item : first["attributes"]) values[item["key"].get<std::string>()] = item["value"];
    check_that(values["n"]["intValue"] == "5" && values["big"]["intValue"] == "18446744073709551615" && values["d"]["doubleValue"] == 0.5 &&
          values["yes"]["boolValue"] == true && values["list"]["arrayValue"]["values"][1]["stringValue"] == "b", "attributes", values.dump());
    check_that(spans[1]["parentSpanId"] == trace.request.id && !spans[1].contains("status") &&
          spans[1]["startTimeUnixNano"] == spans[1]["endTimeUnixNano"], "model", spans[1].dump());
    check_that(provider_of("api.openai.com") == "openai" && provider_of("api.openai.com.example.com") == "other", "providers");
}

void test_settings() {
    check_that(endpoint("http://localhost:4318") == "http://localhost:4318/v1/traces", "address", endpoint("http://localhost:4318"));
    check_that(endpoint("http://localhost:4318/") == "http://localhost:4318/v1/traces", "address with a slash");
    check_that(endpoint("https://x.example.com/otlp/v1/traces") == "https://x.example.com:443/otlp/v1/traces", "address with a path",
          endpoint("https://x.example.com/otlp/v1/traces"));
    Settings good;
    check_that(check(good).empty(), "nothing is set");
    good.enabled = true;
    check_that(!check(good).empty(), "on without an address");
    good.url = "http://localhost:4318";
    good.headers = {{"Authorization", "Basic c2VjcmV0"}, {"x-key", "secret-value"}};
    good.percent = 10;
    check_that(check(good).empty(), "good settings", check(good));
    for (const auto& [name, value] : {std::pair<std::string, std::string>{"a b", "x"}, {"", "x"}, {"a", ""}, {"a", "x\r\nHost: y"}, {"a", " x"},
                                      {"Host", "x"}, {"content-LENGTH", "1"}, {"a:", "x"}, {"a", std::string(4001, 'x')}, {"a", "\xC3\xA4"}}) {
        Settings bad = good;
        bad.headers = {{name, value}};
        check_that(!check(bad).empty(), "bad header", name);
        check_that(check(bad).find("Host: y") == std::string::npos, "the error does not quote the value");
    }
    for (const char* url : {"localhost:4318", "ftp://x", "http://", "http://a b"}) {
        Settings bad = good;
        bad.url = url;
        check_that(!check(bad).empty(), "bad address", url);
    }
    const auto folder = std::filesystem::temp_directory_path() / ("snapllm-traces-" + new_trace_id());
    std::filesystem::create_directories(folder / "a");
    std::filesystem::create_directories(folder / "b");
    {
        encryption::SecretBox secrets(folder / "a");
        std::string error;
        const auto text = write(good, secrets, error);
        check_that(text && text->find("secret") == std::string::npos && text->find("c2Vj") == std::string::npos, "headers are encrypted", error);
        const Settings again = read(*text, secrets);
        check_that(again.headers == good.headers && again.url == good.url && again.percent == 10 && again.enabled, "read again");
        check_that(read(write_plain(good), secrets).headers == good.headers, "from a backup");
        encryption::SecretBox others(folder / "b");
        const Settings foreign = read(*text, others);
        check_that(foreign.headers.empty() && !foreign.unreadable_headers.empty(), "with another key");
        check_that(write(foreign, others, error)->find(foreign.unreadable_headers) != std::string::npos, "they are kept");
        for (const char* bad : {"", "[]", "{}", "{\"version\":2,\"enabled\":false,\"url\":\"\",\"percent\":100}",
                                "{\"version\":1,\"enabled\":false,\"url\":\"\",\"percent\":0}",
                                "{\"version\":1,\"enabled\":false,\"url\":\"\",\"percent\":5,\"headers\":{\"a\":7}}"}) {
            bool refused = false;
            try {
                read(bad, secrets);
            } catch (const std::exception&) {
                refused = true;
            }
            check_that(refused, "damaged file", bad);
        }
    }
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
}  // namespace

int main() {
    test_parents();
    test_body();
    test_settings();
    std::cout << (failures ? "Trace tests failed" : "All trace tests passed") << std::endl;
    return failures ? 1 : 0;
}
