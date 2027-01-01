/**
 * @file model_advice.h
 * @brief Which models a computer can run, and about how fast
 *
 * For each token, a computer reads the weights of the model once. So the speed of its memory, divided by the
 * size of the model, says about how fast it writes. This needs no list of computers or graphics cards.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace snapllm::advice {

struct Computer {
    uint64_t memory = 0;               ///< Bytes, 0 if unknown
    double memory_speed = 0;           ///< Bytes per second
    std::string gpu;                   ///< Name, or empty if models only run on the processor
    uint64_t gpu_memory = 0;           ///< Bytes of all GPUs together, 0 if unknown
    bool gpu_shares_memory = false;    ///< It uses the memory of the computer, as in a Mac
    double gpu_speed = 0;              ///< Bytes per second of its own memory, 0 if unknown
    double correction = 1;             ///< Real speeds of chats on this computer, divided by the expected ones
};

enum class Place { Gpu, PartlyGpu, Processor, Nowhere };
enum class Speed { Fast, Good, Slow };

struct Fit {
    Place place = Place::Nowhere;      ///< Nowhere: the model is too large
    bool tight = false;                ///< Little memory is left for other programs
    double tokens_per_second = 0;      ///< 0 if it does not fit

    bool runs() const { return place != Place::Nowhere; }
    /// It answers at a good speed and leaves room for other programs. If only a part fits on the graphics card,
    /// the speed is less certain, so it has to be a high one.
    bool comfortable() const;
    Speed speed() const;
};

/// What part of a model is read for each token. "30B-A3B" in a name means: 3 of 30 billion weights are active.
double share_read(const std::string& name);

Fit judge(const Computer& computer, uint64_t size, double share = 1);

/// Compares the speed of real chats with the expected one. Keeps the latest ones, and only in memory.
class SpeedHistory {
public:
    void add(double real, double expected);
    /// The middle one, so that a single odd chat changes nothing. 1 without any.
    double correction() const;

private:
    mutable std::mutex mutex_;
    std::vector<double> ratios_;       ///< Oldest first
};

struct Model {
    std::string name;
    std::string text;
    std::string repository;
    std::string file;
    uint64_t size;
};

/// From small to large. All are for chats, and free with the Apache 2.0 license.
const std::vector<Model>& known_models();

enum class Role { Best, Faster, Better };

struct Suggestion {
    Role role;
    const Model* model;
    Fit fit;
};

/// The best model that runs comfortably, then a faster one and a better one that is slower, if there are any.
/// Leaves out files that are larger than the free space. Empty if nothing fits.
std::vector<Suggestion> suggest(const Computer& computer, std::optional<uint64_t> free_space = std::nullopt);

struct Offer {
    std::string file;
    uint64_t size = 0;
    Fit fit;
};

/// The file to choose among the sizes of one model: the most exact one that still runs comfortably.
std::optional<size_t> best_of(const std::vector<Offer>& files, std::optional<uint64_t> free_space = std::nullopt);

}  // namespace snapllm::advice
