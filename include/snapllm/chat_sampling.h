/**
 * @file chat_sampling.h
 * @brief How a model chooses the next token of a reply
 */

#pragma once

#include "snapllm/chat_session.h"

#include "llama.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace snapllm {

struct ChatMessageData;

struct SamplerDeleter {
    void operator()(llama_sampler* sampler) const { llama_sampler_free(sampler); }
};
using Sampler = std::unique_ptr<llama_sampler, SamplerDeleter>;

Sampler make_sampler(const llama_vocab* vocab, const ChatOptions& options);
/// Null if llama.cpp does not accept the grammar.
Sampler make_grammar(const llama_vocab* vocab, const std::string& grammar);
/// The next token that fits the grammar, or -1 if there is none.
int32_t sample_with_grammar(llama_sampler* sampler, llama_sampler* grammar, llama_context* context,
                            int32_t output);

/// `text` so that special tokens in it stay text, for use in a chat format and tokenize_chat().
std::string protect_markup(const llama_vocab* vocab, const std::string& text);
/// A chat in the format of the model, from its beginning. Empty if it cannot be read.
std::vector<int32_t> tokenize_chat(const llama_vocab* vocab, const std::string& text);

/// A chat in the format of the model, up to the start of the reply. Not for conversations that stay loaded.
std::string chat_text(const llama_model* model, const std::vector<ChatMessageData>& messages, bool no_think);

}  // namespace snapllm
