// Pictures in the messages of a chat. Needs no model.

#include "snapllm/chat_pictures.h"
#include "snapllm/responses_api.h"

#include <iostream>
#include <string>

using namespace snapllm;
using nlohmann::json;

static int failures = 0;

static void check_that(bool ok, const std::string& what, const std::string& details = "") {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << " " << details << "\n";
}

static const std::string kMark = kPictureMark;
static const std::string kPng = "iVBORw0KGgoAAA==";      // Only its first bytes count here
static const std::string kJpeg = "/9j/4AAQ";

static json link(const std::string& url) { return {{"type", "image_url"}, {"image_url", {{"url", url}}}}; }
static json text(const std::string& words) { return {{"type", "text"}, {"text", words}}; }

static void test_reading() {
    ChatMessageData message;
    std::string error;
    const json parts = {text("Compare"), link("data:image/png;base64," + kPng), text("with"),
                        {{"type", "image"}, {"source", {{"type", "base64"}, {"media_type", "image/png"}, {"data", kJpeg}}}}, text("a"), text("b")};
    check_that(read_content(parts, message, error), "texts and pictures", error);
    check_that(message.content == "Compare" + kMark + "with" + kMark + "a\n\nb", "their order", json(message.content).dump());
    check_that(message.pictures.size() == 2 && message.pictures[0]->type == "image/png" && message.pictures[1]->type == "image/jpeg",
               "the type comes from the file");
    const json sent = openai_content(message);
    check_that(sent == json({text("Compare"), link("data:image/png;base64," + kPng), text("with"), link("data:image/jpeg;base64," + kJpeg), text("a\n\nb")}),
               "for other servers", sent.dump());
    message.content = "[masked]" + kMark + kMark + " more";
    check_that(openai_content(message).size() == 4, "after a change of the text", openai_content(message).dump());
    check_that(read_content("Hi", message, error) && message.pictures.empty() && openai_content(message) == "Hi", "only text");

    for (const json& wrong : {
             json::array({link("https://example.com/a.png")}), json::array({link("http://127.0.0.1/a.png")}), json::array({link("file:///etc/passwd")}), json::array({link("")}),
             json::array({link("data:image/png;base64,")}), json::array({link("data:image/png;base64,####")}), json::array({link("data:image/png,abc")}),
             json::array({link("data:image/svg+xml;base64,PHN2Zz48L3N2Zz4=")}), json::array({link("data:;base64")}), json::array({{{"type", "image_url"}}}),
             json::array({{{"type", "image_url"}, {"image_url", 5}}}), json::array({{{"type", "image"}}}), json::array({{{"type", "image"}, {"source", "x"}}}),
             json::array({{{"type", "image"}, {"source", {{"type", "url"}, {"url", "https://example.com"}}}}}),
             json::array({{{"type", "input_audio"}}}), json::array({5}), json(5), json::object()}) {
        error.clear();
        check_that(!read_content(wrong, message, error) && !error.empty(), "wrong content", wrong.dump());
    }
    check_that(read_content(json::array({link("DATA:image/PNG;BASE64," + kPng)}), message, error), "capital letters", error);
}

static void test_marks() {
    check_that(without_marks("a" + kMark + "b") == "ab" && without_marks("plain") == "plain", "marks in texts");
    // Taking one out must not make another
    check_that(without_marks("\x1F\x1E" + kMark + "\x1F").find(kMark) == std::string::npos, "a mark in a mark");
    std::string many;
    for (int i = 0; i < 1000000; ++i) many += kMark;
    check_that(without_marks(many).empty(), "many marks");
    ChatMessageData message;
    std::string error;
    check_that(read_content(json({text("x" + kMark), link("data:image/png;base64," + kPng)}), message, error) &&
                   message.content == "x" + kMark && message.pictures.size() == 1, "a text cannot add a mark");
}

static void test_responses() {
    std::string error;
    const auto read = [&](const json& content, const char* role = "user") {
        return read_responses_request(nlohmann::ordered_json::parse(json{{"input", {{{"role", role}, {"content", content}}}}}.dump()), error);
    };
    const json picture = {{"type", "input_image"}, {"image_url", "data:image/png;base64," + kPng}};
    const auto request = read(json::array({{{"type", "input_text"}, {"text", "What is it?"}}, picture}));
    check_that(request.has_value(), "a picture in /v1/responses", error);
    if (request) {
        const json content = json::parse(request->chat["messages"][0]["content"].dump());
        check_that(content == json({text("What is it?"), link("data:image/png;base64," + kPng)}), "as a chat", content.dump());
    }
    check_that(!read(json::array({{{"type", "input_image"}, {"file_id", "file-1"}}})) && error.find("does not store files") != std::string::npos, "stored files", error);
    check_that(!read(json::array({picture}), "assistant"), "a picture of the assistant");
}

int main() {
    test_reading();
    test_marks();
    test_responses();
    if (failures == 0) std::cout << "All chat picture tests passed\n";
    return failures == 0 ? 0 : 1;
}
