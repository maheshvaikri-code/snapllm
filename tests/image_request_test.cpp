#include "snapllm/image_request.h"

#ifdef SNAPLLM_TEST_IMAGE_LIBRARY
#include "ggml_extend.hpp"  // Of stable-diffusion.cpp
#include "util.h"
#include <thread>
#endif

#include <iostream>

using namespace snapllm;
using nlohmann::json;

namespace {
int failures = 0;

void check(bool ok, const std::string& what, const std::string& detail = "") {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << ": " << detail << "\n";
}

ImageRequest read(json body, bool expected = true) {
    if (body.is_object() && !body.contains("prompt")) body["prompt"] = "A cat";
    ImageRequest request;
    std::string error;
    const bool ok = read_image_request(body, request, error);
    check(ok == expected && error.empty() == expected, "request " + body.dump().substr(0, 200), error);
    return request;
}
}  // namespace

#ifdef SNAPLLM_TEST_IMAGE_LIBRARY
/// Needs more memory than any computer has.
struct HugeRunner : GGMLRunner {
    using GGMLRunner::GGMLRunner;
    std::string get_desc() override { return "huge"; }
    void run() {
        compute([&] {
            ggml_cgraph* graph = ggml_new_graph(compute_ctx);
            ggml_tensor* zeros = ggml_new_tensor_1d(compute_ctx, GGML_TYPE_F32, int64_t{1} << 48);
            ggml_build_forward_expand(graph, ggml_sqr(compute_ctx, zeros));
            return graph;
        }, 1);
    }
};

#ifdef __SANITIZE_ADDRESS__
extern "C" const char* __asan_default_options() { return "allocator_may_return_null=1"; }
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
extern "C" const char* __asan_default_options() { return "allocator_may_return_null=1"; }
#endif
#endif
#endif

int main() {
    const auto simple = read(json::object());
    check(simple.prompt == "A cat" && simple.count == 1 && simple.width == 0 && simple.steps == 0 && simple.cfg_scale < 0 &&
          simple.seed == -1 && !simple.jpeg && !simple.url, "what is left out");
    const auto full = read({{"model", "m"}, {"n", 3}, {"size", "1536x1024"}, {"quality", "high"}, {"seed", 7}, {"steps", 5},
                            {"cfg_scale", 1.5}, {"negative_prompt", "dogs"}, {"output_format", "jpeg"}, {"output_compression", 0},
                            {"user", "someone"}, {"style", "vivid"}, {"moderation", "auto"}, {"background", "opaque"}});
    check(full.model == "m" && full.count == 3 && full.width == 1536 && full.height == 1024 && full.effort == 1 && full.seed == 7 &&
          full.steps == 5 && full.cfg_scale == 1.5f && full.negative_prompt == "dogs" && full.jpeg && full.jpeg_quality == 1, "all settings");
    check(read({{"response_format", "url"}, {"size", "auto"}, {"quality", nullptr}, {"n", nullptr}, {"stream", false}}).url, "an address");
    check(read({{"seed", ImageRequest::kMaxSeed}}).seed == ImageRequest::kMaxSeed, "largest seed");
    read({{"prompt", std::string(ImageRequest::kMaxPromptBytes, 'a')}});

    for (const auto& bad : {
             json{{"prompt", ""}}, json{{"prompt", 5}}, json{{"prompt", nullptr}}, json{{"prompt", std::string(ImageRequest::kMaxPromptBytes + 1, 'a')}},
             json{{"negative_prompt", std::string(ImageRequest::kMaxPromptBytes + 1, 'a')}}, json{{"model", 1}},
             json{{"n", 0}}, json{{"n", 11}}, json{{"n", 1.5}}, json{{"n", "1"}}, json{{"n", UINT64_MAX}}, json{{"steps", 0}}, json{{"steps", 151}},
             json{{"seed", -2}}, json{{"seed", UINT64_MAX}}, json{{"seed", 1.0}}, json{{"cfg_scale", -1}}, json{{"cfg_scale", 31}}, json{{"cfg_scale", "7"}},
             json{{"size", "1024"}}, json{{"size", "x"}}, json{{"size", "1024x"}}, json{{"size", "1024x1024x3"}}, json{{"size", "-64x64"}},
             json{{"size", "1000x1000"}}, json{{"size", "48x64"}}, json{{"size", "4112x64"}}, json{{"size", "99999x64"}}, json{{"size", 512}},
             json{{"quality", "best"}}, json{{"output_format", "webp"}}, json{{"output_compression", 101}}, json{{"response_format", "png"}},
             json{{"background", "transparent"}}, json{{"stream", true}}, json{{"stream", 1}},
             json{{"response_format", "url"}, {"output_format", "jpeg"}}}) {
        read(bad, false);
    }
    read(json::array(), false);

    check(image_defaults("sd15", "/models/v1-5.gguf").steps == 20 && image_defaults("sd15", "a", -1).steps == 10 &&
          image_defaults("sd15", "a", 3).steps == 50 && image_defaults("sd15", "a").cfg_scale == 7.0f, "steps by quality");
    check(image_defaults("sdxl", "/m/SDXL-Turbo-Q8.gguf").steps == 4 && image_defaults("sdxl", "sdxl_lightning.gguf").cfg_scale == 1.0f, "fast models");
    check(image_defaults("sdxl", "/turbo/sdxl.gguf").steps == 20, "a folder does not count");
    check(image_defaults("flux", "flux-dev.gguf").cfg_scale == 1.0f, "FLUX");

#ifdef SNAPLLM_TEST_IMAGE_LIBRARY
    // On a thread, as in the server. Would end the program if a text needed too much of its stack.
    std::thread([] {
        for (const char* part : {"a", " ", "(", "a ", "\xC3\xA4", "[a:1.5)"}) {
            std::string text;
            while (text.size() < ImageRequest::kMaxPromptBytes) text += part;
            check(!parse_prompt_attention(text).empty(), "long text");
        }
        check(parse_prompt_attention("(a:.)").size() == 1, "a weight that is not a number");
        check(parse_prompt_attention("(a:" + std::string(500, '9') + ")").size() == 1, "a weight that is too large");
    }).join();

    // The library and this file must agree on the fields of a tensor
    check(ggml_tensor_overhead() >= sizeof(ggml_tensor), "size of a tensor");

    ggml_backend_t backend = ggml_backend_cpu_init();
    {
        HugeRunner runner(backend);
        for (int i = 0; i < 2; ++i) {  // It can be used again after an error
            bool refused = false;
            try {
                runner.run();
            } catch (const std::exception&) {
                refused = true;
            }
            check(refused, "too little memory is an error");
        }
    }
    ggml_backend_free(backend);
#endif

    std::cout << (failures ? "Image request tests failed" : "All image request tests passed") << std::endl;
    return failures ? 1 : 0;
}
