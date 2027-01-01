#include "snapllm/model_advice.h"

#include "snapllm/gpu_offload.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace snapllm::advice {
namespace {

constexpr double kGb = 1e9;
constexpr uint64_t kMb = 1024 * 1024;

/// How much of the speed of the memory arrives in practice, measured on an Apple M6
constexpr double kOnGpu = 0.7;
constexpr double kOnProcessor = 0.55;
/// Work for each token that does not depend on the size
constexpr double kSecondsPerToken = 0.001;
/// Almost every dedicated graphics card is faster than this
constexpr double kSlowGpu = 100 * kGb;
/// If it could not be measured: two channels of DDR4
constexpr double kSlowMemory = 35 * kGb;
constexpr uint64_t kUnknownMemory = 8 * 1024 * kMb;

constexpr double kFast = 25;
constexpr double kGood = 8;            // About 6 words, which is faster than most people read
constexpr double kMoreThanEnough = 50;
constexpr double kBarelyUsable = 3;

/// A model with the memory for a conversation
double with_chat(uint64_t size) { return static_cast<double>(size) * 1.1 + 1 * kGb; }

/// Files with 16 or 32 bits for each weight are for training. They are much slower, and hardly better.
bool is_uncompressed(const std::string& file) {
    std::string name = file.substr(file.rfind('/') + 1);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return name.find("f16") != std::string::npos || name.find("f32") != std::string::npos;
}

}  // namespace

bool Fit::comfortable() const {
    return runs() && !tight && tokens_per_second >= (place == Place::PartlyGpu ? kFast : kGood);
}

Speed Fit::speed() const {
    return tokens_per_second >= kFast ? Speed::Fast : tokens_per_second >= kGood ? Speed::Good : Speed::Slow;
}

double share_read(const std::string& name) {
    // <all>B-A<active>B, each with up to one decimal
    const auto number_before = [&](size_t end) {
        size_t begin = end;
        while (begin > 0 && (std::isdigit(static_cast<unsigned char>(name[begin - 1])) || name[begin - 1] == '.')) --begin;
        return end - begin > 0 && end - begin < 8 ? std::atof(name.substr(begin, end - begin).c_str()) : 0.0;
    };
    for (size_t at = name.find('-'); at != std::string::npos; at = name.find('-', at + 1)) {
        if (at == 0 || at + 2 >= name.size() || std::toupper(static_cast<unsigned char>(name[at - 1])) != 'B' ||
            std::toupper(static_cast<unsigned char>(name[at + 1])) != 'A') continue;
        size_t end = at + 2;
        while (end < name.size() && (std::isdigit(static_cast<unsigned char>(name[end])) || name[end] == '.')) ++end;
        if (end == name.size() || std::toupper(static_cast<unsigned char>(name[end])) != 'B') continue;
        const double all = number_before(at - 1);
        const double active = number_before(end);
        // Its parts are spread over the memory, and choosing them takes time, too
        if (all > 0 && active > 0 && active < all) return std::min(1.0, 2 * active / all);
    }
    return 1;
}

Fit judge(const Computer& computer, uint64_t size, double share) {
    Fit fit;
    const double memory = static_cast<double>(computer.memory ? computer.memory : kUnknownMemory);
    const double bytes = static_cast<double>(size);
    const double read = bytes * std::clamp(share, 0.01, 1.0);
    const double memory_speed = computer.memory_speed > 0 ? computer.memory_speed : kSlowMemory;
    const bool own_memory = !computer.gpu.empty() && !computer.gpu_shares_memory && computer.gpu_memory > 0;

    double on_gpu = 0;                 // Part of the model
    if (!computer.gpu.empty() && computer.gpu_shares_memory) {
        on_gpu = 1;
    } else if (own_memory) {
        const size_t all = static_cast<size_t>(computer.gpu_memory / kMb);
        const size_t needed = static_cast<size_t>(size / kMb) + 1;
        on_gpu = room_for_model_mb(needed) <= all ? 1 : std::min(0.99, static_cast<double>(usable_gpu_mb(all)) / static_cast<double>(needed));
    }
    if (!own_memory || on_gpu < 1) {
        const double rest = own_memory ? bytes * (1 - on_gpu) : bytes;
        if (rest * 1.2 > memory) return fit;
        fit.tight = with_chat(static_cast<uint64_t>(rest)) > memory * 0.55;
    }
    fit.place = on_gpu >= 1 ? Place::Gpu : on_gpu > 0 ? Place::PartlyGpu : Place::Processor;
    const double gpu_speed = computer.gpu_shares_memory ? memory_speed : computer.gpu_speed > 0 ? computer.gpu_speed : kSlowGpu;
    const double seconds = read * on_gpu / (gpu_speed * kOnGpu) + read * (1 - on_gpu) / (memory_speed * kOnProcessor) + kSecondsPerToken;
    fit.tokens_per_second = std::clamp(computer.correction, 0.33, 3.0) / seconds;
    return fit;
}

void SpeedHistory::add(double real, double expected) {
    if (!(real > 0) || !(expected > 0)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (ratios_.size() >= 9) ratios_.erase(ratios_.begin());
    ratios_.push_back(real / expected);
}

double SpeedHistory::correction() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ratios_.empty()) return 1;
    std::vector<double> sorted = ratios_;
    std::sort(sorted.begin(), sorted.end());
    return sorted[sorted.size() / 2];
}

const std::vector<Model>& known_models() {
    // scripts/check_suggested_models.mjs compares this list with Hugging Face
    static const std::vector<Model> models = {
        {"Qwen3.5 0.8B", "Very small. Good for a quick try, but it makes many mistakes.",
         "ggml-org/Qwen3.5-0.8B-GGUF", "Qwen3.5-0.8B-Q8_0.gguf", 833590240},
        {"Qwen3 1.7B", "Small. For simple questions and short texts.",
         "Qwen/Qwen3-1.7B-GGUF", "Qwen3-1.7B-Q8_0.gguf", 1834426016},
        {"Qwen3.5 4B", "For everyday questions.",
         "ggml-org/Qwen3.5-4B-GGUF", "Qwen3.5-4B-Q4_K_M.gguf", 3032091584},
        {"Qwen3 8B", "For everyday questions and longer texts.",
         "Qwen/Qwen3-8B-GGUF", "Qwen3-8B-Q4_K_M.gguf", 5027783488},
        {"Qwen3 14B", "For harder questions.",
         "Qwen/Qwen3-14B-GGUF", "Qwen3-14B-Q4_K_M.gguf", 9001752960},
        {"Qwen3.8 27B", "For hard questions and code.",
         "ggml-org/Qwen3.8-27B-GGUF", "Qwen3.8-27B-Q4_K_M.gguf", 19403678976},
        {"Qwen3.6 35B A3B", "For hard questions and code. Fast for its size, because it uses only a part of itself for each word.",
         "ggml-org/Qwen3.6-35B-A3B-GGUF", "Qwen3.6-35B-A3B-Q4_K_M.gguf", 20542732576},
    };
    return models;
}

std::vector<Suggestion> suggest(const Computer& computer, std::optional<uint64_t> free_space) {
    std::vector<Suggestion> usable;
    for (const auto& model : known_models()) {
        const Fit fit = judge(computer, model.size, share_read(model.repository));
        if (fit.runs() && (!free_space || model.size <= *free_space)) usable.push_back({Role::Best, &model, fit});
    }
    if (usable.empty()) return {};
    const auto speed = [](const Suggestion& one) { return one.fit.tokens_per_second; };
    size_t best = 0;                   // The smallest, if none runs comfortably
    for (size_t i = 0; i < usable.size(); ++i) if (usable[i].fit.comfortable()) best = i;

    std::vector<Suggestion> result{usable[best]};
    for (size_t i = best; i-- > 0 && speed(usable[best]) < kMoreThanEnough;) {
        if (speed(usable[i]) < 1.5 * speed(usable[best])) continue;
        result.push_back({Role::Faster, usable[i].model, usable[i].fit});
        break;
    }
    for (size_t i = best + 1; i < usable.size(); ++i) {
        if (speed(usable[i]) < kBarelyUsable) continue;
        result.push_back({Role::Better, usable[i].model, usable[i].fit});
        break;
    }
    return result;
}

std::optional<size_t> best_of(const std::vector<Offer>& files, std::optional<uint64_t> free_space) {
    std::optional<size_t> best, smallest;
    for (size_t i = 0; i < files.size(); ++i) {
        const Offer& one = files[i];
        if (!one.fit.runs() || (free_space && one.size > *free_space)) continue;
        if (!smallest || one.size < files[*smallest].size) smallest = i;
        if (one.fit.comfortable() && !is_uncompressed(one.file) && (!best || one.size > files[*best].size)) best = i;
    }
    return best ? best : smallest;
}

}  // namespace snapllm::advice
