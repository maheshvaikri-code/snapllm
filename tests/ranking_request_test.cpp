#include "snapllm/ranking_request.h"

#include <iostream>

using namespace snapllm;
using json = nlohmann::ordered_json;

namespace {
int failures = 0;

void check(bool ok, const std::string& what, const std::string& detail = "") {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << ": " << detail << "\n";
}

RankingRequest read(json changes, bool expected = true) {
    json body = {{"model", "m"}, {"query", "q"}, {"documents", {"a", "b"}}};
    for (const auto& [name, value] : changes.items()) body[name] = value;
    RankingRequest request;
    std::string error;
    const bool ok = read_ranking_request(body, request, error);
    check(ok == expected && error.empty() == expected, "request " + body.dump().substr(0, 200), error);
    return request;
}

bool readable(const std::string& reply, size_t count = 2) {
    std::vector<float> scores;
    size_t tokens = 0;
    return read_ranking_reply(reply, count, scores, tokens);
}
}  // namespace

int main() {
    const auto plain = read(json::object());
    check(plain.documents.size() == 2 && plain.top_n == 0 && plain.max_tokens_per_document == 0 && !plain.return_documents, "defaults");
    const auto all = read({{"documents", {"a", {{"text", "b"}, {"title", "t"}}}}, {"top_n", 1}, {"max_tokens_per_doc", 9},
                           {"return_documents", true}, {"user", "someone"}});
    check(all.documents == std::vector<std::string>{"a", "b"} && all.top_n == 1 && all.max_tokens_per_document == 9 &&
              all.return_documents, "all settings");
    read({{"top_n", nullptr}, {"return_documents", nullptr}, {"max_tokens_per_doc", nullptr}});
    read({{"top_n", 18446744073709551615ULL}});
    read({{"documents", std::vector<std::string>(1000, "a")}});

    RankingRequest unused;
    std::string error;
    for (const json& body : {json::array(), json("x"), json::object(), json{{"model", "m"}, {"query", "q"}}}) {
        check(!read_ranking_request(body, unused, error) && !error.empty(), "not a request", body.dump());
    }
    for (const json& bad : {json{{"model", ""}}, json{{"model", 1}}, json{{"model", std::string(1025, 'm')}},
                            json{{"query", ""}}, json{{"query", 1}}, json{{"query", std::string(64 * 1024 + 1, 'q')}},
                            json{{"documents", "a"}}, json{{"documents", json::array()}}, json{{"documents", {"a", ""}}},
                            json{{"documents", {"a", 1}}}, json{{"documents", json::array({json::object()})}},
                            json{{"documents", json::array({json{{"text", 1}}})}},
                            json{{"documents", std::vector<std::string>(1001, "a")}},
                            json{{"documents", {std::string(RankingRequest::kMaxBytes + 1, 'a')}}},
                            json{{"top_n", 0}}, json{{"top_n", -1}}, json{{"top_n", 1.5}}, json{{"top_n", "1"}},
                            json{{"max_tokens_per_doc", 0}}, json{{"return_documents", 1}}}) {
        read(bad, false);
    }

    // The best first, equal ones in their order
    RankingRequest request = plain;
    request.documents = {"a", "b", "c", "d"};
    const std::vector<float> scores{0.25F, 0.5F, 0.125F, 0.5F};
    json reply = ranking_reply(request, scores, "a \"model\"", 12);
    std::vector<int> order;
    for (const auto& result : reply["results"]) order.push_back(result["index"].get<int>());
    check(order == std::vector<int>{1, 3, 0, 2} && !reply["results"][0].contains("document"), "order", reply.dump());
    check(reply["usage"]["total_tokens"] == 12 && reply["model"] == "a \"model\"", "reply", reply.dump());
    std::vector<float> again;
    size_t tokens = 0;
    check(read_ranking_reply(reply.dump(), 4, again, tokens) && again == scores && tokens == 12, "read again");
    request.top_n = 1;
    request.return_documents = true;
    reply = ranking_reply(request, scores, "m", 1);
    check(reply["results"] == json::array({{{"index", 1}, {"relevance_score", 0.5F}, {"document", {{"text", "b"}}}}}), "top_n", reply.dump());

    check(readable(R"({"results": [{"index": 1, "relevance_score": -4.5}, {"index": 0, "relevance_score": 1}], "usage": {"prompt_tokens": -1}})"), "other scores");
    check(read_ranking_reply(R"({"results": [{"index": 0, "relevance_score": 1}], "usage": {"total_tokens": 7}})", 1, again, tokens) && tokens == 7, "tokens of vLLM");
    for (const char* bad : {"", "[]", "{}", R"({"results": {}})", R"({"results": [{"index": 0, "relevance_score": 1}]})",
                            R"({"results": [1, 2]})", R"({"results": [{"index": 0, "relevance_score": 1}, {"index": 0, "relevance_score": 1}]})",
                            R"({"results": [{"index": 0, "relevance_score": 1}, {"index": 2, "relevance_score": 1}]})",
                            R"({"results": [{"index": 0, "relevance_score": 1}, {"index": -1, "relevance_score": 1}]})",
                            R"({"results": [{"index": 0, "relevance_score": 1}, {"relevance_score": 1}]})",
                            R"({"results": [{"index": 0, "relevance_score": 1}, {"index": 1, "relevance_score": "1"}]})",
                            R"({"results": [{"index": 0, "relevance_score": 1}, {"index": 1, "relevance_score": 1e300}]})"}) {
        check(!readable(bad), "bad reply", bad);
    }
    std::cout << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
