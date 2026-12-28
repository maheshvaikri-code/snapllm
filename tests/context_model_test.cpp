// Saves, reloads and queries contexts with a real (tiny, untrained) model.
#include "snapllm/context_manager.h"
#include "snapllm/model_manager.h"

#include "ggml.h"
#include "gguf.h"

#include <stdexcept>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using snapllm::ContextManager;
using snapllm::ContextQueryResult;
using snapllm::DocumentError;

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

/// A Llama model with random weights whose vocabulary is single bytes.
bool write_model(const fs::path& path, uint32_t seed) {
    constexpr int64_t embd = 64, ff = 64, layers = 2;
    std::vector<std::string> names = {"<unk>", "<s>", "</s>"};
    std::vector<int32_t> types = {2, 3, 3};  // unknown, control, control
    for (int byte = 0; byte < 256; ++byte) {
        char name[8];
        std::snprintf(name, sizeof(name), "<0x%02X>", byte);
        names.push_back(name);
        types.push_back(6);  // byte
    }
    std::vector<const char*> tokens;
    for (const auto& name : names) tokens.push_back(name.c_str());
    const std::vector<float> scores(names.size(), 0.0f);
    const auto vocab = static_cast<int64_t>(names.size());

    gguf_context* file = gguf_init_empty();
    gguf_set_val_str(file, "general.architecture", "llama");
    gguf_set_val_u32(file, "llama.context_length", 4096);
    gguf_set_val_u32(file, "llama.embedding_length", embd);
    gguf_set_val_u32(file, "llama.block_count", layers);
    gguf_set_val_u32(file, "llama.feed_forward_length", ff);
    gguf_set_val_u32(file, "llama.attention.head_count", 2);
    gguf_set_val_f32(file, "llama.attention.layer_norm_rms_epsilon", 1e-5f);
    gguf_set_val_str(file, "tokenizer.ggml.model", "llama");
    gguf_set_arr_str(file, "tokenizer.ggml.tokens", tokens.data(), tokens.size());
    gguf_set_arr_data(file, "tokenizer.ggml.scores", GGUF_TYPE_FLOAT32, scores.data(), scores.size());
    gguf_set_arr_data(file, "tokenizer.ggml.token_type", GGUF_TYPE_INT32, types.data(), types.size());
    gguf_set_val_u32(file, "tokenizer.ggml.bos_token_id", 1);
    gguf_set_val_u32(file, "tokenizer.ggml.eos_token_id", 2);
    gguf_set_val_u32(file, "tokenizer.ggml.unknown_token_id", 0);

    ggml_context* tensors = ggml_init({4 * 1024 * 1024, nullptr, false});
    std::mt19937 random(seed);
    const auto add = [&](const std::string& name, int64_t columns, int64_t rows) {
        ggml_tensor* tensor = rows == 0
            ? ggml_new_tensor_1d(tensors, GGML_TYPE_F32, columns)
            : ggml_new_tensor_2d(tensors, GGML_TYPE_F32, columns, rows);
        ggml_set_name(tensor, name.c_str());
        auto* values = static_cast<float*>(tensor->data);
        for (int64_t i = 0; i < ggml_nelements(tensor); ++i) {
            values[i] = rows == 0 ? 1.0f
                : static_cast<float>(random() % 2000) / 1000.0f - 1.0f;
        }
        // Never end an answer early: a zero is not the best of 259 random scores
        if (name == "output.weight") std::fill_n(values + 2 * embd, embd, 0.0f);
        gguf_add_tensor(file, tensor);
    };
    add("token_embd.weight", embd, vocab);
    add("output_norm.weight", embd, 0);
    add("output.weight", embd, vocab);
    for (int64_t layer = 0; layer < layers; ++layer) {
        const std::string prefix = "blk." + std::to_string(layer) + ".";
        add(prefix + "attn_norm.weight", embd, 0);
        for (const char* part : {"attn_q", "attn_k", "attn_v", "attn_output"}) {
            add(prefix + part + ".weight", embd, embd);
        }
        add(prefix + "ffn_norm.weight", embd, 0);
        add(prefix + "ffn_gate.weight", embd, ff);
        add(prefix + "ffn_down.weight", ff, embd);
        add(prefix + "ffn_up.weight", embd, ff);
    }
    const bool written = gguf_write_to_file(file, path.string().c_str(), false);
    ggml_free(tensors);
    gguf_free(file);
    return written;
}

snapllm::ContextSpec document(const std::string& text) {
    snapllm::ContextSpec spec(text, "tiny");
    spec.name = "Handbook";
    spec.context_size = 2048;
    return spec;
}

ContextQueryResult ask(ContextManager& contexts, const snapllm::ContextHandle& handle,
                       uint32_t max_tokens = 24, int context_size = 2048) {
    snapllm::ContextQueryConfig config;
    config.max_tokens = max_tokens;
    config.temperature = 0.0f;
    config.context_size = context_size;
    return contexts.query(handle, "What does it say?", config);
}

size_t cache_files(const snapllm::WorkspacePaths& paths) {
    size_t count = 0;
    for (const auto& tier : {paths.contexts_hot, paths.contexts_warm, paths.contexts_cold}) {
        for (const auto& entry : fs::directory_iterator(tier)) {
            count += entry.is_regular_file() ? 1 : 0;
        }
    }
    return count;
}

/// Chats are listed while a reply is written and as long as they stay loaded.
void check_chat_sessions(snapllm::ModelManager& models) {
    const auto bridge = models.get_bridge();
    const auto chat = [&](bool reuse) {
        snapllm::ChatOptions options;
        options.max_tokens = 400;  // Long enough to still be written at the first token
        options.context_size = 1024;
        options.reuse_session = reuse;
        snapllm::ChatStats stats;
        std::vector<snapllm::ChatSessionInfo> during;
        bridge->generate_chat("tiny", {{"user", "Hello"}},
            [&](const std::string&, int, bool) {
                if (stats.generated_tokens == 1) during = bridge->chat_session_infos();
                return stats.generated_tokens < 4;
            }, options, stats);
        expect(stats.error.empty(), "a chat works: " + stats.error);
        return during;
    };
    expect(bridge->chat_session_infos().empty(), "no chat is listed at first");
    expect(chat(false).empty() && bridge->chat_session_infos().empty(),
           "a chat that is not kept is not listed");
    const auto during = chat(true);
    expect(during.size() == 1 && during[0].in_use, "a chat is listed while it replies");
    const auto after = bridge->chat_session_infos();
    expect(after.size() == 1 && after[0].model_name == "tiny" && !after[0].in_use &&
               after[0].token_count > 0 && after[0].context_size == 1024,
           "a kept chat is listed with its size");
    bridge->release_chat_sessions();
    expect(bridge->chat_session_infos().empty(), "a released chat is not listed");
}

struct Chat {
    std::string owner;
    std::vector<snapllm::ChatMessageData> messages;
    int max_tokens = 32;
    snapllm::ChatStats stats;
    std::string text;
};

void answer(snapllm::ModelManager& models, Chat& chat, int context_size = 2048) {
    snapllm::ChatOptions options;
    options.max_tokens = chat.max_tokens;
    options.temperature = 0.0f;
    options.context_size = context_size;
    options.owner = chat.owner;
    chat.stats = {};
    chat.text.clear();
    models.get_bridge()->generate_chat("tiny", chat.messages, [&](const std::string& text, int, bool) {
        chat.text += text;
        return true;
    }, options, chat.stats);
}

void answer_together(snapllm::ModelManager& models, std::vector<Chat>& chats) {
    std::vector<std::thread> threads;
    for (auto& chat : chats) threads.emplace_back([&] { answer(models, chat); });
    for (auto& thread : threads) thread.join();
}

std::string words(const std::string& word, size_t count) {
    std::string text;
    for (size_t i = 0; i < count; ++i) text += word + " ";
    return text;
}

/// Several chats with one model at the same time, in memory for one full conversation.
void check_parallel_chats(snapllm::ModelManager& models) {
    const auto bridge = models.get_bridge();
    bridge->set_chat_limits(4, 1);
    // Chats that are computed together are rounded a little differently. With fp8, that can
    // grow enough to change a reply of this random model, whose best words are nearly equal.
    // With fp16 it stays tiny, so another reply means that chats got mixed up.
    const auto precision = bridge->cache_precision();
    bridge->set_cache_precision(snapllm::CachePrecision::FP16);
    const auto ask = [&](const std::string& owner, const std::string& question) {
        Chat chat;
        chat.owner = owner;
        chat.messages = {{"user", question}};
        answer(models, chat);
        return chat;
    };

    std::vector<Chat> together;
    for (int i = 0; i < 5; ++i) {
        together.push_back({"", {{"user", words("Question" + std::to_string(i), 3 + 2 * static_cast<size_t>(i))}}, 32, {}, {}});
    }
    std::vector<Chat> alone = together;
    for (auto& chat : alone) {
        bridge->release_chat_sessions();
        answer(models, chat);
    }
    bridge->release_chat_sessions();
    answer_together(models, together);
    for (size_t i = 0; i < alone.size(); ++i) {
        expect(together[i].stats.error.empty(), "chats at the same time work: " + together[i].stats.error);
        expect(!alone[i].text.empty() && together[i].text == alone[i].text,
               "chat " + std::to_string(i) + " gets the same reply as alone");
    }
    bridge->release_chat_sessions();
    bridge->set_cache_precision(precision);

    // Two chats with the same long instructions do not push each other out
    bridge->release_chat_sessions();
    std::vector<Chat> similar;
    for (const char* question : {"First?", "Second?"}) {
        similar.push_back({"", {{"system", words("Rule", 60)}, {"user", question}}, 16, {}, {}});
        answer(models, similar.back());
    }
    expect(similar[1].stats.reused_tokens > 300, "the instructions are read only once");
    for (auto& chat : similar) {
        const size_t loaded = chat.stats.prompt_tokens;
        chat.messages.push_back({"assistant", chat.text});
        chat.messages.push_back({"user", "Go on"});
        answer(models, chat);
        expect(chat.stats.reused_tokens >= loaded, "both chats are still loaded: " +
               std::to_string(chat.stats.reused_tokens) + " of " + std::to_string(loaded));
    }
    bridge->release_chat_sessions();
    answer_together(models, together);

    // Every conversation goes on where it was
    for (auto& chat : together) {
        chat.messages.push_back({"assistant", chat.text});
        chat.messages.push_back({"user", "Go on"});
    }
    answer_together(models, together);
    for (const auto& chat : together) {
        expect(chat.stats.error.empty() && chat.stats.reused_tokens * 2 > chat.stats.prompt_tokens,
               "a conversation is still loaded after others: " + std::to_string(chat.stats.reused_tokens) +
               " of " + std::to_string(chat.stats.prompt_tokens));
    }

    // One API key must not notice what another one asked
    bridge->release_chat_sessions();
    const std::string secret = words("secret", 60);
    expect(ask("alice", secret).stats.reused_tokens == 0, "nothing is loaded at first");
    expect(ask("bob", secret).stats.reused_tokens == 0, "another key does not find the chat");
    expect(ask("alice", secret).stats.reused_tokens > 60, "the same key does");

    // The same beginning is read once, and the first conversation stays as it is
    const auto branch = ask("alice", secret + words("and more", 40));
    expect(branch.stats.reused_tokens > 60, "a chat with the same beginning shares it");

    // More than fits: the chats take turns
    std::vector<Chat> large;
    for (int i = 0; i < 4; ++i) {
        large.push_back({"", {{"user", words("Large" + std::to_string(i), 60)}}, 400, {}, {}});
    }
    answer_together(models, large);
    for (const auto& chat : large) {
        expect(chat.stats.error.empty() && chat.stats.generated_tokens > 0,
               "chats that do not fit at the same time wait: " + chat.stats.error);
    }
    size_t loaded = 0;
    for (const auto& info : bridge->chat_session_infos()) {
        loaded += info.token_count;
        expect(!info.in_use, "no conversation is in use afterwards");
    }
    expect(loaded > 0 && loaded <= 2048, "the memory is never exceeded: " + std::to_string(loaded));

    // Some clients leave, and the model is released, while others are answered
    std::vector<std::thread> threads;
    std::atomic<int> failed{0};
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&, i] {
            for (int round = 0; round < 5; ++round) {
                snapllm::ChatOptions options;
                options.max_tokens = 60;
                options.context_size = 2048;
                options.reuse_session = i % 3 != 0;
                snapllm::ChatStats stats;
                const size_t limit = i % 2 == 0 ? 5 : 1000;
                try {
                    bridge->generate_chat("tiny", {{"user", words("Client" + std::to_string(i), 20)}},
                        [&](const std::string&, int, bool done) {
                            if (i == 7 && !done) throw std::runtime_error("client failed");
                            return stats.generated_tokens < limit;
                        }, options, stats);
                } catch (const std::runtime_error&) {
                    if (i != 7) ++failed;
                }
                if (!stats.error.empty() || (limit == 5 && stats.generated_tokens > 5)) ++failed;
            }
        });
    }
    for (int i = 0; i < 20; ++i) {
        bridge->release_chat_sessions();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    for (auto& thread : threads) thread.join();
    expect(failed == 0, "clients that leave do not disturb others");
    bridge->release_chat_sessions();
    bridge->set_chat_limits(1, 1);
}

/// Replies are found only after the same messages.
void check_reply_store() {
    snapllm::chat::ReplyStore replies;
    const std::string raw = "<think>\n\n</think>\n\nHello";
    replies.put(1, raw);
    expect(replies.find(1, "Hello") == raw, "the original reply is found");
    expect(replies.find(2, "Hello") == "Hello" && replies.find(1, "Bye") == "Bye", "but not another one");
    const auto shown = snapllm::chat::history_hashes("a", {{"user", "Hi"}, {"assistant", "Hello"}});
    expect(shown == snapllm::chat::history_hashes("a", {{"user", "Hi"}, {"assistant", raw}}) &&
               shown != snapllm::chat::history_hashes("b", {{"user", "Hi"}, {"assistant", "Hello"}}),
           "histories are the same with and without markup, but not for another key");
}

void run(const fs::path& root) {
    const auto paths = snapllm::WorkspacePaths::from_home(root / "workspace");
    for (const auto& directory : paths.get_required_directories()) {
        fs::create_directories(directory);
    }
    const auto model_path = root / "tiny-F32.gguf";
    const auto other_path = root / "other-F32.gguf";
    GPUConfig cpu;
    cpu.n_gpu_layers = 0;
    snapllm::ModelManager models((root / "workspace").string());
    if (!write_model(model_path, 1) || !write_model(other_path, 2) ||
        !models.load_model("tiny", model_path.string(), false,
                           snapllm::DomainType::General, cpu)) {
        expect(false, "the test model must load");
        return;
    }

    check_reply_store();
    check_chat_sessions(models);
    check_parallel_chats(models);

    snapllm::encryption::SecretBox secrets(root);
    snapllm::DocumentKeys keys(root / "document_keys.json", secrets);
    std::string text;
    while (text.size() < 700) text += "Employees get 20 days of vacation. ";
    snapllm::ContextHandle first;
    std::string answer;
    {
        ContextManager contexts(&models, paths, keys);
        snapllm::ContextIngestResult result;
        first = contexts.ingest_sync(document(text), &result);
        expect(first.valid && result.saved && !result.reused, "a document is ingested and saved");
        expect(cache_files(paths) == 1, "ingesting writes one cache file");

        const auto reply = ask(contexts, first);
        answer = reply.text;
        expect(reply.ok() && reply.usage.generated_tokens == 24 && !answer.empty(),
               "a context can be queried: " + reply.error_message);
        expect(reply.cut_off_by == "max_tokens", "reaching max_tokens is reported");

        // Before, a query changed or lost the cached state
        expect(ask(contexts, first).text == answer, "the same question gets the same answer");

        snapllm::ContextQueryConfig config;
        config.max_tokens = 24;
        config.temperature = 0.0f;
        config.context_size = 1024;
        std::string streamed;
        int calls = 0;
        const auto stream = [&](const std::string& token, int, bool) {
            streamed += token;
            ++calls;
            return true;
        };
        const auto whole = contexts.query(first, "How many days?", config);
        const auto live = contexts.query_streaming(first, "How many days?", stream, config);
        expect(live.ok() && live.text == whole.text && calls > 1 &&
                   snapllm::chat::visible_reply(streamed) == whole.text,
               "a streamed answer is the same as a whole one");
        calls = 0;
        snapllm::ContextHandle missing;
        missing.id = "ctx_missing";
        missing.valid = true;
        expect(contexts.query_streaming(missing, "Hello", stream, config).status ==
                       ContextQueryResult::Status::ContextNotFound && calls == 0,
               "a streaming error is returned, not sent as text");

        const auto again = contexts.ingest_sync(document(text), &result);
        expect(again.id == first.id && result.reused && contexts.count() == 1,
               "the same text is not ingested twice");
        const auto other = contexts.ingest_sync(document(text + "And more."), &result);
        expect(other.valid && other.id != first.id && !result.reused, "other text is a new context");
        expect(contexts.remove(other) && cache_files(paths) == 1, "removing deletes the file");

        // A document that leaves no room for an answer
        const auto too_long = contexts.ingest_sync(document(std::string(2000, 'x')), &result);
        expect(!too_long.valid && result.error.kind == DocumentError::Kind::TooLong &&
                   result.error.message.find("Conversation Size") != std::string::npos,
               "a document that does not fit is explained");
        auto large = document(std::string(3000, 'x'));
        large.context_size = 8192;
        const auto fits = contexts.ingest_sync(large, &result);
        expect(fits.valid, "a larger conversation size allows larger documents");
        // The model itself stops at 4096 tokens
        const auto full = ask(contexts, fits, 4000, 8192);
        expect(full.ok() && full.cut_off_by == "context_size", "a full context is reported");
        expect(ask(contexts, fits, 24, 2048).ok(),
               "a saved document stays usable after the size was lowered");
        contexts.remove(fits);

        expect(contexts.demote(first, "cold") && !contexts.is_loaded(first) &&
                   contexts.memory_usage() == 0,
               "demoting to cold frees the memory");
        expect(ask(contexts, first).text == answer, "a cold context gives the same answer");
        expect(contexts.get_status(first).tier == "warm", "querying loads a cold context");

        contexts.set_memory_limit(1);
        expect(!contexts.is_loaded(first) && contexts.count() == 1,
               "contexts beyond the memory limit stay on disk");
    }
    {
        ContextManager contexts(&models, paths, keys);  // As after a restart
        const auto metadata = contexts.get_metadata(first);
        expect(metadata && metadata->name == "Handbook" && metadata->saved, "contexts survive a restart");
        expect(ask(contexts, first).text == answer, "a restored context gives the same answer");

        snapllm::ContextIngestResult result;
        expect(contexts.ingest_sync(document(text), &result).id == first.id && result.reused,
               "a restored context is found by its text");
        auto brief = document("Expires soon.");
        brief.ttl_seconds = 1;
        const auto expiring = contexts.ingest_sync(brief, &result);
        expect(expiring.valid && expiring.id != first.id, "new contexts get new IDs after a restart");
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        expect(contexts.remove_expired() == 1 && contexts.count() == 1 && cache_files(paths) == 1,
               "expired contexts are deleted");

        models.unload_model("tiny");
        expect(ask(contexts, first).status == ContextQueryResult::Status::ModelNotLoaded,
               "a query without its model says so");
        expect(models.load_model("tiny", other_path.string(), false,
                                 snapllm::DomainType::General, cpu),
               "the second model must load");
        expect(ask(contexts, first).status == ContextQueryResult::Status::ModelChanged,
               "a context is not used with another model of the same name");
        models.unload_model("tiny");
        expect(models.load_model("tiny", model_path.string(), false,
                                 snapllm::DomainType::General, cpu) &&
                   ask(contexts, first).text == answer,
               "the original model still works");

        contexts.demote(first, "cold");
        std::fstream cache(paths.get_context_cache_path(first.id, "cold"),
                           std::ios::binary | std::ios::in | std::ios::out);
        cache.seekp(5000);
        cache.write("damaged", 7);
        cache.close();
        expect(ask(contexts, first).status == ContextQueryResult::Status::ContextUnavailable,
               "a damaged file is rejected");
        expect(contexts.remove(first) && cache_files(paths) == 0, "a damaged context can be deleted");
    }
}

}  // namespace

int main() {
    const auto root = fs::temp_directory_path() / ("snapllm-context-model-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    run(root);
    std::error_code error;
    fs::remove_all(root, error);

    if (failures != 0) {
        std::cerr << failures << " context model test(s) failed\n";
        return 1;
    }
    std::cout << "All context model tests passed\n";
    return 0;
}
