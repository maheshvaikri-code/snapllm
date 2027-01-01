/**
 * @file computer.h
 * @brief What this computer has for models: memory, its speed, and the graphics card
 */

#pragma once

#include "snapllm/model_advice.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace snapllm {

/// Memory of this computer, or of the container if it may use less. 0 if the system does not say.
uint64_t computer_memory();

/// The limit in a file of the Linux control groups, or nothing if there is none.
std::optional<uint64_t> memory_limit_from(const std::string& text);

/// How fast this computer reads its memory, in bytes per second. Measured the first time, which takes about a tenth of a second.
double memory_speed();

struct CardFacts {
    uint64_t memory = 0;               ///< Bytes
    double speed = 0;                  ///< Bytes per second, 0 if unknown
};

/// Asks the NVIDIA driver about a card with this name. Unlike CUDA, this takes no memory of the card.
/// Tests name a library of their own.
std::optional<CardFacts> ask_nvidia(const std::string& name, const std::string& library = {});
/// Memory of the AMD cards in this computer, the largest first. Only on Linux, where the driver has it in files.
std::vector<uint64_t> ask_amd(const std::string& folder = "/sys/bus/pci/devices");

/// The facts about this computer. `gpu_budget_mb` limits the memory of the GPU, 0 for no limit.
advice::Computer this_computer(bool use_gpu, size_t gpu_budget_mb);

}  // namespace snapllm
