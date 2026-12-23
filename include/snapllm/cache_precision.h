/**
 * @file cache_precision.h
 * @brief User-selectable storage precision for the inference (KV) cache.
 */

#pragma once

#include "llama.h"

#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace snapllm {

/**
 * Precision of the attention cache held in RAM/VRAM and in saved contexts.
 *
 * Model weights always keep the precision of their GGUF file. FP8 and FP4 are
 * the public names for ggml's block formats Q8_0 and Q4_0.
 */
enum class CachePrecision { FP16, FP8, FP4 };

constexpr const char* kDefaultCachePrecision = "fp8";

inline std::optional<CachePrecision> parse_cache_precision(std::string_view value) {
    if (value == "fp16") return CachePrecision::FP16;
    if (value == "fp8") return CachePrecision::FP8;
    if (value == "fp4") return CachePrecision::FP4;
    return std::nullopt;
}

inline const char* cache_precision_name(CachePrecision precision) {
    switch (precision) {
        case CachePrecision::FP16: return "fp16";
        case CachePrecision::FP4: return "fp4";
        case CachePrecision::FP8: break;
    }
    return "fp8";
}

inline ggml_type cache_precision_type(CachePrecision precision) {
    switch (precision) {
        case CachePrecision::FP16: return GGML_TYPE_F16;
        case CachePrecision::FP4: return GGML_TYPE_Q4_0;
        case CachePrecision::FP8: break;
    }
    return GGML_TYPE_Q8_0;
}

/**
 * Create a context with the requested cache precision.
 *
 * Block formats need flash attention and a head size divisible by the block
 * size. Models that lack either fall back to FP16 instead of failing to run.
 */
inline llama_context* init_context_with_precision(
    llama_model* model,
    llama_context_params params,
    CachePrecision precision) {
    params.type_k = params.type_v = cache_precision_type(precision);
    llama_context* context = llama_init_from_model(model, params);
    if (!context && precision != CachePrecision::FP16) {
        std::cerr << "[Cache Precision] " << cache_precision_name(precision)
                  << " is not supported by this model; using fp16" << std::endl;
        params.type_k = params.type_v = GGML_TYPE_F16;
        context = llama_init_from_model(model, params);
    }
    return context;
}

}  // namespace snapllm
