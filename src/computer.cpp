#include "snapllm/computer.h"

#include "snapllm/gpu_offload.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace snapllm {
namespace {

std::optional<std::string> first_line(const std::string& path) {
    std::ifstream file(path);
    std::string line;
    if (!file || !std::getline(file, line)) return std::nullopt;
    return line;
}

std::optional<uint64_t> number_from(const std::string& text) {
    if (text.empty() || text.size() > 19 || text.find_first_not_of("0123456789") != std::string::npos) return std::nullopt;
    return std::stoull(text);
}

double measure_memory_speed(uint64_t memory) {
    // Larger than the caches of almost every processor, but small enough for a small computer
    const size_t bytes = static_cast<size_t>(std::clamp<uint64_t>(memory / 32, 32ULL << 20, 256ULL << 20));
    const size_t threads = std::clamp<size_t>(std::thread::hardware_concurrency(), 1, 16);
    std::vector<uint64_t> data(bytes / sizeof(uint64_t), 1);
    const size_t part = data.size() / threads / 8 * 8;
    double best = 0;
    for (int round = 0; round < 3; ++round) {
        std::vector<uint64_t> sums(threads * 16);      // Far apart, so that the processors do not wait for each other
        std::vector<std::thread> workers;
        const auto begin = std::chrono::steady_clock::now();
        for (size_t t = 0; t < threads; ++t) {
            workers.emplace_back([&, t] {
                const uint64_t* from = data.data() + t * part;
                uint64_t lanes[8] = {};
                for (size_t i = 0; i < part; i += 8) for (size_t lane = 0; lane < 8; ++lane) lanes[lane] += from[i + lane];
                for (const uint64_t lane : lanes) sums[t * 16] += lane;
            });
        }
        for (auto& worker : workers) worker.join();
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        uint64_t all = 0;
        for (const uint64_t sum : sums) all += sum;
        // The sum is used, so that the compiler cannot leave out the reading
        if (all == part * threads && seconds > 0) best = (std::max)(best, static_cast<double>(part * threads * sizeof(uint64_t)) / seconds);
    }
    return best;
}

class Library {
public:
    explicit Library(const std::string& path) {
#ifdef _WIN32
        // Only from the folder of Windows, where nobody else can put a file
        handle_ = path.empty() ? LoadLibraryExA("nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) : LoadLibraryExA(path.c_str(), nullptr, 0);
#elif defined(__APPLE__)
        if (!path.empty()) handle_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#else
        handle_ = dlopen(path.empty() ? "libnvidia-ml.so.1" : path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
    }
    ~Library() {
        if (!handle_) return;
#ifdef _WIN32
        FreeLibrary(handle_);
#else
        dlclose(handle_);
#endif
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    template <typename Function>
    Function find(const char* name) const {
        if (!handle_) return nullptr;
#ifdef _WIN32
        return reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(handle_, name)));
#else
        return reinterpret_cast<Function>(dlsym(handle_, name));
#endif
    }

private:
#ifdef _WIN32
    HMODULE handle_ = nullptr;
#else
    void* handle_ = nullptr;
#endif
};

}  // namespace

std::optional<uint64_t> memory_limit_from(const std::string& text) {
    const auto limit = number_from(text);          // "max" means none, and so does a number that no computer has
    return limit && *limit > 0 && *limit < (1ULL << 50) ? limit : std::nullopt;
}

uint64_t computer_memory() {
#ifdef _WIN32
    MEMORYSTATUSEX memory;
    memory.dwLength = sizeof(memory);
    return GlobalMemoryStatusEx(&memory) ? memory.ullTotalPhys : 0;
#else
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long page_size = sysconf(_SC_PAGESIZE);
    uint64_t memory = pages > 0 && page_size > 0 ? static_cast<uint64_t>(pages) * static_cast<uint64_t>(page_size) : 0;
#ifdef __linux__
    for (const char* file : {"/sys/fs/cgroup/memory.max", "/sys/fs/cgroup/memory/memory.limit_in_bytes"}) {
        const auto text = first_line(file);
        const auto limit = text ? memory_limit_from(*text) : std::nullopt;
        if (limit && (memory == 0 || *limit < memory)) memory = *limit;
    }
#endif
    return memory;
#endif
}

double memory_speed() {
    static const double speed = [] {
        try {
            return measure_memory_speed(computer_memory());
        } catch (const std::exception&) {          // No memory or threads left for it
            return 0.0;
        }
    }();
    return speed;
}

std::optional<CardFacts> ask_nvidia(const std::string& name, const std::string& library) {
    // The parts of nvml.h that are needed. The driver keeps them stable for older programs
    using Device = struct nvmlDevice_st*;
    struct Memory { unsigned long long total, free, used; };
    constexpr int kOk = 0, kMemoryClock = 2;
    const Library nvml(library);
    const auto init = nvml.find<int (*)()>("nvmlInit_v2");
    const auto shutdown = nvml.find<int (*)()>("nvmlShutdown");
    const auto get_count = nvml.find<int (*)(unsigned int*)>("nvmlDeviceGetCount_v2");
    const auto get_device = nvml.find<int (*)(unsigned int, Device*)>("nvmlDeviceGetHandleByIndex_v2");
    const auto get_name = nvml.find<int (*)(Device, char*, unsigned int)>("nvmlDeviceGetName");
    const auto get_memory = nvml.find<int (*)(Device, Memory*)>("nvmlDeviceGetMemoryInfo");
    const auto get_width = nvml.find<int (*)(Device, unsigned int*)>("nvmlDeviceGetMemoryBusWidth");
    const auto get_clock = nvml.find<int (*)(Device, int, unsigned int*)>("nvmlDeviceGetMaxClockInfo");
    if (!init || !shutdown || !get_count || !get_device || !get_name || !get_memory || init() != kOk) return std::nullopt;
    std::optional<CardFacts> facts;
    unsigned int count = 0;
    if (get_count(&count) != kOk) count = 0;
    for (unsigned int i = 0; i < count && !facts; ++i) {
        Device device = nullptr;
        char text[128] = {};
        Memory memory{};
        if (get_device(i, &device) != kOk || get_name(device, text, sizeof(text) - 1) != kOk || name != text ||
            get_memory(device, &memory) != kOk || memory.total == 0) continue;
        facts = CardFacts{memory.total, 0};
        unsigned int bits = 0, megahertz = 0;
        if (get_width && get_clock && get_width(device, &bits) == kOk && get_clock(device, kMemoryClock, &megahertz) == kOk) {
            facts->speed = bits / 8.0 * megahertz * 1e6 * 2;       // Two transfers for each step of the clock
        }
    }
    shutdown();
    return facts;
}

std::vector<uint64_t> ask_amd(const std::string& folder) {
    std::vector<uint64_t> cards;
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        const auto text = first_line((it->path() / "mem_info_vram_total").string());
        const auto memory = text ? number_from(*text) : std::nullopt;
        if (memory && *memory > 0) cards.push_back(*memory);
    }
    std::sort(cards.begin(), cards.end(), std::greater<>());
    return cards;
}

advice::Computer this_computer(bool use_gpu, size_t gpu_budget_mb) {
    constexpr uint64_t kMb = 1024 * 1024;
    advice::Computer computer;
    computer.memory = computer_memory();
    computer.memory_speed = memory_speed();
    if (!use_gpu) return computer;
    const GpuMemory gpu = recent_gpu_memory();
    if (gpu.devices.empty()) return computer;
    computer.gpu = gpu.name;
    computer.gpu_shares_memory = gpu.shared;
    if (gpu.shared) return computer;

    // The drivers are asked once: cards do not change while the server runs
    static std::mutex mutex;
    static std::map<std::string, CardFacts> known;
    std::lock_guard<std::mutex> lock(mutex);
    static const std::vector<uint64_t> amd = gpu_support() == "ROCm" ? ask_amd() : std::vector<uint64_t>();
    double slowest = std::numeric_limits<double>::infinity();
    for (size_t i = 0; i < gpu.devices.size(); ++i) {
        const auto& device = gpu.devices[i];
        auto found = known.find(device.name);
        if (found == known.end()) found = known.emplace(device.name, ask_nvidia(device.name).value_or(CardFacts{})).first;
        const uint64_t told = found->second.memory > 0 ? found->second.memory : i < amd.size() ? amd[i] : 0;
        computer.gpu_memory += device.total_mb ? *device.total_mb * kMb : told;
        slowest = (std::min)(slowest, found->second.speed);
    }
    computer.gpu_speed = slowest;      // They work one after the other
    if (gpu_budget_mb > 0) computer.gpu_memory = (std::min)(computer.gpu_memory, static_cast<uint64_t>(gpu_budget_mb) * kMb);
    return computer;
}

}  // namespace snapllm
