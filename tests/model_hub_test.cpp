// What may be downloaded from Hugging Face, and from where

#undef NDEBUG
#include "snapllm/model_hub.h"

#include <cassert>
#include <iostream>
#include <string>

using namespace snapllm;

namespace {

void test_names() {
    for (const char* good : {"Qwen/Qwen3-4B-GGUF", "a/b", "01-ai/Yi_1.5"}) assert(hub::is_repository_name(good));
    for (const char* bad : {"", "a", "/", "a/", "/b", "a/b/c", "a/../b", "../b", "a/b..c", "a b/c", "a/b?c", "a/b#c", "a/b%2f", "-a/b", "a\\b/c"}) {
        assert(!hub::is_repository_name(bad));
    }
    for (const char* good : {"Model-Q4_K_M.gguf", "a (1).gguf", "contest.gguf", "com.gguf", "_x.gguf"}) assert(hub::is_file_name(good));
    for (const char* bad : {"", ".", "..", ".hidden", "a/b", "a\\b", "a:b", "CON", "con.gguf", "Com1.gguf", "lpt9", "a.", "a ", "a\n", "a\"b", "\xc3\xa4.gguf", "-rf"}) {
        assert(!hub::is_file_name(bad));
    }
    assert(!hub::is_file_name(std::string("a\0b", 3)));
    assert(!hub::is_file_name(std::string(300, 'a')));
}

void test_addresses() {
    const std::string here = "https://huggingface.co/a/b/resolve/x";
    for (const char* good : {"https://huggingface.co/y", "https://us.aws.cdn.hf.co/y?sig=1", "https://cdn-lfs.huggingface.co/y", "https://CAS.HF.CO/y"}) {
        assert(hub::next_address(here, good) == std::string(good));
    }
    assert(hub::next_address(here, "/y?z=1") == std::string("https://huggingface.co:443/y?z=1") || hub::next_address(here, "/y?z=1") == std::string("https://huggingface.co/y?z=1"));
    for (const char* bad : {"", "//evil.example/y", "http://us.aws.cdn.hf.co/y", "http://huggingface.co/y", "https://evilhf.co/y", "https://hf.co.evil.example/y",
                            "https://evil.example/?hf.co", "https://evil.example#.hf.co", "https://hf.co@evil.example/y", "file:///etc/passwd", "y",
                            "https://169.254.169.254/y", "ftp://hf.co/y"}) {
        assert(!hub::next_address(here, bad));
    }
    // A copy in the own network may only send to itself, or to Hugging Face
    assert(hub::next_address("http://10.0.0.5:8080/a", "http://10.0.0.5:8080/b"));
    assert(!hub::next_address("http://10.0.0.5:8080/a", "http://10.0.0.5:9090/b"));
}

void test_same_server() {
    const std::string here = "https://huggingface.co";
    for (const char* same : {"https://huggingface.co/a", "https://huggingface.co:443/a", "https://huggingface.co"}) assert(hub::is_same_server(here, same));
    for (const char* other : {"http://huggingface.co/a", "https://cdn-lfs.huggingface.co/a", "https://huggingface.co:8443/a", "https://huggingface.co@evil.example/a",
                              "https://huggingface.co.evil.example/a", "https://evil.example/huggingface.co", "//huggingface.co/a", "/a", ""}) {
        assert(!hub::is_same_server(here, other));
    }
    assert(!hub::is_same_server("", ""));
}

void test_person() {
    const auto role = [](const std::string& text) {
        return hub::read_person("{\"name\": \"ana\", \"auth\": {\"accessToken\": {\"role\": \"" + text + "\"}}}")->can_write;
    };
    assert(!role("read") && !role("fineGrained") && role("write") && role("something new"));
    assert(hub::read_person("{\"name\": \"ana\"}")->name == "ana" && hub::read_person("{\"name\": \"ana\", \"auth\": 5}")->can_write);
    for (const char* bad : {"", "[]", "{}", "{\"name\": 5}", "{\"name\": \"\"}"}) assert(!hub::read_person(bad));
}

void test_paths() {
    assert(hub::search_path("a&b=c d") == "/api/models?filter=gguf&sort=downloads&direction=-1&limit=20&search=a%26b%3Dc%20d");
    assert(hub::file_path("a/b", "c0", "Q4/x (1).gguf") == "/a/b/resolve/c0/Q4/x%20%281%29.gguf");
}

void test_replies() {
    for (const char* bad : {"", "null", "5", "{}", "[", "{\"id\": 5}"}) assert(!hub::read_repository(bad));
    assert(!hub::read_search("{}") && hub::read_search("[]")->empty() && hub::read_search("[1, null, {}]")->empty());
    const std::string sum(64, 'a'), commit(40, 'b');
    const auto file = [&](const std::string& name, const std::string& size, const std::string& checksum) {
        return "{\"rfilename\": \"" + name + "\", \"lfs\": {\"size\": " + size + ", \"sha256\": \"" + checksum + "\"}}";
    };
    const auto read = [&](const std::string& files, const std::string& more = "") {
        return hub::read_repository("{\"id\": \"a/b\", \"sha\": \"" + commit + "\"" + more + ", \"siblings\": [" + files + "]}");
    };
    assert(read(file("x.gguf", "5", sum))->choices.size() == 1);
    assert(!read(file("x.gguf", "5", sum))->gated && !read("", ", \"gated\": false")->gated && read("", ", \"gated\": \"auto\"")->gated);
    for (const auto& bad : {file("x.gguf", "-5", sum), file("x.gguf", "0", sum), file("x.gguf", "1e30", sum), file("x.gguf", "\"5\"", sum), file("x.gguf", "5", "abc"),
                            file("x.bin", "5", sum), file("../x.gguf", "5", sum), file("a//x.gguf", "5", sum), file("x-00001-of-00002.gguf", "5", sum),
                            file("x-00003-of-00002.gguf", "5", sum), file("x-00000-of-00001.gguf", "5", sum), std::string("{\"rfilename\": \"x.gguf\", \"lfs\": null}")}) {
        assert(read(bad)->choices.empty());
    }
    // Parts in any order are one choice, and its first file names it
    const auto parts = read(file("q/x-00002-of-00002.gguf", "5", sum) + "," + file("y.gguf", "20", sum) + "," + file("q/x-00001-of-00002.gguf", "6", sum) + "," + file("mmproj-y.gguf", "1", sum));
    assert(parts->choices.size() == 3);
    assert(parts->choices[0].path() == "q/x-00001-of-00002.gguf" && parts->choices[0].size() == 11);
    assert(parts->choices[2].projector && !parts->choices[1].projector);
    // Small files that only help a model are no models
    assert(read(file("mtp-x-Q4_0.gguf", "5", sum) + "," + file("dflash-x.gguf", "5", sum) + "," + file("q/eagle3-x.gguf", "5", sum) + "," + file("x.imatrix.gguf", "5", sum) +
                "," + file("x-mtp.gguf", "5", sum))->choices.size() == 1);
    assert(read("", ", \"gguf\": {\"architecture\": \"qwen3\"}")->architecture == "qwen3" && read("", ", \"gguf\": 5")->architecture.empty());
}

}  // namespace

int main() {
    test_names();
    test_addresses();
    test_same_server();
    test_person();
    test_paths();
    test_replies();
    std::cout << "model_hub_test passed\n";
    return 0;
}
