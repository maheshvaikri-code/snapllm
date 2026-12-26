#include "snapllm/chat_session.h"

#include "snapllm/vpid_bridge.h"

#include "llama.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>

namespace snapllm {

namespace chat {

namespace {
constexpr const char* kWhitespace = " \t\r\n";
const std::string kThinkOpen = "<think>";
const std::string kThinkClose = "</think>";

std::string trim(const std::string& text) {
    const auto first = text.find_first_not_of(kWhitespace);
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(kWhitespace) - first + 1);
}
}  // namespace

size_t common_prefix(const std::vector<int32_t>& a, const std::vector<int32_t>& b) {
    const size_t limit = std::min(a.size(), b.size());
    size_t count = 0;
    while (count < limit && a[count] == b[count]) ++count;
    return count;
}

std::string visible_reply(const std::string& raw) {
    EmptyThinkFilter filter;
    std::string text = filter.push(raw);
    text += filter.finish();
    return trim(text);
}

std::string closed_reasoning(const std::string& chat_template) {
    // The template contains the line breaks as escape sequences
    return chat_template.find("enable_thinking") != std::string::npos &&
           chat_template.find("<think>\\n\\n</think>\\n\\n") != std::string::npos
        ? "<think>\n\n</think>\n\n" : "";
}

uint64_t fingerprint(const std::string& model,
                     const std::vector<ChatMessageData>& messages, size_t count) {
    uint64_t hash = 14695981039346656037ULL;  // FNV-1a
    const auto add = [&hash](const std::string& text) {
        for (const char character : text) {
            hash = (hash ^ static_cast<unsigned char>(character)) * 1099511628211ULL;
        }
        hash = (hash ^ 0xFFU) * 1099511628211ULL;  // Separator; never valid UTF-8
    };
    add(model);
    for (size_t i = 0; i < std::min(count, messages.size()); ++i) {
        add(messages[i].role);
        add(messages[i].content);
    }
    return hash;
}

std::string EmptyThinkFilter::push(const std::string& text) {
    if (!active_) return text;
    held_ += text;
    if (!skip_whitespace_) {
        const auto start = held_.find_first_not_of(kWhitespace);
        if (start == std::string::npos) return {};
        if (held_.compare(start, kThinkOpen.size(), kThinkOpen,
                          0, std::min(kThinkOpen.size(), held_.size() - start)) != 0) {
            return finish();  // Not a reasoning block
        }
        if (held_.size() - start < kThinkOpen.size()) return {};
        const auto inner = held_.find_first_not_of(kWhitespace, start + kThinkOpen.size());
        if (inner == std::string::npos) return {};
        const auto available = std::min(kThinkClose.size(), held_.size() - inner);
        if (held_.compare(inner, available, kThinkClose, 0, available) != 0) {
            return finish();  // Contains reasoning; keep it
        }
        if (available < kThinkClose.size()) return {};
        held_.erase(0, inner + kThinkClose.size());
        skip_whitespace_ = true;
    }
    const auto rest = held_.find_first_not_of(kWhitespace);
    if (rest == std::string::npos) return {};
    held_.erase(0, rest);
    return finish();
}

std::string EmptyThinkFilter::finish() {
    active_ = false;
    return std::exchange(held_, {});
}

void CompactionStore::put(uint64_t key, std::string summary) {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.remove_if([key](const auto& entry) { return entry.first == key; });
    entries_.emplace_front(key, std::move(summary));
    if (entries_.size() > kCapacity) entries_.pop_back();
}

std::optional<CompactionStore::Match> CompactionStore::find(
    const std::string& model, const std::vector<ChatMessageData>& messages) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (entries_.empty()) return std::nullopt;
    for (size_t count = messages.size(); count-- > 1;) {
        const uint64_t key = fingerprint(model, messages, count);
        for (const auto& [stored, summary] : entries_) {
            if (stored == key) return Match{count, summary};
        }
    }
    return std::nullopt;
}

}  // namespace chat

// =============================================================================
// Session storage
// =============================================================================

struct ChatSession {
    llama_context* context = nullptr;
    std::shared_ptr<void> lease;      // Keeps the model loaded
    std::vector<int32_t> tokens;      // What the context currently holds
    std::vector<std::string> replies; // Recent raw replies, newest last
    int requested_size = 0;
    CachePrecision precision = CachePrecision::FP8;
    uint64_t epoch = 0;

    ChatSession() = default;
    ChatSession(const ChatSession&) = delete;
    ChatSession& operator=(const ChatSession&) = delete;
    ~ChatSession() {
        if (context) llama_free(context);
    }
};

std::shared_ptr<ChatSession> VPIDBridge::take_chat_session(
    const std::string& model_name, const ChatOptions& options) {
    const CachePrecision precision = cache_precision();
    std::shared_ptr<ChatSession> session;
    uint64_t epoch = 0;
    {
        std::lock_guard<std::mutex> lock(chat_sessions_mutex_);
        epoch = chat_session_epoch_;
        const auto found = chat_sessions_.find(model_name);
        if (options.reuse_session && found != chat_sessions_.end()) {
            session = std::move(found->second);
            chat_sessions_.erase(found);
        }
    }
    const auto mark_in_use = [&] {
        if (!options.reuse_session) return;
        std::lock_guard<std::mutex> lock(chat_sessions_mutex_);
        chat_sessions_in_use_[model_name] = {
            session, {model_name, session->tokens.size(), llama_n_ctx(session->context), true}};
    };
    if (session && session->requested_size == options.context_size &&
        session->precision == precision) {
        mark_in_use();
        return session;
    }
    session = std::make_shared<ChatSession>();
    session->epoch = epoch;
    session->requested_size = options.context_size;
    session->precision = precision;

    int size = options.context_size;
    {
        std::lock_guard<std::mutex> lock(models_mutex_);
        const auto model = loaded_models_.find(model_name);
        if (model == loaded_models_.end()) return nullptr;
        size = std::min(size, std::max(llama_model_n_ctx_train(model->second), 512));
    }
    // A smaller conversation is better than none when memory is short
    for (; !session->context; size /= 2) {
        auto [context, lease] = create_leased_inference_context(model_name, size, 512);
        session->context = context;
        session->lease = std::move(lease);
        if (!context && size <= 2048) return nullptr;
    }
    mark_in_use();
    return session;
}

void VPIDBridge::return_chat_session(
    const std::string& model_name, std::shared_ptr<ChatSession> session) {
    std::vector<std::shared_ptr<ChatSession>> discarded;  // Freed after unlocking
    std::lock_guard<std::mutex> lock(chat_sessions_mutex_);
    // Sessions were released meanwhile: something is waiting for this model
    if (session->epoch != chat_session_epoch_) {
        discarded.push_back(std::move(session));
        return;
    }
    discarded.push_back(std::exchange(chat_sessions_[model_name], std::move(session)));
    for (auto it = chat_sessions_.begin(); chat_sessions_.size() > kMaxChatSessions;) {
        if (it->first == model_name) {
            ++it;
            continue;
        }
        discarded.push_back(std::move(it->second));
        it = chat_sessions_.erase(it);
    }
}

std::vector<ChatSessionInfo> VPIDBridge::chat_session_infos() {
    std::vector<ChatSessionInfo> infos;
    std::lock_guard<std::mutex> lock(chat_sessions_mutex_);
    for (const auto& [name, session] : chat_sessions_) {
        infos.push_back({name, session->tokens.size(), llama_n_ctx(session->context), false});
    }
    for (auto it = chat_sessions_in_use_.begin(); it != chat_sessions_in_use_.end();) {
        // Not locked: that could make this thread the one that frees the session
        if (it->second.session.expired()) {
            it = chat_sessions_in_use_.erase(it);
            continue;
        }
        if (!chat_sessions_.count(it->first)) infos.push_back(it->second.info);
        ++it;
    }
    std::sort(infos.begin(), infos.end(), [](const auto& a, const auto& b) {
        return a.model_name < b.model_name;
    });
    return infos;
}

void VPIDBridge::release_chat_sessions() {
    std::unordered_map<std::string, std::shared_ptr<ChatSession>> released;
    std::lock_guard<std::mutex> lock(chat_sessions_mutex_);
    ++chat_session_epoch_;
    released.swap(chat_sessions_);
}

// =============================================================================
// Prompt construction
// =============================================================================

namespace {

constexpr const char* kDefaultSystemPrompt =
    "You are a helpful AI assistant. Always respond in English.";
constexpr const char* kSummaryHeading = "\n\nSummary of the earlier conversation:\n";
constexpr const char* kSummaryRequest =
    "Summarise our conversation so far for your own later reference. Keep names, "
    "numbers, decisions, preferences and open questions. Use at most 150 words and "
    "write only the summary.";
constexpr int kSummaryTokens = 320;

std::string render(const llama_model* model, const std::vector<ChatMessageData>& messages,
                   bool add_reply_start) {
    const char* chat_template = llama_model_chat_template(model, nullptr);
    if (chat_template) {
        std::vector<llama_chat_message> items;
        size_t bytes = 1024;
        for (const auto& message : messages) {
            items.push_back({message.role.c_str(), message.content.c_str()});
            bytes += message.content.size() + 64;
        }
        std::vector<char> buffer(bytes);
        int32_t length = llama_chat_apply_template(
            chat_template, items.data(), items.size(), add_reply_start,
            buffer.data(), static_cast<int32_t>(buffer.size()));
        if (length > static_cast<int32_t>(buffer.size())) {
            buffer.resize(static_cast<size_t>(length));
            length = llama_chat_apply_template(
                chat_template, items.data(), items.size(), add_reply_start,
                buffer.data(), static_cast<int32_t>(buffer.size()));
        }
        if (length > 0) return {buffer.data(), static_cast<size_t>(length)};
    }
    std::string text;
    for (const auto& message : messages) {
        text += message.role == "system" ? "System: "
              : message.role == "assistant" ? "Assistant: " : "User: ";
        text += message.content + "\n\n";
    }
    return add_reply_start ? text + "Assistant:" : text;
}

std::vector<int32_t> tokenize(const llama_model* model, const std::string& text,
                              bool prompt_start = true, bool parse_markup = true) {
    const llama_vocab* vocab = llama_model_get_vocab(model);
    const auto bytes = static_cast<int32_t>(text.size());
    const int32_t count = -llama_tokenize(
        vocab, text.c_str(), bytes, nullptr, 0, prompt_start, parse_markup);
    std::vector<int32_t> tokens(static_cast<size_t>(std::max(count, 0)));
    if (tokens.empty() ||
        llama_tokenize(vocab, text.c_str(), bytes, tokens.data(), count,
                       prompt_start, parse_markup) < 0) {
        return {};
    }
    return tokens;
}

/// Whether a request to skip reasoning means anything to this model.
bool understands_no_think(const llama_model* model) {
    const char* chat_template = llama_model_chat_template(model, nullptr);
    return !chat_template || std::string(chat_template).find("think") != std::string::npos;
}

/// What to put before a reply that should not contain reasoning; often empty.
std::string reply_prefix(const llama_model* model, bool no_think) {
    const char* chat_template = no_think ? llama_model_chat_template(model, nullptr) : nullptr;
    return chat_template ? chat::closed_reasoning(chat_template) : std::string();
}

/// The conversation as the model sees it, from message `start` on.
std::vector<int32_t> build_prompt(
    const llama_model* model, const std::vector<ChatMessageData>& messages, size_t start,
    const std::string& summary, bool no_think, const std::vector<std::string>& replies,
    bool add_reply_start) {
    std::string system;
    std::vector<ChatMessageData> view(1);
    const std::string prefix = reply_prefix(model, no_think);
    const bool mark_no_think = no_think && prefix.empty() && understands_no_think(model);

    for (size_t i = 0; i < messages.size(); ++i) {
        ChatMessageData message = messages[i];
        if (message.role == "system" || message.role == "developer") {
            // System instructions always stay, even when older turns are replaced
            system += (system.empty() ? "" : "\n\n") + message.content;
            continue;
        }
        if (i < start) continue;
        if (message.role == "assistant") {
            // Use the exact text the model produced, so it is recognised as loaded
            for (auto raw = replies.rbegin(); raw != replies.rend(); ++raw) {
                if (chat::visible_reply(*raw) == chat::visible_reply(message.content)) {
                    message.content = *raw;
                    break;
                }
            }
        } else {
            message.role = "user";
            // On every user message, so earlier ones do not change later
            if (mark_no_think) message.content += "\n/no_think";
        }
        view.push_back(std::move(message));
    }
    if (system.empty()) system = kDefaultSystemPrompt;
    if (!summary.empty()) system += kSummaryHeading + summary;
    view[0] = {"system", system};
    return tokenize(model, render(model, view, add_reply_start) + (add_reply_start ? prefix : ""));
}

bool is_system(const ChatMessageData& message) {
    return message.role == "system" || message.role == "developer";
}

/// Appends tokens to what the session holds.
bool read_tokens(ChatSession& session, std::vector<int32_t> pending) {
    const size_t batch_size = llama_n_batch(session.context);
    for (size_t done = 0; done < pending.size(); done += batch_size) {
        const size_t count = std::min(batch_size, pending.size() - done);
        if (llama_decode(session.context, llama_batch_get_one(
                pending.data() + done, static_cast<int32_t>(count))) != 0) {
            return false;
        }
        session.tokens.insert(session.tokens.end(), pending.begin() + static_cast<std::ptrdiff_t>(done),
                              pending.begin() + static_cast<std::ptrdiff_t>(done + count));
    }
    // Reading is asynchronous on a GPU; wait so that timings are real
    llama_synchronize(session.context);
    return true;
}

/// Reads the part of `prompt` that the session does not hold yet.
bool load_prompt(ChatSession& session, const std::vector<int32_t>& prompt, size_t& reused) {
    llama_memory_t memory = llama_get_memory(session.context);
    // The last token is always read again: its output starts the reply
    size_t keep = std::min(chat::common_prefix(session.tokens, prompt), prompt.size() - 1);
    // Some models cannot drop only the end of their memory
    if (keep > 0 && (!llama_memory_seq_rm(memory, 0, static_cast<llama_pos>(keep), -1) ||
                     llama_memory_seq_pos_min(memory, 0) != 0)) {
        keep = 0;
    }
    if (keep == 0) llama_memory_clear(memory, true);
    session.tokens.resize(keep);
    reused = keep;

    return read_tokens(
        session, {prompt.begin() + static_cast<std::ptrdiff_t>(keep), prompt.end()});
}

double elapsed_ms(std::chrono::steady_clock::time_point since) {
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - since).count();
}

/// Writes a reply to what was read last. Returns false if the session is unusable.
bool generate_reply(ChatSession& session, const ChatOptions& options,
                    const TokenCallback& callback, ChatStats& stats) {
    const llama_vocab* vocab = llama_model_get_vocab(llama_get_model(session.context));
    llama_sampler* sampler = llama_sampler_chain_init(llama_sampler_chain_default_params());
    llama_sampler_chain_add(sampler, llama_sampler_init_penalties(
        llama_vocab_n_tokens(vocab), options.max_tokens, options.repeat_penalty, 0.0f, 0.0f));
    llama_sampler_chain_add(sampler, llama_sampler_init_top_k(options.top_k));
    llama_sampler_chain_add(sampler, llama_sampler_init_top_p(options.top_p, 1));
    llama_sampler_chain_add(sampler, llama_sampler_init_min_p(0.05f, 1));
    llama_sampler_chain_add(sampler, llama_sampler_init_temp(options.temperature));
    llama_sampler_chain_add(sampler, llama_sampler_init_dist(0));
    const std::unique_ptr<llama_sampler, decltype(&llama_sampler_free)> owned(
        sampler, llama_sampler_free);

    const auto generation_start = std::chrono::steady_clock::now();
    const size_t capacity = llama_n_ctx(session.context);
    bool usable = true;
    stats.hit_length_limit = true;
    while (stats.generated_tokens < static_cast<size_t>(options.max_tokens)) {
        llama_token token = llama_sampler_sample(sampler, session.context, -1);
        if (llama_vocab_is_eog(vocab, token)) {
            stats.hit_length_limit = false;
            break;
        }
        char piece[256];
        const int length = llama_token_to_piece(vocab, token, piece, sizeof(piece), 0, true);
        const std::string text(piece, static_cast<size_t>(std::max(length, 0)));
        stats.raw_reply += text;
        ++stats.generated_tokens;
        if (!callback(text, token, false)) {
            stats.hit_length_limit = false;
            break;
        }
        if (session.tokens.size() >= capacity) break;
        if (llama_decode(session.context, llama_batch_get_one(&token, 1)) != 0) {
            stats.error = "The model stopped unexpectedly";
            usable = false;
            break;
        }
        session.tokens.push_back(token);
    }
    stats.generation_ms = elapsed_ms(generation_start);
    callback("", -1, true);
    return usable;
}

/// Loads the prompt and generates. Returns false if the session is unusable.
bool run_chat(ChatSession& session, const std::vector<int32_t>& prompt,
              const ChatOptions& options, const TokenCallback& callback, ChatStats& stats) {
    const auto prefill_start = std::chrono::steady_clock::now();
    stats.prompt_tokens = prompt.size();
    if (!load_prompt(session, prompt, stats.reused_tokens)) {
        stats.error = "The model could not read the conversation";
        return false;
    }
    stats.prefill_ms = elapsed_ms(prefill_start);
    return generate_reply(session, options, callback, stats);
}

}  // namespace

// =============================================================================
// Chat generation
// =============================================================================

struct VPIDBridge::ChatSlot {
    explicit ChatSlot(VPIDBridge& owner) : bridge(owner) { bridge.acquire_inference_slot(); }
    ~ChatSlot() { bridge.release_inference_slot(); }
    ChatSlot(const ChatSlot&) = delete;
    ChatSlot& operator=(const ChatSlot&) = delete;
    VPIDBridge& bridge;
};

void VPIDBridge::generate_chat(
    const std::string& model_name, const std::vector<ChatMessageData>& messages,
    const TokenCallback& callback, const ChatOptions& options, ChatStats& stats) {
    ChatSlot slot(*this);
    auto session = take_chat_session(model_name, options);
    if (!session) {
        stats.error = "Not enough memory to start a conversation";
        callback("", -1, true);
        return;
    }
    const llama_model* model = llama_get_model(session->context);
    const size_t capacity = llama_n_ctx(session->context);
    const size_t reply_room = std::min<size_t>(
        static_cast<size_t>(options.max_tokens), capacity / 4);

    size_t start = 0;
    std::string summary;
    if (auto replaced = compactions_.find(model_name, messages)) {
        start = replaced->covered;
        summary = std::move(replaced->summary);
    }
    const auto build = [&] {
        return build_prompt(model, messages, start, summary, options.no_think,
                            session->replies, true);
    };
    auto prompt = build();
    if (prompt.size() + reply_room > capacity) {
        // Drop to half the size, so this does not happen again on every message
        const size_t original_start = start;
        for (size_t next = start + 1; next < messages.size() && prompt.size() > capacity / 2; ++next) {
            if (is_system(messages[next]) || messages[next].role == "assistant") continue;
            start = next;
            prompt = build();
        }
        if (start != original_start) {
            std::cout << "[Chat] Conversation is full; the oldest messages are left out" << std::endl;
            compactions_.put(chat::fingerprint(model_name, messages, start), summary);
        }
    }
    if (prompt.empty() || prompt.size() + 16 > capacity) {
        stats.prompt_tokens = prompt.size();
        stats.error = "This message is too long for the conversation size (" +
            std::to_string(capacity) + " tokens). Shorten it or raise Conversation Size in Settings.";
        callback("", -1, true);
        return_chat_session(model_name, std::move(session));
        return;
    }

    const bool usable = run_chat(*session, prompt, options, callback, stats);
    std::cout << "[Chat] " << stats.prompt_tokens << " prompt tokens (" << stats.reused_tokens
              << " already loaded) in " << stats.prefill_ms << " ms, " << stats.generated_tokens
              << " generated in " << stats.generation_ms << " ms" << std::endl;
    if (!usable || !options.reuse_session) return;

    session->replies.push_back(reply_prefix(model, options.no_think) + stats.raw_reply);
    if (session->replies.size() > 64) session->replies.erase(session->replies.begin());
    return_chat_session(model_name, std::move(session));
}

bool VPIDBridge::compact_chat(
    const std::string& model_name, std::vector<ChatMessageData> messages,
    const std::string& reply, const ChatOptions& options) {
    // Needs an earlier exchange to summarise and the latest one to keep
    if (!options.compaction || !options.reuse_session || messages.size() < 3 ||
        messages.back().role != "user") {
        return false;
    }
    ChatSlot slot(*this);
    {
        std::lock_guard<std::mutex> lock(chat_sessions_mutex_);
        const auto found = chat_sessions_.find(model_name);
        if (found == chat_sessions_.end() ||
            found->second->tokens.size() * 100 <
                llama_n_ctx(found->second->context) * static_cast<size_t>(options.compaction_percent)) {
            return false;
        }
    }
    auto session = take_chat_session(model_name, options);
    if (!session) return false;

    const llama_model* model = llama_get_model(session->context);
    const size_t keep_from = messages.size() - 1;
    size_t start = 0;
    std::string summary;
    if (auto replaced = compactions_.find(model_name, messages)) {
        start = replaced->covered;
        summary = std::move(replaced->summary);
    }
    if (start >= keep_from) {  // Only the latest exchange is left
        return_chat_session(model_name, std::move(session));
        return false;
    }

    messages.push_back({"assistant", reply});
    // Keep earlier messages as they were read; only the request asks for no reasoning
    messages.push_back({"user", kSummaryRequest});
    if (!options.no_think) messages.back().content += "\n/no_think";
    ChatOptions summary_options = options;
    summary_options.max_tokens = kSummaryTokens;
    summary_options.temperature = 0.0f;
    const auto prompt = build_prompt(
        model, messages, start, summary, options.no_think, session->replies, true);
    if (prompt.empty() || prompt.size() + kSummaryTokens > llama_n_ctx(session->context)) {
        // No room left for a summary; the next request drops old messages instead
        return_chat_session(model_name, std::move(session));
        return false;
    }
    ChatStats stats;
    const bool usable = run_chat(*session, prompt, summary_options,
        [](const std::string&, int, bool) { return true; }, stats);
    if (!usable) return false;
    messages.pop_back();

    const std::string text = chat::visible_reply(stats.raw_reply);
    const bool complete = !text.empty() && text.find("<think>") == std::string::npos;
    if (complete) {
        compactions_.put(chat::fingerprint(model_name, messages, keep_from), text);
        // Load the shorter conversation now so the next reply starts at once
        const auto compacted = build_prompt(
            model, messages, keep_from, text, options.no_think, session->replies, false);
        size_t reused = 0;
        if (compacted.empty() || !load_prompt(*session, compacted, reused)) return true;
        std::cout << "[Chat] Compacted the conversation from " << prompt.size() << " to "
                  << compacted.size() << " tokens" << std::endl;
    }
    return_chat_session(model_name, std::move(session));
    return complete;
}

// =============================================================================
// Documents that are read once and queried many times
// =============================================================================

namespace {

constexpr const char* kDocumentHeading =
    "\n\nUse the following document to answer the user's questions.\n\n";
constexpr const char* kDocumentMark = "SNAPLLM-DOCUMENT-GOES-HERE";
constexpr const char* kQuestionMark = "SNAPLLM-QUESTION-GOES-HERE";
constexpr size_t kDocumentReplyRoom = 512;

/// The model's chat format around a document and a question about it.
struct DocumentFrame {
    std::string before;   // Up to the document
    std::string between;  // From the document to the question
    std::string after;    // From the question to the reply
};

DocumentFrame document_frame(const llama_model* model) {
    const std::string text = render(
        model,
        {{"system", std::string(kDefaultSystemPrompt) + kDocumentHeading + kDocumentMark},
         {"user", kQuestionMark}},
        true);
    const std::string document_mark = kDocumentMark;
    const std::string question_mark = kQuestionMark;
    const auto document = text.find(document_mark);
    const auto question = text.find(question_mark);
    if (document == std::string::npos || question == std::string::npos || question < document) {
        // The template drops system messages; use a plain format instead
        return {std::string(kDefaultSystemPrompt) + kDocumentHeading, "\n\nUser: ", "\n\nAssistant:"};
    }
    const auto between = document + document_mark.size();
    return {text.substr(0, document), text.substr(between, question - between),
            text.substr(question + question_mark.size())};
}

void append(std::vector<int32_t>& tokens, const std::vector<int32_t>& more) {
    tokens.insert(tokens.end(), more.begin(), more.end());
}

/// Tokens the model can handle at most; 0 in the file means unknown.
size_t model_limit(const llama_model* model) {
    const int32_t trained = llama_model_n_ctx_train(model);
    return trained > 0 ? static_cast<size_t>(trained) : static_cast<size_t>(INT32_MAX);
}

}  // namespace

llama_model* VPIDBridge::find_model(const std::string& model_name, std::string& file_hash) const {
    std::lock_guard<std::mutex> lock(models_mutex_);
    const auto model = loaded_models_.find(model_name);
    if (model == loaded_models_.end()) return nullptr;
    const auto hash = model_file_hashes_.find(model_name);
    file_hash = hash == model_file_hashes_.end() ? std::string() : hash->second;
    return model->second;
}

std::string VPIDBridge::model_file_hash(const std::string& model_name) const {
    std::lock_guard<std::mutex> lock(models_mutex_);
    const auto hash = model_file_hashes_.find(model_name);
    return hash == model_file_hashes_.end() ? std::string() : hash->second;
}

DocumentError VPIDBridge::read_document(
    const std::string& model_name, const std::string& content, int context_size,
    DocumentState& document) {
    using Kind = DocumentError::Kind;
    // The slot also keeps the model from being unloaded until this returns
    ChatSlot slot(*this);
    const llama_model* model = find_model(model_name, document.model_hash);
    if (!model) return {Kind::ModelUnavailable, "Model '" + model_name + "' is not loaded"};

    auto tokens = tokenize(model, document_frame(model).before);
    // Text in a document is never treated as chat markup
    append(tokens, tokenize(model, content, false, false));

    const size_t limit = std::min(static_cast<size_t>(std::max(context_size, 0)), model_limit(model));
    const size_t room = std::min(kDocumentReplyRoom, limit / 4);
    if (tokens.size() + room > limit) {
        const bool model_decides = model_limit(model) <= static_cast<size_t>(std::max(context_size, 0));
        return {Kind::TooLong,
                "This document has " + std::to_string(tokens.size()) + " tokens, but only " +
                std::to_string(limit - room) + " fit. " +
                (model_decides ? "That is the limit of this model. Split the document."
                               : "Split the document or raise Conversation Size in Settings.")};
    }

    ChatSession session;
    document.precision = cache_precision();
    session.context = create_inference_context(
        model_name, static_cast<int>(tokens.size()), 512, document.precision);
    if (!session.context) return {Kind::Failed, "Not enough memory to read this document"};
    if (!read_tokens(session, tokens)) return {Kind::Failed, "The model could not read this document"};

    const size_t size = llama_state_seq_get_size(session.context, 0);
    document.data.resize(size);
    if (size == 0 ||
        llama_state_seq_get_data(session.context, document.data.data(), size, 0) != size) {
        return {Kind::Failed, "This model's context cannot be saved"};
    }
    document.token_count = tokens.size();
    document.num_layers = static_cast<uint32_t>(std::max(llama_model_n_layer(model), 1));
    document.num_heads = static_cast<uint32_t>(std::max(llama_model_n_head(model), 1));
    document.head_dim = std::max(
        static_cast<uint32_t>(llama_model_n_embd(model)) / document.num_heads, 1U);
    return {};
}

DocumentError VPIDBridge::query_document(
    const std::string& model_name, const DocumentRef& document, const std::string& query,
    const ChatOptions& options, const TokenCallback& callback, ChatStats& stats) {
    using Kind = DocumentError::Kind;
    ChatSlot slot(*this);
    std::string hash;
    const llama_model* model = find_model(model_name, hash);
    if (!model) return {Kind::ModelUnavailable, "Model '" + model_name + "' is not loaded"};
    if (hash != document.model_hash) {
        return {Kind::ModelChanged, "This context was made with a different model file than the one "
                                    "now loaded as '" + model_name + "'. Ingest the document again."};
    }

    const auto prefill_start = std::chrono::steady_clock::now();
    const auto frame = document_frame(model);
    auto question = tokenize(model, frame.between, false);
    append(question, tokenize(model, query, false, false));
    const std::string prefix = reply_prefix(model, options.no_think);
    const bool mark_no_think = options.no_think && prefix.empty() && understands_no_think(model);
    append(question, tokenize(
        model, (mark_no_think ? "\n/no_think" : "") + frame.after + prefix, false));

    // A saved document stays usable after the size in Settings was lowered
    const size_t used = document.token_count + question.size();
    const size_t limit = std::min(
        std::max(static_cast<size_t>(std::max(options.context_size, 0)),
                 document.token_count + 2 * kDocumentReplyRoom),
        model_limit(model));
    if (used + 16 > limit) {
        return {Kind::TooLong, "This question is too long: the document and the question have " +
                               std::to_string(used) + " tokens, and " + std::to_string(limit) +
                               " fit including the answer."};
    }

    // Only as large as this answer needs
    const size_t size = std::min(limit, used + static_cast<size_t>(std::max(options.max_tokens, 1)));
    ChatSession session;
    session.context = create_inference_context(
        model_name, static_cast<int>(size), 512, document.precision);
    if (!session.context) return {Kind::Failed, "Not enough memory to open this context"};
    if (llama_state_seq_set_data(
            session.context, document.data.data(), document.data.size(), 0) != document.data.size()) {
        return {Kind::Failed, "This context does not fit the model as it is loaded now. "
                              "Ingest the document again."};
    }
    session.tokens.resize(document.token_count);
    if (!read_tokens(session, question)) return {Kind::Failed, "The model could not read the question"};
    stats.prompt_tokens = used;
    stats.reused_tokens = document.token_count;
    stats.prefill_ms = elapsed_ms(prefill_start);

    generate_reply(session, options, callback, stats);
    std::cout << "[Context] " << document.token_count << " document tokens reused, "
              << question.size() << " read in " << stats.prefill_ms << " ms, "
              << stats.generated_tokens << " generated in " << stats.generation_ms << " ms" << std::endl;
    if (!stats.error.empty()) return {Kind::Failed, stats.error};
    return {};
}

}  // namespace snapllm
