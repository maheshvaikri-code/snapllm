// The text for Prometheus, and the counters behind it.
#include "snapllm/metrics.h"

#include <iostream>
#include <string>

namespace {
using namespace snapllm::metrics;

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
}

bool has(const std::string& text, const std::string& line) {
    return text.find("\n" + line + "\n") != std::string::npos;
}
}  // namespace

int main() {
    Text text;
    text.family("a_total", "counter", "Help");
    text.sample(3);
    text.sample(0.25, {{"model", "a\"b\\c\nd"}, {"x", "y"}});
    text.sample(12345678901.0, {}, "_sum");
    const std::string plain = text.take();
    expect(plain == "# HELP a_total Help\n# TYPE a_total counter\na_total 3\n"
                    "a_total{model=\"a\\\"b\\\\c\\nd\",x=\"y\"} 0.25\na_total_sum 12345678901\n", "format: " + plain);

    expect(endpoint_label("/v1/chat/completions") == "/v1/chat/completions", "known path");
    expect(endpoint_label("/api/v1/keys/key_123") == "/api/v1/keys/{name}", "names are left out");
    expect(endpoint_label("/api/v1/servers/secret-host/check") == "/api/v1/servers/{name}", "names in the middle");
    expect(endpoint_label("/api/v1/models/") == "/api/v1/models", "slash at the end");
    expect(endpoint_label("/api/v1/made-up") == "other" && endpoint_label("/v1/x") == "other", "unknown");
    expect(endpoint_label("/assets/a.js") == "web" && endpoint_label("") == "web", "web pages");

    Recorder recorder;
    for (int i = 0; i < 1000; ++i) recorder.request("GET", "/api/v1/x" + std::to_string(i), 404);
    recorder.request("MADE-UP", "/health", 200);
    recorder.chat("m", 0.1, 0.3);
    recorder.chat("m", 0.2, 1000);
    Text output;
    recorder.write(output);
    const std::string all = output.take();
    expect(has(all, "snapllm_http_requests_total{method=\"GET\",endpoint=\"other\",status=\"404\"} 1000"), "one line for made-up paths");
    expect(has(all, "snapllm_http_requests_total{method=\"other\",endpoint=\"/health\",status=\"200\"} 1"), "made-up method");
    expect(has(all, "snapllm_first_token_seconds_bucket{model=\"m\",le=\"0.05\"} 0"), "below");
    expect(has(all, "snapllm_first_token_seconds_bucket{model=\"m\",le=\"0.1\"} 1"), "the limit belongs to its bucket");
    expect(has(all, "snapllm_first_token_seconds_bucket{model=\"m\",le=\"0.25\"} 2"), "buckets add up");
    expect(has(all, "snapllm_chat_seconds_bucket{model=\"m\",le=\"300\"} 1"), "slower than all buckets");
    expect(has(all, "snapllm_chat_seconds_bucket{model=\"m\",le=\"+Inf\"} 2"), "last bucket");
    expect(has(all, "snapllm_chat_seconds_count{model=\"m\"} 2") && has(all, "snapllm_chat_seconds_sum{model=\"m\"} 1000.3"), "sum");

    if (failures == 0) std::cout << "All metrics tests passed\n";
    return failures == 0 ? 0 : 1;
}
