#include "snapllm/embedding_request.h"

#include <cmath>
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

EmbeddingRequest read(const json& body, bool expected = true) {
    EmbeddingRequest request;
    std::string error;
    const bool ok = read_embedding_request(body, request, error);
    check(ok == expected && error.empty() == expected, "request " + body.dump().substr(0, 200), error);
    return request;
}

bool readable(const std::string& reply, size_t count = 2) {
    std::vector<std::vector<float>> vectors;
    size_t tokens = 0;
    return read_embedding_reply(reply, count, vectors, tokens);
}
}  // namespace

int main() {
    const auto one = read({{"model", "m"}, {"input", "Hello"}});
    check(one.texts == std::vector<std::string>{"Hello"} && one.dimensions == 0 && !one.base64, "one text");
    const auto two = read({{"model", "m"}, {"input", {"a", "b"}}, {"dimensions", 8}, {"encoding_format", "base64"},
                           {"user", "someone"}});
    check(two.texts.size() == 2 && two.dimensions == 8 && two.base64, "all settings");
    read({{"model", "m"}, {"input", "a"}, {"dimensions", nullptr}, {"encoding_format", nullptr}});

    read(json::array(), false);
    read({{"input", "a"}}, false);
    read({{"model", ""}, {"input", "a"}}, false);
    read({{"model", 5}, {"input", "a"}}, false);
    read({{"model", "m"}}, false);
    for (const json& input : {json(""), json(5), json(nullptr), json::array(), json::array({"a", ""}), json::array({1, 2}),
                              json::array({json::array({1, 2})}), json::array({"a", nullptr}), json::object()}) {
        read({{"model", "m"}, {"input", input}}, false);
    }
    read({{"model", "m"}, {"input", std::vector<std::string>(2048, "a")}});
    read({{"model", "m"}, {"input", std::vector<std::string>(2049, "a")}}, false);
    read({{"model", "m"}, {"input", std::string(EmbeddingRequest::kMaxBytes + 1, 'a')}}, false);
    for (const json& dimensions : {json(0), json(-1), json(1.5), json("8"), json(65537), json(18446744073709551615ULL)}) {
        read({{"model", "m"}, {"input", "a"}, {"dimensions", dimensions}}, false);
    }
    read({{"model", "m"}, {"input", "a"}, {"encoding_format", "int8"}}, false);

    // What is written can be read again without a loss
    const std::vector<std::vector<float>> vectors{{0.1F, -1e-20F, 3.0F}, {1.0F / 3.0F, 0.0F, -2.5F}};
    std::vector<std::vector<float>> again;
    size_t tokens = 0;
    const std::string text = embedding_reply(vectors, false, "a \"model\"", 12);
    check(read_embedding_reply(text, 2, again, tokens) && again == vectors && tokens == 12, "numbers", text);
    const json reply = json::parse(text);
    check(reply["model"] == "a \"model\"" && reply["object"] == "list" && reply["data"][1]["index"] == 1 &&
              reply["usage"]["total_tokens"] == 12, "reply", text);
    const auto base64 = [](const std::vector<float>& vector) {
        return json::parse(embedding_reply({vector}, true, "m", 1))["data"][0]["embedding"].get<std::string>();
    };
    check(base64({1.0F}) == "AACAPw==", "4 bytes", base64({1.0F}));
    check(base64({1.0F, -2.0F}) == "AACAPwAAAMA=", "8 bytes", base64({1.0F, -2.0F}));
    check(base64({1.0F, -2.0F, 0.5F}) == "AACAPwAAAMAAAAA/", "12 bytes", base64({1.0F, -2.0F, 0.5F}));

    // Replies of other servers are not trusted
    check(readable(R"({"data": [{"index": 1, "embedding": [1]}, {"index": 0, "embedding": [2]}]})"), "any order");
    check(readable(R"({"data": [{"embedding": [1]}, {"embedding": [2]}], "usage": {"prompt_tokens": -1}})"), "no index");
    for (const char* bad : {"", "[]", "{}", R"({"data": {}})", R"({"data": [{"embedding": [1]}]})",
                            R"({"data": [1, 2]})", R"({"data": [{"embedding": [1]}, {"embedding": []}]})",
                            R"({"data": [{"embedding": [1]}, {"embedding": [1, 2]}]})",
                            R"({"data": [{"embedding": [1]}, {"embedding": ["1"]}]})",
                            R"({"data": [{"embedding": [1]}, {"embedding": [1e300]}]})",
                            R"({"data": [{"embedding": [1]}, {"embedding": "AACAPw=="}]})",
                            R"({"data": [{"index": 0, "embedding": [1]}, {"index": 0, "embedding": [2]}]})",
                            R"({"data": [{"index": 0, "embedding": [1]}, {"index": 2, "embedding": [2]}]})",
                            R"({"data": [{"index": -1, "embedding": [1]}, {"index": 1, "embedding": [2]}]})"}) {
        check(!readable(bad), "bad reply", bad);
    }

    check(is_one_model({"bge"}) && is_one_model({"bge", "a/bge", "b/bge"}) && is_one_model({"a/org/bge", "b/org/bge"}),
          "one model on several servers");
    check(!is_one_model({"a/bge", "a/nomic"}) && !is_one_model({"a/org/bge", "b/bge"}), "different models");

    std::cout << failures << " failures\n";
    return failures ? 1 : 0;
}
