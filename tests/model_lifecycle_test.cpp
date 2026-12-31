#include "snapllm/gpu_offload.h"
#include "snapllm/vpid_bridge.h"

#include <cstddef>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <shared_mutex>
#include <string>
#include <vector>

using snapllm::model_lifecycle::budget_requires_eviction;
using snapllm::model_lifecycle::checked_model_size_mb;
using snapllm::model_lifecycle::ContextLifetimeTracker;
using snapllm::model_lifecycle::subtract_saturating;

int main() {
    int failures = 0;
    const auto check = [&](bool condition, const char* message) {
        if (!condition) {
            std::cerr << "FAIL: " << message << '\n';
            ++failures;
        }
    };
    check(subtract_saturating(500, 200) == 300, "ordinary subtraction");
    check(subtract_saturating(200, 200) == 0, "equal subtraction");
    check(subtract_saturating(100, 200) == 0, "saturating subtraction");
    check(!budget_requires_eviction(6000, 2000, 0), "unlimited budget");
    check(!budget_requires_eviction(3000, 2000, 7000), "under budget");
    check(!budget_requires_eviction(5000, 2000, 7000), "exact budget");
    check(budget_requires_eviction(5001, 2000, 7000), "over budget");
    check(budget_requires_eviction(8000, 0, 7000), "already over budget");
    check(
        budget_requires_eviction(
            static_cast<size_t>(-2),
            8,
            static_cast<size_t>(-1)),
        "overflow-safe budget");
    const auto fixture = std::filesystem::temp_directory_path() /
        ("snapllm_model_size_" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    {
        std::ofstream output(fixture, std::ios::binary);
        output.put('x');
    }
    const auto tiny_size = checked_model_size_mb(fixture);
    check(tiny_size && *tiny_size == 1, "non-empty files round up to one MB");
    std::error_code cleanup_error;
    std::filesystem::remove(fixture, cleanup_error);
    check(!checked_model_size_mb(fixture), "missing model size fails closed");

    // GPU recovery failures must be testable without requiring CUDA hardware.
    // The hooks are opt-in and reset immediately after each assertion.
    snapllm::VPIDBridge::set_rebalance_failure_for_test(true);
    snapllm::VPIDBridge recovery_bridge;
    check(!recovery_bridge.rebalance_gpu_memory(),
          "injected GPU rebalance failure is reported");
    snapllm::VPIDBridge::set_rebalance_failure_for_test(false);
    snapllm::VPIDBridge::set_reload_failure_for_test(true);
    check(!recovery_bridge.load_and_dequantize_model(
              "recovery-test", fixture.string()),
          "injected model reload failure is reported");
    snapllm::VPIDBridge::set_reload_failure_for_test(false);

    ContextLifetimeTracker lifetimes;
    auto lease = std::async(std::launch::async, [&lifetimes] {
        return lifetimes.acquire("model");
    }).get();
    auto unload = std::async(std::launch::async, [&lifetimes] {
        lifetimes.wait_for_zero("model");
        return true;
    });
    check(
        unload.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout,
        "model unload waits while a context lifetime lease exists");
    lease.reset();
    check(
        unload.wait_for(std::chrono::seconds(1)) == std::future_status::ready &&
            unload.get(),
        "model unload proceeds after context lifetime lease release");

    using snapllm::kAllGpuLayers;
    using snapllm::layers_mb;
    using snapllm::room_for_model_mb;
    using snapllm::usable_gpu_mb;
    const auto layers_that_fit = [](std::size_t model_mb, std::size_t free_mb, int layers) {
        return snapllm::layers_that_fit(model_mb, usable_gpu_mb(free_mb), layers);
    };
    check(layers_that_fit(8300, 12124, 36) == kAllGpuLayers,
          "an 8 GB model fits a 16 GB Mac");
    check(layers_that_fit(9700, 12124, 36) == kAllGpuLayers &&
              layers_that_fit(9701, 12124, 36) < 36,
          "a fifth of GPU memory stays free");
    check(layers_that_fit(44000, 49152, 80) == kAllGpuLayers,
          "the reserve is capped at 4 GB");
    check(layers_that_fit(20000, 12500, 40) == 20,
          "a model that does not fit is split in proportion");
    check(layers_that_fit(5000, 0, 36) == 0, "no free memory means no GPU layers");
    // Before, 7 GB were assumed for each GPU of NVIDIA
    check(layers_that_fit(4900, 3700, 36) == 21, "an 8B model is divided on a 4 GB GPU");
    check(layers_that_fit(4900, 7200, 36) == kAllGpuLayers, "and fits on an 8 GB GPU");
    check(layers_that_fit(18500, 23500, 64) == kAllGpuLayers, "a 32B model fits on a 24 GB GPU");
    check(snapllm::layers_that_fit(87000, 4 * usable_gpu_mb(23500), 80) < 80, "each GPU keeps a reserve of its own");
    for (const std::size_t model : {1U, 7U, 4900U, 16384U, 18500U, 44000U}) {
        check(layers_that_fit(model, room_for_model_mb(model), 36) == kAllGpuLayers, "a model fits in the room made for it");
        check(layers_mb(model, kAllGpuLayers, 36) == model && layers_mb(model, 37, 36) == model, "all layers take all of it");
        check(layers_mb(model, 0, 36) == 0, "no layers take nothing");
    }
    check(layers_mb(3700, 10, 36) == 1000, "some layers take their share");
    check(snapllm::gguf_layer_count("missing.gguf") == 32,
          "an unreadable file uses the fallback layer count");
    const auto gpu = snapllm::detect_gpu_memory();
    check(gpu.free_mb <= gpu.total_mb, "free GPU memory never exceeds the total");
    check(gpu.first_total_mb <= gpu.total_mb && (gpu.first_total_mb == 0) == (gpu.total_mb == 0) &&
              gpu.name.empty() == (gpu.total_mb == 0),
          "a GPU has a name and memory, or there is none");

    using snapllm::ChatMessageData;
    namespace chat = snapllm::chat;
    check(chat::common_prefix({1, 2, 3}, {1, 2, 4, 5}) == 2 &&
              chat::common_prefix({}, {1}) == 0 && chat::common_prefix({1, 2}, {1, 2}) == 2,
          "common prefix of two prompts");

    const auto filtered = [](const std::string& text, size_t size) {
        chat::EmptyThinkFilter filter;
        std::string output;
        for (size_t pos = 0; pos < text.size(); pos += size) {
            output += filter.push(text.substr(pos, size));
        }
        return output + filter.finish();
    };
    for (size_t size = 1; size < 40; ++size) {
        check(filtered("<think>\n\n</think>\n\nHello <think>", size) == "Hello <think>",
              "an empty reasoning block is hidden however it is split");
        check(filtered("<think>\nHmm</think>Hi", size) == "<think>\nHmm</think>Hi",
              "real reasoning is kept");
        check(filtered("<thin air>", size) == "<thin air>" && filtered("  Hi", size) == "  Hi",
              "other text is unchanged");
        check(filtered("<think>\n", size) == "<think>\n", "an unfinished block is not lost");
    }
    check(chat::closed_reasoning("{%- if enable_thinking is false %}{{- '<think>\\n\\n</think>\\n\\n' }}") ==
              "<think>\n\n</think>\n\n",
          "a template that defines replies without reasoning is recognised");
    check(chat::closed_reasoning("{{ '<think>\\n' }}").empty(),
          "other reasoning templates are left alone");
    check(chat::visible_reply("<think>\n\n</think>\n\nYes. \n") == "Yes.",
          "visible reply drops the empty block and outer whitespace");

    std::vector<ChatMessageData> history = {
        {"user", "a"}, {"assistant", "b"}, {"user", "c"}, {"assistant", "d"}, {"user", "e"}};
    check(chat::fingerprint("m", history, 2) != chat::fingerprint("n", history, 2) &&
              chat::fingerprint("m", {{"user", "ab"}}, 1) !=
                  chat::fingerprint("m", {{"usera", "b"}}, 1),
          "fingerprints separate models and fields");
    chat::CompactionStore store;
    check(!store.find("m", history), "nothing is compacted at first");
    store.put(chat::fingerprint("m", history, 2), "first");
    store.put(chat::fingerprint("m", history, 4), "second");
    const auto longest = store.find("m", history);
    check(longest && longest->covered == 4 && longest->summary == "second",
          "the longest compacted prefix wins");
    history[3].content = "edited";
    const auto edited = store.find("m", history);
    check(edited && edited->covered == 2 && edited->summary == "first",
          "an edited message invalidates later summaries");
    history.resize(2);
    check(!store.find("m", history), "a summary never replaces the whole conversation");

    if (failures == 0) {
        std::cout << "model lifecycle accounting tests passed\n";
    }
    return failures == 0 ? 0 : 1;
}
