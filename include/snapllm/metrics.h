#pragma once
// What the server counts for monitoring, in the text format of Prometheus.

#include <array>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace snapllm::metrics {

/// Builds the text. The samples of a family must follow it directly.
class Text {
public:
    using Labels = std::initializer_list<std::pair<const char*, std::string>>;

    /// `type` is "counter", "gauge" or "histogram".
    void family(const std::string& name, const char* type, const char* help);
    void sample(double value, Labels labels = {}, const char* suffix = "");
    std::string take() { return std::move(text_); }

private:
    std::string name_;
    std::string text_;
};

/// The endpoint of a request, without names or ids. There are only few different
/// results, so nobody can fill the memory by asking for made-up paths.
std::string endpoint_label(std::string_view path);

/// Counts since the start of the server.
class Recorder {
public:
    static constexpr std::array<double, 12> kBuckets = {0.05, 0.1, 0.25, 0.5, 1, 2.5, 5, 10, 30, 60, 120, 300};

    void request(const std::string& method, std::string_view path, int status);
    /// `prompt_seconds` until the first word, `seconds` for the whole reply.
    void chat(const std::string& model, double prompt_seconds, double seconds);
    void write(Text& text) const;

private:
    struct Histogram {
        std::array<uint64_t, kBuckets.size()> counts{};
        uint64_t count = 0;
        double sum = 0.0;
        void add(double value);
    };
    static void write(Text& text, const std::map<std::string, Histogram>& histograms);

    mutable std::mutex mutex_;
    std::map<std::tuple<std::string, std::string, int>, uint64_t> requests_;
    std::map<std::string, Histogram> prompts_;
    std::map<std::string, Histogram> chats_;
};

}  // namespace snapllm::metrics
