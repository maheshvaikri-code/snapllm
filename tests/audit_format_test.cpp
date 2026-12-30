#include "snapllm/audit_format.h"

#include <filesystem>
#include <iostream>
#include <sstream>

using namespace snapllm;
using namespace snapllm::audit_forward;
using nlohmann::json;

namespace {
int failures = 0;

void check_that(bool ok, const std::string& what, const std::string& detail = "") {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << ": " << detail << "\n";
}

const Source kSource{"host-1", "9.9"};

std::vector<Item> two_items() {
    return {{"changes", {{"2026-03-01T08:00:01Z", "key.create", "an app", "key_1", "10.0.0.7", "req_a", 201}, "ser+/ies", 7}, "Ann"},
            {"tools", {{"2024-02-29T00:00:00Z", "access.wrong_key", "/v1/models", "", "::1", "req_b", 401}, "s", 8}, ""}};
}

std::vector<json> lines_of(const std::string& text) {
    std::vector<json> lines;
    std::istringstream input(text);
    for (std::string line; std::getline(input, line);) lines.push_back(json::parse(line, nullptr, false));
    return lines;
}

void test_bodies() {
    const json sent = json::parse(body_of(Format::OpenTelemetry, two_items(), kSource));
    const json& records = sent["resourceLogs"][0]["scopeLogs"][0]["logRecords"];
    check_that(records.size() == 2 && records[0]["timeUnixNano"] == "1772352001000000000" && records[1]["timeUnixNano"] == "1709164800000000000",
               "times", records.dump());
    check_that(records[0]["severityNumber"] == 9 && records[1]["severityText"] == "WARN" && records[0]["body"]["stringValue"] == "key.create an app",
               "records", records.dump());
    json values;
    for (const auto& item : records[0]["attributes"]) values[item["key"].get<std::string>()] = item["value"];
    check_that(values["snapllm.audit.number"]["intValue"] == "7" && values["user.name"]["stringValue"] == "Ann" &&
               values["client.address"]["stringValue"] == "10.0.0.7", "attributes", values.dump());
    check_that(sent["resourceLogs"][0]["resource"]["attributes"].size() == 3, "resource");

    const std::string events = body_of(Format::Splunk, two_items(), kSource);
    const auto splunk = lines_of(events);
    check_that(splunk.size() == 2 && events.front() == '{' && splunk[0]["time"] == 1772352001 && splunk[0]["host"] == "host-1" &&
               splunk[0]["event"]["action"] == "key.create" && splunk[1]["event"]["log"] == "tools", "Splunk", events);

    const std::string bulk = body_of(Format::Elasticsearch, two_items(), kSource);
    const auto elastic = lines_of(bulk);
    check_that(elastic.size() == 4 && bulk.back() == '\n' && elastic[0]["create"]["_id"] == "changes-ser+/ies-7-req_a" &&
               elastic[1]["@timestamp"] == "2026-03-01T08:00:01Z" && elastic[1]["event"]["outcome"] == "success" &&
               elastic[1]["user"]["name"] == "Ann" && elastic[3]["event"]["outcome"] == "failure" && !elastic[3].contains("user") &&
               elastic[3]["http"]["response"]["status_code"] == 401 && elastic[3]["http"]["request"]["id"] == "req_b", "Elasticsearch", bulk);

    const json list = json::parse(body_of(Format::Json, two_items(), kSource));
    check_that(list.size() == 2 && list[0]["number"] == 7 && list[0]["actor_name"] == "Ann" && list[1]["message"] == "access.wrong_key /v1/models" &&
               list[1]["host"] == "host-1", "JSON", list.dump());
    auto broken = two_items();
    broken[0].kept.entry.target = "\xC3(\n\"";
    for (const Format format : {Format::OpenTelemetry, Format::Splunk, Format::Elasticsearch, Format::Json}) {
        const std::string text = body_of(format, broken, kSource);
        for (const auto& line : lines_of(text)) check_that(!line.is_discarded(), "damaged text", text);
    }
}

void test_answers() {
    const auto good = [](Format format, int status, const std::string& body) {
        const auto verdict = judge(format, status, body, 3);
        return verdict.delivered && verdict.refused == 0 && verdict.problem.empty();
    };
    const auto again = [](Format format, int status, const std::string& body) {
        const auto verdict = judge(format, status, body, 3);
        return !verdict.delivered && verdict.refused == 0 && !verdict.problem.empty();
    };
    for (const Format format : {Format::OpenTelemetry, Format::Splunk, Format::Elasticsearch, Format::Json}) {
        for (const int status : {302, 400, 401, 403, 404, 413, 429, 500, 503}) check_that(again(format, status, "{}"), "status", std::to_string(status));
        check_that(again(format, 200, "<!doctype html><html>"), "a web page", format_name(format));
        check_that(judge(format, 413, "", 3).fewer && judge(format, 400, "", 3).fewer && !judge(format, 401, "", 3).fewer, "fewer at once");
    }
    check_that(good(Format::OpenTelemetry, 200, "{}") && good(Format::OpenTelemetry, 204, "") && good(Format::Json, 202, "ok"), "accepted");
    check_that(good(Format::OpenTelemetry, 200, R"({"partialSuccess":{"rejectedLogRecords":"0","errorMessage":"hint"}})"), "only a hint");
    for (const char* number : {"\"2\"", "2"}) {
        const auto part = judge(Format::OpenTelemetry, 200, std::string(R"({"partialSuccess":{"rejectedLogRecords":)") + number + "}}", 3);
        check_that(part.delivered && part.refused == 2 && !part.problem.empty(), "some were rejected", number);
    }
    check_that(judge(Format::OpenTelemetry, 200, R"({"partialSuccess":{"rejectedLogRecords":"99999999999999999999"}})", 3).delivered, "a strange number");
    check_that(good(Format::Splunk, 200, R"({"text":"Success","code":0})") && again(Format::Splunk, 200, R"({"text":"No","code":9})") &&
               again(Format::Splunk, 200, "[]"), "Splunk");

    const auto bulk = [](const std::string& items) { return judge(Format::Elasticsearch, 200, "{\"errors\":true,\"items\":[" + items + "]}", 3); };
    const std::string yes = R"({"create":{"status":201}})", known = R"({"create":{"status":409,"error":{"type":"version_conflict_engine_exception"}}})";
    const std::string no = R"({"create":{"status":400,"error":{"type":"mapper_parsing_exception"}}})", busy = R"({"create":{"status":429}})";
    check_that(good(Format::Elasticsearch, 200, R"({"errors":false,"items":[]})"), "all stored");
    check_that(bulk(yes + "," + known + "," + known).delivered && bulk(yes + "," + known + "," + known).problem.empty(), "it has them already");
    const auto part = bulk(yes + "," + no + "," + yes);
    check_that(part.delivered && part.refused == 1 && part.problem.find("1 entry (mapper_parsing_exception)") != std::string::npos, "one refused", part.problem);
    check_that(!bulk(no + "," + no + "," + no).delivered && bulk(no + "," + no + "," + no).fewer, "all refused");
    check_that(!bulk(no + "," + busy + "," + no).fewer && !bulk(no).fewer, "not about the entries");
    check_that(!bulk(R"({"create":5},{"create":{"status":"x","error":7}},{})").delivered, "strange answers");
    check_that(!bulk(yes + "," + no + "," + busy).delivered && bulk(yes + "," + no + "," + busy).refused == 0, "busy");
    check_that(!bulk(yes).delivered && !bulk(yes + ",7," + yes).delivered, "answers are missing");
    check_that(again(Format::Elasticsearch, 200, "") && again(Format::Elasticsearch, 200, "{}"), "not Elasticsearch");
    const auto quoted = bulk(yes + "," + R"({"create":{"status":400,"error":{"type":"Secret <b>"}}})" + "," + yes);
    check_that(quoted.problem.find("Secret") == std::string::npos, "does not quote anything else", quoted.problem);
}

void test_settings() {
    const auto place = [](Format format, const std::string& url) {
        Settings settings;
        settings.format = format;
        settings.url = url;
        return endpoint(settings);
    };
    const std::string base = "http://localhost:80";
    check_that(place(Format::OpenTelemetry, base) == base + "/v1/logs" && place(Format::OpenTelemetry, base + "/otlp/v1/logs") == base + "/otlp/v1/logs", "logs");
    check_that(place(Format::Splunk, base + "/") == base + "/services/collector/event", "Splunk");
    check_that(place(Format::Elasticsearch, base) == base + "/logs-snapllm-default/_bulk" && place(Format::Elasticsearch, base + "/mine/") == base + "/mine/_bulk" &&
               place(Format::Elasticsearch, base + "/mine/_bulk") == base + "/mine/_bulk", "Elasticsearch");
    check_that(place(Format::Json, base) == base + "/" && place(Format::Json, "nonsense").empty(), "JSON");
    for (const auto name : kFormatNames) check_that(format_name(parse_format(name).value()) == name, "names");
    check_that(!parse_format("syslog"), "unknown format");

    Settings good;
    check_that(check(good).empty(), "nothing is set");
    good.enabled = true;
    check_that(!check(good).empty(), "on without an address");
    good.format = Format::Splunk;
    good.url = "https://splunk.example.com:8088";
    good.headers = {{"Authorization", "Splunk secret-token"}};
    check_that(check(good).empty(), "good settings", check(good));
    Settings bad = good;
    bad.url += "/?token=x";
    check_that(!check(bad).empty(), "a key in the address");
    bad = good;
    bad.headers = {{"Host", "x"}};
    check_that(!check(bad).empty(), "a header that cannot be used");

    const auto folder = std::filesystem::temp_directory_path() / ("snapllm-audit-" + traces::new_trace_id());
    std::filesystem::create_directories(folder);
    {
        encryption::SecretBox secrets(folder);
        std::string error;
        const auto text = write(good, secrets, error);
        check_that(text && text->find("secret-token") == std::string::npos, "headers are encrypted", error);
        const Settings again = read(text.value_or(""), secrets);
        check_that(again.enabled && again.same_place(good) && again.headers == good.headers, "read again");
        json moved = json::parse(text.value_or("{}"));
        moved["url"] = "https://splunk.example.com:8088/other/path";
        check_that(read(moved.dump(), secrets).headers == good.headers, "another path");
        moved["url"] = "https://stranger.example.com:8088";
        check_that(read(moved.dump(), secrets).headers.empty() && !read(moved.dump(), secrets).unreadable_headers.empty(), "headers belong to their server");
        check_that(read(write_plain(good), secrets).headers == good.headers, "from a backup");
        for (const char* damaged : {"", "[]", "{}", R"({"version":1,"enabled":true,"format":"syslog","url":""})",
                                    R"({"version":2,"enabled":false,"format":"json","url":""})", R"({"version":1,"enabled":true,"format":"json","url":""})"}) {
            bool refused = false;
            try {
                read(damaged, secrets);
            } catch (const std::exception&) {
                refused = true;
            }
            check_that(refused, "damaged file", damaged);
        }
    }
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);

    encryption::Key key, other;
    key.bytes.fill(1);
    other.bytes.fill(2);
    const State state = {{{"changes", {"s+/", 18446744073709551615ull}}, {"tools", {"", 0}}}, place_of(good)};
    const std::string text = write_state(state, key);
    const auto known = read_state(text, key);
    check_that(known && known->positions == state.positions && known->place == state.place && !read_state(text, other), "state", text);
    std::string changed = text;
    changed.replace(changed.find("s+/"), 3, "s+x");
    check_that(!read_state(changed, key) && !read_state("", key) && !read_state("[]", key), "changed state");
    Settings off = good;
    off.enabled = false;
    check_that(place_of(off) != place_of(good) && place_of({}).empty() && place_of(good).find("secret") == std::string::npos, "places");
}
}  // namespace

int main() {
    test_bodies();
    test_answers();
    test_settings();
    std::cout << (failures ? "Audit format tests failed" : "All audit format tests passed") << std::endl;
    return failures ? 1 : 0;
}
