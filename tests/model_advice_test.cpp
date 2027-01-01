// Which models a computer can run, and about how fast

#undef NDEBUG
#include "snapllm/computer.h"
#include "snapllm/model_advice.h"

#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

using namespace snapllm;
using advice::Place;
using advice::Role;

namespace {

constexpr uint64_t kGiB = 1ULL << 30;

advice::Computer computer(uint64_t memory_gib, double memory_gbs) { return {memory_gib * kGiB, memory_gbs * 1e9}; }

advice::Computer with_card(uint64_t memory_gib, double memory_gbs, uint64_t card_gib, double card_gbs) {
    auto result = computer(memory_gib, memory_gbs);
    result.gpu = "Card";
    result.gpu_memory = card_gib * kGiB;
    result.gpu_speed = card_gbs * 1e9;
    return result;
}

advice::Computer mac(uint64_t memory_gib, double memory_gbs) {
    auto result = computer(memory_gib, memory_gbs);
    result.gpu = "Apple";
    result.gpu_shares_memory = true;
    return result;
}

std::string names(const advice::Computer& computer, std::optional<uint64_t> space = std::nullopt) {
    std::string text;
    for (const auto& one : advice::suggest(computer, space)) {
        text += std::string(text.empty() ? "" : ", ") + (one.role == Role::Best ? "" : one.role == Role::Faster ? "faster " : "better ") + one.model->name;
    }
    return text;
}

bool about(double value, double wanted, double part = 0.25) { return std::abs(value - wanted) <= part * wanted; }

void test_speed() {
    // Measured on an Apple M6 with 16 GB, whose memory gives 130 GB/s to the processor
    const auto m6 = mac(16, 130);
    assert(about(advice::judge(m6, 2497280256).tokens_per_second, 39));
    assert(about(advice::judge(m6, 1834426016).tokens_per_second, 50));
    assert(about(advice::judge(computer(16, 130), 1834426016).tokens_per_second, 38));
    assert(about(advice::judge(computer(16, 130), 3032091584).tokens_per_second, 26));
    assert(about(advice::judge(m6, 4230976352, advice::share_read("granite-4.0-tiny-7B-A1B")).tokens_per_second, 83));
    // A model that is partly on the card is between both
    const auto pc = with_card(64, 50, 8, 400);
    const auto whole = advice::judge(pc, 5 * kGiB), part = advice::judge(pc, 14 * kGiB), none = advice::judge(computer(64, 50), 14 * kGiB);
    assert(whole.place == Place::Gpu && part.place == Place::PartlyGpu && none.place == Place::Processor);
    assert(whole.tokens_per_second > part.tokens_per_second && part.tokens_per_second > none.tokens_per_second);
    // Real chats correct it, but not without limit
    auto faster = m6;
    faster.correction = 2;
    assert(about(advice::judge(faster, kGiB).tokens_per_second, 2 * advice::judge(m6, kGiB).tokens_per_second, 0.01));
    faster.correction = 1000;
    assert(about(advice::judge(faster, kGiB).tokens_per_second, 3 * advice::judge(m6, kGiB).tokens_per_second, 0.01));
}

void test_size() {
    assert(!advice::judge(computer(8, 50), 9 * kGiB).runs() && advice::judge(computer(8, 50), 5 * kGiB).tight && !advice::judge(computer(8, 50), 2 * kGiB).tight);
    assert(!advice::judge(with_card(16, 50, 24, 900), 15 * kGiB).tight);      // All on the card
    assert(!advice::judge(with_card(16, 50, 8, 400), 60 * kGiB).runs());
    assert(advice::judge({}, kGiB).runs() && !advice::judge({}, 20 * kGiB).runs());   // Nothing is known: 8 GB
    auto unknown_card = with_card(16, 50, 0, 0);                               // Counts as if there was none
    assert(advice::judge(unknown_card, kGiB).place == Place::Processor);
}

void test_share() {
    for (const char* one : {"", "-", "-A", "B-A", "Qwen3-4B-GGUF", "x-A3B", "3B-A30B", "30B-A3", "30B-A3C", "0B-A0B", "99999999999B-A3B", "B-A3B"}) assert(advice::share_read(one) == 1);
    assert(about(advice::share_read("Qwen/Qwen3-30B-A3B-GGUF"), 0.2, 0.01));
    assert(about(advice::share_read("gemma-4-26b-a4b-it"), 8.0 / 26, 0.01));
    assert(about(advice::share_read("a-b-1.5B-A0.3B"), 0.4, 0.01));
}

void test_suggestions() {
    std::cout << "16 GB Mac: " << names(mac(16, 130)) << "\n8 GB laptop: " << names(computer(8, 40)) << "\n4 GB: " << names(computer(4, 15))
              << "\n32 GB PC: " << names(computer(32, 60)) << "\n8 GB card: " << names(with_card(32, 60, 8, 400)) << "\n12 GB card: " << names(with_card(32, 60, 12, 500))
              << "\n24 GB card: " << names(with_card(64, 60, 24, 936)) << "\n128 GB Mac: " << names(mac(128, 400)) << "\n32 GB Mac: " << names(mac(32, 130)) << std::endl;
    assert(names(mac(16, 130)) == "Qwen3 8B, faster Qwen3.5 4B, better Qwen3 14B");
    assert(names(computer(32, 60)).rfind("Qwen3.5 4B", 0) == 0);                 // An ordinary PC
    assert(names(with_card(32, 60, 8, 400)).rfind("Qwen3 8B", 0) == 0);          // All of it fits on the card
    assert(names(with_card(64, 60, 24, 936)) == "Qwen3.6 35B A3B");              // Nothing needs to be faster
    // Whatever the computer is: the first one is the best that runs well, and the others differ from it as they say
    for (const uint64_t memory : {2, 4, 8, 16, 32, 64, 128}) for (const double speed : {5, 15, 40, 130, 400}) for (const uint64_t card : {0, 4, 8, 12, 24, 48}) {
        const auto one = card ? with_card(memory, speed, card, 300) : computer(memory, speed);
        const auto found = advice::suggest(one);
        assert(found.size() <= 3);
        for (const auto& [role, model, fit] : found) {
            assert(fit.runs() && (found[0].role == Role::Best));
            if (role == Role::Faster) assert(fit.tokens_per_second > found[0].fit.tokens_per_second && model < found[0].model);
            if (role == Role::Better) assert(model > found[0].model && !fit.comfortable());
        }
    }
    assert(advice::suggest(computer(1, 10)).size() <= 1);
    assert(names(mac(16, 130), 1000000000) == "Qwen3.5 0.8B" && names(mac(16, 130), 1000).empty());
}

void test_best_file() {
    const auto pick = [](const advice::Computer& computer, std::optional<uint64_t> space = std::nullopt) {
        std::vector<advice::Offer> files;
        for (const auto& [name, size] : std::vector<std::pair<std::string, uint64_t>>{{"a-Q4_K_M.gguf", 3 * kGiB}, {"a-Q8_0.gguf", 5 * kGiB}, {"a-BF16.gguf", 9 * kGiB}}) {
            files.push_back({name, size, advice::judge(computer, size)});
        }
        const auto best = advice::best_of(files, space);
        return best ? files[*best].file : "";
    };
    assert(pick(with_card(64, 60, 24, 900)) == "a-Q8_0.gguf");                 // Never one that is not compressed
    assert(pick(mac(8, 100)) == "a-Q4_K_M.gguf");
    assert(pick(with_card(64, 60, 24, 900), 4 * kGiB) == "a-Q4_K_M.gguf");
    assert(pick(computer(2, 20)).empty() && !advice::best_of({}));
}

void test_history() {
    advice::SpeedHistory history;
    assert(history.correction() == 1);
    history.add(0, 5);
    history.add(5, 0);
    history.add(NAN, 5);
    assert(history.correction() == 1);
    for (int i = 0; i < 20; ++i) history.add(20, 10);
    history.add(1000, 10);                                                       // One odd chat
    assert(history.correction() == 2);
}

void test_hardware(const std::string& nvml) {
    assert(memory_limit_from("max") == std::nullopt && memory_limit_from("") == std::nullopt && memory_limit_from("9223372036854771712") == std::nullopt);
    assert(memory_limit_from("4294967296") == 4 * kGiB && !memory_limit_from("-5") && !memory_limit_from("0"));
    assert(computer_memory() > kGiB / 2);
    const double speed = memory_speed();
    std::cout << "This computer: " << computer_memory() / kGiB << " GiB, " << speed / 1e9 << " GB/s" << std::endl;
    assert(speed > 1e8 && speed < 1e13 && memory_speed() == speed);

    const auto card = ask_nvidia("NVIDIA GeForce RTX 3090", nvml);
    assert(card && card->memory == 24 * kGiB && about(card->speed, 936e9, 0.01));
    for (const char* other : {"", "NVIDIA GeForce RTX 309", "AMD Radeon"}) assert(!ask_nvidia(other, nvml));
    assert(!ask_nvidia("NVIDIA GeForce RTX 3090", nvml + ".missing"));

    const auto folder = std::filesystem::temp_directory_path() / "snapllm_model_advice_test";
    std::error_code error;
    for (const auto& [name, memory] : std::vector<std::pair<std::string, std::string>>{{"small", "536870912"}, {"large", "17163091968"}, {"odd", "-5"}, {"none", ""}}) {
        std::filesystem::create_directories(folder / name, error);
        std::ofstream(folder / name / "mem_info_vram_total") << memory << "\n";
    }
    assert((ask_amd(folder.string()) == std::vector<uint64_t>{17163091968ULL, 536870912ULL}));
    std::filesystem::remove_all(folder, error);
    assert(ask_amd(folder.string()).empty());
    const auto here = this_computer(true, 0);
    assert(here.memory == computer_memory() && this_computer(false, 0).gpu.empty());
}

}  // namespace

int main(int argc, char** argv) {
    assert(argc == 2);
    test_speed();
    test_size();
    test_share();
    test_suggestions();
    test_best_file();
    test_history();
    test_hardware(std::filesystem::path(argv[1]).make_preferred().string());
    std::cout << "Model advice tests passed" << std::endl;
}
